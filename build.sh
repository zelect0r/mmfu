#!/bin/sh
# Build the flashable Mount Mask For Userspace ZIP.
#
# Usage:
#   NDK_DIR=/path/to/android-ndk ./build.sh

set -eu
cd "$(dirname "$0")"

NDK_DIR="${NDK_DIR:-${ANDROID_NDK_HOME:-/tmp/opencode/ndk/android-ndk-r27c}}"
TOOLCHAIN="$NDK_DIR/toolchains/llvm/prebuilt/linux-x86_64/bin"
API=34

if [ ! -x "$TOOLCHAIN/clang++" ]; then
    echo "Android NDK not found at $NDK_DIR" >&2
    exit 1
fi

COMMON="-std=c++20 -O2 -fPIC -fno-exceptions -fno-rtti -Wall -Wextra -Wno-unused-parameter -I src"
LINK="-shared -static-libstdc++ -Wl,-z,max-page-size=16384 -Wl,-z,relro -Wl,-z,now -llog -ldl"

build_abi() {
    abi="$1"
    triple="$2"

    echo "Building zygisk/$abi.so ..."
    "$TOOLCHAIN/$triple$API-clang++" $COMMON src/main.cpp -o "zygisk/$abi.so" $LINK
}

build_abi "arm64-v8a" "aarch64-linux-android"
build_abi "armeabi-v7a" "armv7a-linux-androideabi"

OUT="${OUT:-mmfu-v1.0.zip}"
rm -f "$OUT"

OUT="$OUT" python3 - <<'PY'
import os
import zipfile

out = os.environ["OUT"]
include = [
    "module.prop",
    "config.example",
    "customize.sh",
    "post-fs-data.sh",
    "tools",
    "webroot",
    "assets",
    "README.md",
    "Screenshot_20261129-130716_Duck Detector.png",
    "LICENSE",
    "src/main.cpp",
    "src/zygisk.hpp",
    "zygisk",
]
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for entry in include:
        if os.path.isfile(entry):
            z.write(entry, entry)
        elif os.path.isdir(entry):
            for root, dirs, files in os.walk(entry):
                for name in files:
                    path = os.path.join(root, name)
                    z.write(path, os.path.relpath(path, "."))
print("built:", out)
PY
