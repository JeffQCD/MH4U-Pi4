#!/bin/sh
# Builds mh4u-rpi4 for the Raspberry Pi 4 (Linux, aarch64) with a CMake toolchain file, into build/rpi4/bin, with
# libSDL3.so.0 beside it. SDL 3.4.18 is built from its release the first time (build/sdl3-rpi4).
#
#   TOOLCHAIN=/path/to/toolchain.cmake sh scripts/build_rpi4.sh
#
# WORK=<folder> for the builds (default build/), JOBS=<n> (default 12), TYPE=RelWithDebInfo to keep the symbols.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
[ -f "${TOOLCHAIN:-}" ] || { echo "Set TOOLCHAIN to the CMake toolchain file for the Pi 4" >&2; exit 1; }
WORK=${WORK:-$ROOT/build}
JOBS=${JOBS:-12}

VERSION=3.4.18
SHA256=9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3
URL=https://github.com/libsdl-org/SDL/releases/download/release-$VERSION/SDL3-$VERSION.tar.gz
SDL="$WORK/sdl3-rpi4"
if [ ! -f "$SDL/out/.built" ]; then
    mkdir -p "$SDL"
    if [ ! -d "$SDL/SDL3-$VERSION" ]; then
        curl -fL -o "$SDL/sdl.tar.gz" "$URL"
        echo "$SHA256  $SDL/sdl.tar.gz" | sha256sum -c -
        tar -xzf "$SDL/sdl.tar.gz" -C "$SDL"
        rm -f "$SDL/sdl.tar.gz"
    fi
    # (no D-Bus and no IBus: the game runs on KMSDRM without a desktop, and a sysroot seldom has all their headers)
    cmake -S "$SDL/SDL3-$VERSION" -B "$SDL/build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$SDL/out" -DSDL_SHARED=ON -DSDL_STATIC=OFF \
        -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_KMSDRM=ON -DSDL_VULKAN=ON \
        -DSDL_DBUS=OFF -DSDL_IBUS=OFF
    cmake --build "$SDL/build" --target install -j "$JOBS"
    touch "$SDL/out/.built"
fi

cmake -S "$ROOT/rpi4" -B "$WORK/rpi4" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
    -DCMAKE_BUILD_TYPE="${TYPE:-Release}" -DSDL3_DIR="$SDL/out/lib/cmake/SDL3"
cmake --build "$WORK/rpi4" --target mh4u-rpi4 -j "$JOBS"
mkdir -p "$WORK/rpi4/bin"
cp -L "$SDL/out/lib/libSDL3.so.0" "$WORK/rpi4/bin/"
echo "mh4u-rpi4: $WORK/rpi4/bin"
