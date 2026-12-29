#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Inyecta libBSDodge.so por smali SIN tocar libg.so (ruta recomendada tras tlb.ar: 01).

Agrega   System.loadLibrary("BSDodge")   justo después de
System.loadLibrary("supercell_brawlstars") en la clase que lo carga
(tlb/A.a() en v70.888), reemplaza classes.dex, agrega lib/arm64-v8a/libBSDodge.so,
re-alinea a 16 KB y firma.

Uso:
    python3 scripts/patch_smali.py merged.apk out/libBSDodge.so out/BSDodge2.apk

Requiere Java (ya está en WSL tras setup_wsl.sh). Descarga baksmali/smali 3.0.10
a ~/.cache/bsdodge/ la primera vez. Usá el merged.apk ORIGINAL (sin parchear libg.so).
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import zipfile

CACHE = os.path.join(os.path.expanduser("~"), ".cache", "bsdodge")
BSMALI_URL = ("https://github.com/baksmali/smali/releases/download/3.0.10/"
              "baksmali-3.0.10-fat-release.jar")
SMALI_URL = ("https://github.com/baksmali/smali/releases/download/3.0.10/"
             "smali-3.0.10-fat-release.jar")
ABI = "arm64-v8a"
LIB_NAME = "libBSDodge.so"


def die(msg):
    print("ERROR: " + msg, file=sys.stderr)
    sys.exit(1)


def ensure_jar(name, url):
    p = os.path.join(CACHE, name)
    if os.path.isfile(p) and os.path.getsize(p) > 100000:
        return p
    os.makedirs(CACHE, exist_ok=True)
    print("Descargando %s ..." % name)
    req = urllib.request.Request(url, headers={"User-Agent": "BSDodge"})
    tmp = p + ".part"
    with urllib.request.urlopen(req, timeout=120) as r, open(tmp, "wb") as f:
        shutil.copyfileobj(r, f)
    os.replace(tmp, p)
    return p


def find_loader_dex(z):
    names = [n for n in z.namelist() if re.fullmatch(r"classes\d*\.dex", n)]
    hit = None
    for n in names:
        if b"supercell_brawlstars" in z.read(n):
            hit = n
            break
    return hit


def patch_smali_file(path):
    s = open(path, encoding="utf-8").read()
    lines = s.splitlines()
    for i, l in enumerate(lines):
        if "Ljava/lang/System;->loadLibrary" not in l:
            continue
        ctx = "\n".join(lines[max(0, i - 4):i])
        if "supercell_brawlstars" not in ctx:
            continue
        if "BSDodge" in "\n".join(lines[i:i + 8]):
            return s, False  # ya parcheado
        m = re.search(r"invoke-static \{([vp]\d+)\}", l)
        if not m:
            continue
        reg = m.group(1)
        ins = ["",
               '    const-string %s, "BSDodge"' % reg,
               "",
               "    invoke-static {%s}, Ljava/lang/System;->loadLibrary(Ljava/lang/String;)V" % reg]
        out = lines[:i + 1] + ins + lines[i + 1:]
        return "\n".join(out) + "\n", True
    return s, None


def copy_info(zi):
    n = zipfile.ZipInfo(zi.filename, zi.date_time)
    n.compress_type = zi.compress_type
    n.external_attr = zi.external_attr
    n.internal_attr = zi.internal_attr
    n.create_system = zi.create_system
    n.comment = zi.comment
    return n


def is_old_sig(name):
    up = name.upper()
    return up.startswith("META-INF/") and (
        up.endswith((".RSA", ".DSA", ".EC", ".SF")) or up.endswith("MANIFEST.MF")
    )


