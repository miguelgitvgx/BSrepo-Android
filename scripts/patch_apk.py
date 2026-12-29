#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Inyecta libBSDodge.so dentro de un APK de Brawl Stars (arm64-v8a) y lo re-firma.

Uso:
    python3 scripts/patch_apk.py BrawlStars.apk out/libBSDodge.so out/BSDodge.apk
    python3 scripts/patch_apk.py BrawlStars.apkm out/libBSDodge.so out/BSDodge.apk

Acepta APK normal o BUNDLE de APKMirror (.apkm/.xapk/.apks): si es bundle, une
los splits a un APK único con APKEditor (se descarga solo si falta Java lo corre).

Qué hace:
  1. Copia lib/arm64-v8a/libBSDodge.so al APK.
  2. patchelf --add-needed libBSDodge.so  al primer ELF de la lista
     (libmain.so, libunity.so, libil2cpp.so) → el linker lo carga al inicio.
  3. Re-zipea (conserva STORED/DEFLATED de cada entrada y borra firmas viejas).
  4. zipalign -p + re-alineado 16 KB propio (scripts/align16.py) para .so.
  5. Genera bsd.keystore si no existe y firma con apksigner (v1+v2+v3).

Requiere: patchelf, zipalign, apksigner, keytool (WSL/Linux: bash scripts/setup_wsl.sh).
"""
import argparse
import atexit
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import zipfile

ABI = "arm64-v8a"
LIB_NAME = "libBSDodge.so"
ELF_CANDIDATES = [
    "lib/%s/libg.so" % ABI,                     # Brawl Stars (motor Supercell)
    "lib/%s/libsupercell_brawlstars.so" % ABI,  # wrapper JNI
    "lib/%s/libmain.so" % ABI,
    "lib/%s/libunity.so" % ABI,
    "lib/%s/libil2cpp.so" % ABI,
]
DEFAULT_KS_PASS = "bsdodge123"
DEFAULT_ALIAS = "bsd"
APKEDITOR_VERSION = "1.4.9"
APKEDITOR_URL = ("https://github.com/REAndroid/APKEditor/releases/download/V%s/APKEditor-%s.jar"
                 % (APKEDITOR_VERSION, APKEDITOR_VERSION))
APKEDITOR_JAR = os.path.join(os.path.expanduser("~"), ".cache", "bsdodge",
                             "APKEditor-%s.jar" % APKEDITOR_VERSION)


def die(msg):
    print("ERROR: " + msg, file=sys.stderr)
    sys.exit(1)


def find_tool(name):
    env = os.environ.get("BSD_" + name.upper().replace("-", "_"))
    if env and os.path.exists(env):
        return env
    p = shutil.which(name)
    if p:
        return p
    die("no encontré '%s' en PATH. Corré scripts/setup_wsl.sh (o exportá BSD_%s)." % (name, name.upper().replace("-", "_")))


def run(cmd, check=True):
    shown = " ".join(str(c) for c in cmd)
    print("$ " + shown)
    r = subprocess.run([str(c) for c in cmd], text=True, capture_output=True)
    if r.stdout.strip():
        print(r.stdout.rstrip())
    if r.returncode != 0:
        if r.stderr.strip():
            print(r.stderr.rstrip(), file=sys.stderr)
        if check:
            die("falló: " + shown)
    return r


def download_file(url, dst):
    print("Descargando %s ..." % url)
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    req = urllib.request.Request(url, headers={"User-Agent": "BSDodge"})
    tmp = dst + ".part"
    with urllib.request.urlopen(req, timeout=90) as r, open(tmp, "wb") as f:
        shutil.copyfileobj(r, f)
    os.replace(tmp, dst)


def ensure_apkeditor():
    env = os.environ.get("BSD_APKEDITOR")
    if env and os.path.exists(env):
        return env
    local = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                         "APKEditor-%s.jar" % APKEDITOR_VERSION)
    for p in (local, APKEDITOR_JAR):
        if os.path.exists(p):
            return p
    try:
        download_file(APKEDITOR_URL, APKEDITOR_JAR)
        return APKEDITOR_JAR
    except Exception as e:
        die("el archivo es un bundle (.apkm/.xapk) y no pude bajar APKEditor (%s).\n"
            "  Descargalo a mano y ponelo en %s:\n  %s" % (e, APKEDITOR_JAR, APKEDITOR_URL))


def bundle_kind(path):
    """'apk' si es un APK normal, 'bundle' si trae splits (.apkm/.xapk/.apks)."""
    try:
        with zipfile.ZipFile(path) as z:
            names = z.namelist()
    except zipfile.BadZipFile:
        die("no es un zip/APK válido: " + path)
    if "AndroidManifest.xml" in names:
        return "apk"
    if any(n.lower().endswith(".apk") for n in names):
        return "bundle"
    die("no reconozco el archivo: no tiene AndroidManifest.xml ni APKs adentro: " + path)


def merge_bundle(bundle):
    java = shutil.which("java")
    if not java:
        die("para unir un .apkm hace falta Java: sudo apt-get install -y openjdk-17-jre-headless")
    jar = ensure_apkeditor()
    td = tempfile.mkdtemp(prefix="bsd_merge_")
    atexit.register(shutil.rmtree, td, True)
    merged = os.path.join(td, "merged.apk")
    print("Bundle detectado -> uniendo splits con APKEditor...")
    run([java, "-Djava.awt.headless=true", "-jar", jar, "m", "-i", bundle, "-o", merged])
    if not os.path.exists(merged):
        die("APKEditor no generó el APK unido")
    return merged


def copy_info(zi):
    n = zipfile.ZipInfo(zi.filename, zi.date_time)
    n.compress_type = zi.compress_type
    n.external_attr = zi.external_attr
    n.internal_attr = zi.internal_attr
    n.create_system = zi.create_system
    n.comment = zi.comment
    return n


def is_old_signature(name):
    up = name.upper()
    if not up.startswith("META-INF/"):
        return False
    return up.endswith((".RSA", ".DSA", ".EC", ".SF")) or up.endswith("MANIFEST.MF")


def repack(src, dst, replace):
    """Copia todas las entradas (reemplazando/añadiendo las de 'replace')."""
    with zipfile.ZipFile(src) as zin, zipfile.ZipFile(dst, "w", allowZip64=True) as zout:
        seen = set()
        for zi in zin.infolist():
            name = zi.filename
            if is_old_signature(name):
                continue
            seen.add(name)
            data = replace.get(name)
            if data is None:
                data = zin.read(zi)
            zout.writestr(copy_info(zi), data)
        for name, data in replace.items():
            if name in seen:
                continue
            zi = zipfile.ZipInfo(name, (2024, 1, 1, 0, 0, 0))
            zi.compress_type = zipfile.ZIP_STORED
            zi.external_attr = 0o100755 << 16
            zi.create_system = 3
            zout.writestr(zi, data)


def main():
    ap = argparse.ArgumentParser(description="Parchea Brawl Stars APK con libBSDodge.so")
    ap.add_argument("apk", help="APK original de Brawl Stars (arm64-v8a)")
    ap.add_argument("so", help="libBSDodge.so compilada (out/libBSDodge.so)")
    ap.add_argument("out", help="APK de salida parcheado (ej: out/BSDodge.apk)")
    ap.add_argument("--keystore", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "bsd.keystore"))
    ap.add_argument("--ks-pass", default=DEFAULT_KS_PASS)
    ap.add_argument("--alias", default=DEFAULT_ALIAS)
    ap.add_argument("--no-sign", action="store_true", help="solo parchea y alinea, sin firmar (debug)")
    ap.add_argument("--min-sdk", type=int, default=0, help="pasar --min-sdk-version a apksigner (solo si hiciera falta)")
    args = ap.parse_args()

    for p in (args.apk, args.so):
        if not os.path.isfile(p):
            die("no existe: " + p)

    if bundle_kind(args.apk) == "bundle":
        args.apk = merge_bundle(args.apk)

    patchelf = find_tool("patchelf")
    zipalign = find_tool("zipalign")
    apksigner = None if args.no_sign else find_tool("apksigner")
    keytool = None if args.no_sign else find_tool("keytool")

    with zipfile.ZipFile(args.apk) as z:
        names = set(z.namelist())
        bad = z.testzip()
        if bad:
            die("APK dañado (zip): " + bad)

    target = next((c for c in ELF_CANDIDATES if c in names), None)
    if not target:
        abis = sorted({n.split("/")[1] for n in names if n.startswith("lib/") and n.count("/") >= 2})
        die("no encontré lib/%s/{libg,libsupercell_brawlstars,libmain,libunity,libil2cpp}.so en el APK.\n"
            "  ABIs que trae: %s\n"
            "  Usá el APK completo arm64-v8a (APKMirror 'APK') o el BUNDLE .apkm (se une solo)." % (ABI, abis or "ninguno"))

    so_bytes = open(args.so, "rb").read()
    if so_bytes[:4] != b"\x7fELF":
        die("el .so no es un ELF")

    # ── 1) parchear el ELF elegido (DT_NEEDED) ──────────────────────────────
    with tempfile.TemporaryDirectory() as td:
        with zipfile.ZipFile(args.apk) as z:
            elf_path = os.path.join(td, "target.so")
            open(elf_path, "wb").write(z.read(target))
        needed = run([patchelf, "--print-needed", elf_path]).stdout.split()
        print("DT_NEEDED en %s: %s" % (target, needed))
        if LIB_NAME not in needed:
            run([patchelf, "--add-needed", LIB_NAME, elf_path])
            needed2 = run([patchelf, "--print-needed", elf_path]).stdout.split()
            if LIB_NAME not in needed2:
                die("patchelf no agregó %s" % LIB_NAME)
        patched = open(elf_path, "rb").read()

    replace = {target: patched, "lib/%s/%s" % (ABI, LIB_NAME): so_bytes}

    # ── 2) re-zip + zipalign ────────────────────────────────────────────────
    out_dir = os.path.dirname(os.path.abspath(args.out))
    os.makedirs(out_dir, exist_ok=True)
    raw = os.path.join(tempfile.mkdtemp(prefix="bsd_"), "raw.apk")
    aligned = os.path.join(os.path.dirname(raw), "aligned.apk")
    print("Empaquetando (%.1f MB)..." % (os.path.getsize(args.apk) / 1e6))
    repack(args.apk, raw, replace)

    # -P 16 = páginas de 16 KB para .so (Android 15+); -P no se combina con -p
    r = run([zipalign, "-f", "-P", "16", "4", raw, aligned], check=False)
    if r.returncode != 0 or not os.path.exists(aligned):
        print("  (este zipalign no soporta -P 16, uso -p 4)")
        r = run([zipalign, "-f", "-p", "4", raw, aligned], check=False)
    if r.returncode != 0 or not os.path.exists(aligned):
        print("  (zipalign -p tampoco, uso alineación simple 4)")
        run([zipalign, "-f", "4", raw, aligned])

    # extra: garantizar .so alineadas a 16 KB (zipalign de Ubuntu suele ser viejo)
    aligned16 = os.path.join(os.path.dirname(raw), "aligned16.apk")
    try:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        from align16 import realign16
        realign16(aligned, aligned16)
        aligned = aligned16
        print("  alineado 16 KB de .so: OK")
    except Exception as e:
        print("  (aviso: no pude re-alinear a 16 KB: %s)" % e)

    # ── 3) firma ────────────────────────────────────────────────────────────
    final = aligned
    if not args.no_sign:
        ks = os.path.abspath(args.keystore)
        if not os.path.exists(ks):
            if not keytool:
                die("no hay keystore (%s) y falta keytool (instalá openjdk)" % ks)
            print("Generando keystore: " + ks)
            run([keytool, "-genkeypair", "-keystore", ks, "-alias", args.alias,
                 "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000",
                 "-storepass", args.ks_pass, "-keypass", args.ks_pass,
                 "-dname", "CN=BSDodge, O=BSDodge, C=AR"])
        signed = os.path.join(os.path.dirname(raw), "signed.apk")
        sign_cmd = [apksigner, "sign", "--ks", ks, "--ks-key-alias", args.alias,
                    "--ks-pass", "pass:" + args.ks_pass, "--key-pass", "pass:" + args.ks_pass]
        if args.min_sdk > 0:
            sign_cmd += ["--min-sdk-version", str(args.min_sdk)]
        sign_cmd += ["--out", signed, aligned]
        run(sign_cmd)
        verify_cmd = [apksigner, "verify", "--print-certs"]
        if args.min_sdk > 0:
            verify_cmd += ["--min-sdk-version", str(args.min_sdk)]
        verify_cmd.append(signed)
        run(verify_cmd)
        final = signed

    shutil.copyfile(final, args.out)
    shutil.rmtree(os.path.dirname(raw), ignore_errors=True)
    h = hashlib.sha256(open(args.out, "rb").read()).hexdigest()[:16]
    print("")
    print("LISTO -> %s  (%.1f MB, sha256 %s...)" % (args.out, os.path.getsize(args.out) / 1e6, h))
    print("Instalar:  adb install -r \"%s\"   (o copiarlo al teléfono y abrirlo)" % args.out)


if __name__ == "__main__":
    main()
