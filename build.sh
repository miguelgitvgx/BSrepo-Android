#!/usr/bin/env bash
# Compila libBSDodge.so (arm64-v8a) con el NDK de Android. Sin Gradle ni Android Studio.
# Uso:  ANDROID_NDK_HOME=~/android-ndk-r27c bash build.sh
set -euo pipefail
cd "$(dirname "$0")"

API=24
NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-$HOME/android-ndk-r27c}}"
CXX="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android${API}-clang++"

if [ ! -x "$CXX" ]; then
  echo "No encontré el NDK en: $NDK" >&2
  echo "Corré: bash scripts/setup_wsl.sh   (o exportá ANDROID_NDK_HOME)" >&2
  exit 1
fi

mkdir -p out
"$CXX" -shared -fPIC -O2 -std=c++17 -fvisibility=hidden \
  -Wall -Wextra -Wno-unused-parameter -Wno-unused-variable \
  -static-libstdc++ \
  -Isrc \
  src/Main.cpp src/JniMenu.cpp \
  -llog -lm \
  -Wl,-soname,libBSDodge.so \
  -Wl,-z,max-page-size=16384 \
  -Wl,--gc-sections -Wl,--exclude-libs,ALL \
  -o out/libBSDodge.so

ls -la out/libBSDodge.so
echo "OK -> out/libBSDodge.so"
