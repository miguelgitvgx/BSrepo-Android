#!/usr/bin/env bash
# Crea bsd.keystore (firma del APK) si no existe: alias bsd / pass bsdodge123.
# Guardalo: la misma firma permite instalar actualizaciones sin desinstalar.
set -euo pipefail
cd "$(dirname "$0")/.."
if [ -f bsd.keystore ]; then
  echo "bsd.keystore ya existe"
  exit 0
fi
keytool -genkeypair -keystore bsd.keystore -alias bsd -keyalg RSA -keysize 2048 \
  -validity 10000 -storepass bsdodge123 -keypass bsdodge123 \
  -dname "CN=BSDodge, O=BSDodge, C=AR"
echo "OK -> bsd.keystore"
