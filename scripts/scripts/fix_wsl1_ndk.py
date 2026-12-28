#!/usr/bin/env python3
"""Arregla el NDK r25+ para que clang corra en WSL 1.

WSL 1 rechaza cualquier ELF cuyos segmentos PT_LOAD no tengan TODOS el mismo
p_align (bug de lxcore.sys, microsoft/WSL#8219). Los clang del NDK r25+ vienen
optimizados con BOLT y traen un PT_LOAD alineado a 0x200000 y el resto a 0x1000,
así que WSL 1 los mata con "Exec format error". Este script iguala todos los
PT_LOAD a 0x1000 (mismo truco que se usó con gzip).

Uso:  python3 scripts/fix_wsl1_ndk.py [DIR_NDK]
      (por defecto $ANDROID_NDK_HOME o ~/android-ndk-r27c)
Es idempotente: si ya está parcheado no toca nada.
"""
import os
import struct
import sys

PT_LOAD = 1
PAGE = 0x1000


def patched(path):
    """Devuelve True si el ELF tenía p_align desparejos y se parcheó."""
    with open(path, "r+b") as f:
        head = f.read(64)
        if len(head) < 64 or head[:4] != b"\x7fELF" or head[4] != 2 or head[5] != 1:
            return False  # no es ELF64 little-endian
        e_phoff = struct.unpack_from("<Q", head, 0x20)[0]
        e_phentsize = struct.unpack_from("<H", head, 0x36)[0]
        e_phnum = struct.unpack_from("<H", head, 0x38)[0]
        if e_phentsize != 56 or not e_phoff or not e_phnum:
            return False
        f.seek(e_phoff)
        ph = bytearray(f.read(e_phentsize * e_phnum))
        if len(ph) != e_phentsize * e_phnum:
            return False
        aligns = set()
        load_slots = []
        for i in range(e_phnum):
            base = i * e_phentsize
            if struct.unpack_from("<I", ph, base)[0] == PT_LOAD:
                load_slots.append(base + 0x30)
                aligns.add(struct.unpack_from("<Q", ph, base + 0x30)[0])
        if len(aligns) <= 1:
            return False
        for slot in load_slots:
            struct.pack_into("<Q", ph, slot, PAGE)
        f.seek(e_phoff)
        f.write(ph)
        return True


def main():
    ndk = sys.argv[1] if len(sys.argv) > 1 else os.environ.get(
        "ANDROID_NDK_HOME", os.path.expanduser("~/android-ndk-r27c"))
    bindir = os.path.join(ndk, "toolchains", "llvm", "prebuilt", "linux-x86_64", "bin")
    if not os.path.isdir(bindir):
        print(f"No encontré {bindir}", file=sys.stderr)
        return 1
    fixed = 0
    seen = set()
    for name in sorted(os.listdir(bindir)):
        path = os.path.join(bindir, name)
        if not os.path.isfile(path):
            continue
        real = os.path.realpath(path)
        if real in seen:
            continue
        seen.add(real)
        try:
            if patched(real):
                print(f"  parcheado: {name}")
                fixed += 1
        except OSError:
            pass
    if fixed:
        print(f"OK: {fixed} binario(s) del NDK igualados para WSL 1")
    else:
        print("NDK ya estaba bien (o no es WSL 1): nada que cambiar")
    return 0


if __name__ == "__main__":
    sys.exit(main())
