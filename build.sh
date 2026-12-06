#!/usr/bin/env bash
# Build the Zygisk library, the offline scanner, leatool.dex and the installable zip.
# Requires the Android NDK, JDK 11+, Python 3 and the Android SDK
# (platform android-36, build-tools 36.0.0).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
SDK="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$LOCALAPPDATA/Android/Sdk}}"
NDK="${ANDROID_NDK_ROOT:-$(ls -d "$SDK"/ndk/* | sort -V | tail -1)}"
PLATFORM="${PLATFORM:-android-36}"
BUILD_TOOLS="${BUILD_TOOLS:-36.0.0}"
API=30

HOST_TAG=linux-x86_64
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) HOST_TAG=windows-x86_64 ;;
  Darwin) HOST_TAG=darwin-x86_64 ;;
esac
CLANG="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/bin/clang++"
[ -x "$CLANG" ] || CLANG="$CLANG.exe"

OUT="$ROOT/out"
rm -rf "$OUT"
mkdir -p "$OUT/zygisk" "$OUT/bin"

CXXFLAGS=(--target=aarch64-linux-android$API -std=c++17 -O2 -Wall -Wextra
          -fno-exceptions -fno-rtti -fvisibility=hidden -fvisibility-inlines-hidden)

# Zygisk module library
"$CLANG" "${CXXFLAGS[@]}" -shared -fPIC -static-libstdc++ \
  -Wl,--gc-sections -Wl,--strip-all -Wl,--exclude-libs,ALL -Wl,-z,max-page-size=16384 \
  "$ROOT/jni/main.cpp" "$ROOT/jni/patcher.cpp" -llog -o "$OUT/zygisk/arm64-v8a.so"

# Offline scanner (run on a device: lea_scan <libbluetooth_jni.so> [out.so])
"$CLANG" "${CXXFLAGS[@]}" -static-libstdc++ \
  "$ROOT/jni/scan_main.cpp" "$ROOT/jni/patcher.cpp" -o "$OUT/lea_scan"

# leatool.dex
D8="$SDK/build-tools/$BUILD_TOOLS/d8"
[ -x "$D8" ] || D8="$D8.bat"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
javac --release 11 -nowarn -cp "$SDK/platforms/$PLATFORM/android.jar" \
  -d "$WORK/classes" "$ROOT/tools/src/LeaTool.java"
"$D8" --min-api 30 --output "$WORK" "$WORK"/classes/*.class
cp "$WORK/classes.dex" "$OUT/bin/leatool.dex"

# Installable zip
VERSION=$(sed -n 's/^version=//p' "$ROOT/module/module.prop")
STAGE="$WORK/stage"
mkdir -p "$STAGE"
cp -r "$ROOT/module/." "$STAGE/"
cp -r "$OUT/zygisk" "$OUT/bin" "$STAGE/"
ZIP="$OUT/zygisk-oplus-leaudio-$VERSION.zip"
PY=python3
"$PY" -c 'import zipfile' 2>/dev/null || PY=python
"$PY" "$ROOT/tools/mkzip.py" "$STAGE" "$ZIP"
echo "built $ZIP"