def main():
    ap = argparse.ArgumentParser(description="Inyecta libBSDodge.so via smali (no toca libg.so)")
    ap.add_argument("apk", help="merged.apk ORIGINAL (sin parchear libg.so)")
    ap.add_argument("so", help="libBSDodge.so")
    ap.add_argument("out", help="APK de salida (ej: out/BSDodge2.apk)")
    ap.add_argument("--keystore", default=os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                        "..", "bsd.keystore"))
    ap.add_argument("--ks-pass", default="bsdodge123")
    ap.add_argument("--alias", default="bsd")
    ap.add_argument("--no-sign", action="store_true")
    args = ap.parse_args()

    for p in (args.apk, args.so):
        if not os.path.isfile(p):
            die("no existe: " + p)
    java = shutil.which("java")
    if not java:
        die("falta java (sudo apt-get install -y openjdk-17-jre-headless)")

    with zipfile.ZipFile(args.apk) as z:
        names = z.namelist()
        if "lib/%s/libg.so" % ABI in names:
            g = z.read("lib/%s/libg.so" % ABI)
            if b"libBSDodge.so" in g:
                die("este APK ya tiene libg.so parcheado con DT_NEEDED libBSDodge.so.\n"
                    "  Usá el merged.apk ORIGINAL (sin parchear) para la ruta smali.")
        dexname = find_loader_dex(z)
        if not dexname:
            die("no encontré 'supercell_brawlstars' en ningún classes*.dex de " + args.apk)
        dex_bytes = z.read(dexname)

    jbaksmali = ensure_jar("baksmali-3.0.10.jar", BSMALI_URL)
    jsmali = ensure_jar("smali-3.0.10.jar", SMALI_URL)

    td = tempfile.mkdtemp(prefix="bsd_smali_")
    try:
        in_dex = os.path.join(td, "in.dex")
        out_dir = os.path.join(td, "smali")
        new_dex = os.path.join(td, "classes.dex")
        open(in_dex, "wb").write(dex_bytes)
        print("baksmali %s ..." % dexname)
        r = subprocess.run([java, "-Xmx1200m", "-jar", jbaksmali, "d", in_dex, "-o", out_dir],
                           capture_output=True, text=True)
        if r.returncode != 0:
            die("baksmali falló:\n" + (r.stderr or r.stdout)[-1500:])

        target = None
        walk = []
        for root, _, files in os.walk(out_dir):
            for f in files:
                if f.endswith(".smali"):
                    p = os.path.join(root, f)
                    walk.append(p)
        for p in walk:
            s = open(p, encoding="utf-8", errors="ignore").read()
            if "supercell_brawlstars" in s and "Ljava/lang/System;->loadLibrary" in s:
                target = p
                break
        if not target:
            die("no encontré el smali que carga 'supercell_brawlstars'")
        s2, changed = patch_smali_file(target)
        if changed is None:
            die("no pude insertar la llamada en " + os.path.basename(target))
        print(("Parcheado: " if changed else "Ya estaba parcheado: ") + os.path.relpath(target, out_dir))
        if changed:
            open(target, "w", encoding="utf-8").write(s2)

        r = subprocess.run([java, "-Xmx1200m", "-jar", jsmali, "a", out_dir, "-o", new_dex],
                           capture_output=True, text=True)
        if r.returncode != 0 or not os.path.exists(new_dex):
            die("smali falló:\n" + (r.stderr or r.stdout)[-1500:])
        print("classes.dex nuevo: %d bytes (antes %d)" % (os.path.getsize(new_dex), len(dex_bytes)))

        # repack: reemplazar dex + agregar libBSDodge.so (libg.so queda intacto)
        so_bytes = open(args.so, "rb").read()
        raw = os.path.join(td, "raw.apk")
        with zipfile.ZipFile(args.apk) as zin, zipfile.ZipFile(raw, "w", allowZip64=True) as zout:
            seen = set()
            for zi in zin.infolist():
                if is_old_sig(zi.filename):
                    continue
                nm = zi.filename
                seen.add(nm)
                if nm == dexname:
                    data = open(new_dex, "rb").read()
                elif nm == "lib/%s/%s" % (ABI, LIB_NAME):
                    data = so_bytes
                else:
                    data = zin.read(zi)
                zout.writestr(copy_info(zi), data)
            libname = "lib/%s/%s" % (ABI, LIB_NAME)
            if libname not in seen:
                zi = zipfile.ZipInfo(libname, (2024, 1, 1, 0, 0, 0))
                zi.compress_type = zipfile.ZIP_STORED
                zi.external_attr = 0o100755 << 16
                zi.create_system = 3
                zout.writestr(zi, so_bytes)

        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        from align16 import realign16, check
        aligned = os.path.join(td, "aligned.apk")
        print("Alineando .so a 16384 y firmando...")
        realign16(raw, aligned)
        bad = check(aligned)
        if bad:
            die("quedaron %d .so mal alineadas" % bad)

        final = aligned
        if not args.no_sign:
            apksigner = shutil.which("apksigner")
            if not apksigner:
                die("falta apksigner (sudo apt-get install -y apksigner)")
            ks = os.path.abspath(args.keystore)
            signed = os.path.join(td, "signed.apk")
            cmd = [apksigner, "sign", "--ks", ks, "--ks-key-alias", args.alias,
                   "--ks-pass", "pass:" + args.ks_pass, "--key-pass", "pass:" + args.ks_pass,
                   "--out", signed, aligned]
            print("$ " + " ".join(cmd))
            if subprocess.run(cmd).returncode != 0:
                die("apksigner falló")
            if subprocess.run([apksigner, "verify", "--print-certs", signed]).returncode != 0:
                die("la firma no verifica")
            final = signed
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        shutil.copyfile(final, args.out)
        print("LISTO -> %s (%.1f MB)" % (args.out, os.path.getsize(args.out) / 1e6))
        print("Instalar: adb install -r \"%s\"" % args.out)
    finally:
        shutil.rmtree(td, ignore_errors=True)


if __name__ == "__main__":
    main()
