#!/usr/bin/env bash
# Prepara WSL Ubuntu (o Linux) con todo lo necesario: NDK r27c + patchelf +
# zipalign + apksigner + keytool + python3.
#   bash scripts/setup_wsl.sh
set -euo pipefail

echo "==> Instalando paquetes (apt)"
sudo apt-get update -y
sudo apt-get install -y --no-install-recommends \
  ca-certificates curl unzip python3 openjdk-17-jre-headless \
  patchelf zipalign apksigner || {
    echo "Aviso: algún paquete faltó; reintento solo los básicos"
    sudo apt-get install -y --no-install-recommends ca-certificates curl unzip python3 openjdk-17-jre-headless patchelf
  }

# APKEditor: une bundles de APKMirror (.apkm/.xapk) en un APK único
APKEDITOR="$HOME/.cache/bsdodge/APKEditor-1.4.9.jar"
if [ ! -f "$APKEDITOR" ]; then
  echo "==> Descargando APKEditor (~1.5 MB)"
  mkdir -p "$(dirname "$APKEDITOR")"
  curl -L --retry 3 -o "$APKEDITOR" https://github.com/REAndroid/APKEditor/releases/download/V1.4.9/APKEditor-1.4.9.jar
fi

NDK_DIR="$HOME/android-ndk-r27c"
if [ ! -d "$NDK_DIR" ]; then
  echo "==> Descargando NDK r27c (~660 MB, una sola vez)"
  curl -L --retry 3 -o /tmp/ndk.zip https://dl.google.com/android/repository/android-ndk-r27c-linux.zip
  unzip -q /tmp/ndk.zip -d "$HOME"
  rm -f /tmp/ndk.zip
fi

if ! grep -q ANDROID_NDK_HOME "$HOME/.bashrc" 2>/dev/null; then
  echo "export ANDROID_NDK_HOME=$NDK_DIR" >> "$HOME/.bashrc"
fi

echo "==> Versiones:"
"$NDK_DIR/toolchains/llvm/prebuilt/linux-x86_64/bin/clang++" --version | head -n 1
patchelf --version || true
zipalign 2>&1 | head -n 1 || true
apksigner version || true
keytool -help 2>&1 | head -n 1 || true
echo "==> Listo. Ahora:  bash build.sh"
