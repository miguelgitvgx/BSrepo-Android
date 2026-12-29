#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Re-alinea un APK a páginas de 16 KB (Android 15/16) y lo firma.

Uso:
    python3 scripts/align16.py out/BSDodge.apk out/BSDodge16.apk

Por qué: el zipalign de Ubuntu suele ser viejo y no tiene "-P 16"; con -p 4
las .so quedan a 4096 bytes. En teléfonos con páginas de 16 KB, si las libs
van sin comprimir dentro del APK (extractNativeLibs=false), el juego no carga
las librerías nativas y se cierra al abrir. Este script rehace el zip dejando
cada .so STORED alineada a 16384 y después firma con apksigner.
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

PAGE = 16384


def _is_sig(name):
    up = name.upper()
    return up.startswith("META-INF/") and (
        up.endswith((".RSA", ".DSA", ".EC", ".SF")) or up.endswith("MANIFEST.MF")
    )


def _extra_pad(total):
    """Bloque extra Android 0xD935 (Zip Alignment Extra Field) de 'total' bytes."""
    if total < 4:
        total += PAGE
    return struct.pack("<HH", 0xD935, total - 4) + b"\0" * (total - 4)


def realign16(src, dst, page=PAGE):
    """Copia src -> dst dejando cada .so STORED alineada a 'page'."""
    with zipfile.ZipFile(src) as zin, zipfile.ZipFile(dst, "w", allowZip64=True) as zout:
        for zi in zin.infolist():
            if _is_sig(zi.filename):
                continue
            data = zin.read(zi)
            name = zi.filename
            ni = zipfile.ZipInfo(name, zi.date_time)
            ni.compress_type = zi.compress_type
            ni.external_attr = zi.external_attr
            ni.internal_attr = zi.internal_attr
            ni.create_system = zi.create_system
            ni.comment = zi.comment
            # Las .so van SIEMPRE sin comprimir (ZIP_STORED): si vienen DEFLATED
            # se descomprimen. Solo así el linker puede mapearlas del APK
            # (extractNativeLibs=false) y la alineación a 16 KB sirve.
            is_so = name.endswith(".so")
            if is_so:
                ni.compress_type = zipfile.ZIP_STORED
            if is_so or (ni.compress_type == zipfile.ZIP_STORED and name == "resources.arsc"):
                off = zout.fp.tell()
                base = 30 + len(name.encode("utf-8"))
                pad = (page - ((off + base) % page)) % page
                ni.extra = _extra_pad(pad) if pad else b""
            zout.writestr(ni, data)


def check(src, page=PAGE):
    bad = 0
    with zipfile.ZipFile(src) as z:
        if z.testzip() is not None:
            raise RuntimeError("zip corrupto: " + z.testzip())
        for zi in z.infolist():
            if zi.filename.endswith(".so"):
                info = z.getinfo(zi.filename)
                data_off = info.header_offset + 30 + len(info.filename.encode("utf-8")) + len(info.extra)
                if info.compress_type != zipfile.ZIP_STORED:
                    bad += 1
                    print("  MAL  comprimida (zona %6d)  %s" % (data_off % page, zi.filename))
                elif data_off % page:
                    bad += 1
                    print("  MAL  %6d  %s" % (data_off % page, zi.filename))
                else:
                    print("  OK   %s" % zi.filename)
    return bad


def main():
    ap = argparse.ArgumentParser(description="Re-alinea a 16 KB y firma un APK")
    ap.add_argument("inp", help="APK de entrada (ej: out/BSDodge.apk)")
    ap.add_argument("out", help="APK de salida (ej: out/BSDodge16.apk)")
    ap.add_argument("--keystore", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "bsd.keystore"))
    ap.add_argument("--ks-pass", default="bsdodge123")
    ap.add_argument("--alias", default="bsd")
    args = ap.parse_args()

    if not os.path.isfile(args.inp):
        sys.exit("no existe: " + args.inp)
    apksigner = shutil.which("apksigner")
    if not apksigner:
        sys.exit("falta apksigner (Linux: sudo apt-get install -y apksigner, o corré scripts/setup_wsl.sh)")

    ks = os.path.abspath(args.keystore)
    td = tempfile.mkdtemp(prefix="bsd16_")
    raw = os.path.join(td, "a16.apk")
    print("Alineando .so a 16384 bytes...")
    realign16(args.inp, raw)
    bad = check(raw)
    if bad:
        sys.exit("quedaron %d .so mal alineadas" % bad)
    signed = os.path.join(td, "signed.apk")
    cmd = [apksigner, "sign", "--ks", ks, "--ks-key-alias", args.alias,
           "--ks-pass", "pass:" + args.ks_pass, "--key-pass", "pass:" + args.ks_pass,
           "--out", signed, raw]
    print("$ " + " ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        sys.exit("apksigner falló")
    v = subprocess.run([apksigner, "verify", "--print-certs", signed])
    if v.returncode != 0:
        sys.exit("la firma no verifica")
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    shutil.copyfile(signed, args.out)
    shutil.rmtree(td, ignore_errors=True)
    print("LISTO -> %s (%.1f MB)" % (args.out, os.path.getsize(args.out) / 1e6))
    print("Instalar: adb install -r \"%s\"  (o copiarlo al teléfono y abrirlo)" % args.out)


if __name__ == "__main__":
    main()
