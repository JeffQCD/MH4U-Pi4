#!/bin/sh
# clang for the game's code library on the Raspberry Pi 4: mh4n/tools/build_game.py --native --cc rpi4/clang_rpi4.sh
# RPI4_SYSROOT=<the Pi's root> (a cross build); without it, the compiler's own target (a build on the Pi itself).
# RPI4_CLANG (default clang-19), RPI4_CLANG_RT=<its resource folder for aarch64>, when the host's has no aarch64 runtime.
# (+nocrypto: the BCM2711 has no AES or SHA instructions, which -mcpu=cortex-a72 alone turns on)
set -e
FLAGS="-mcpu=cortex-a72+nocrypto"
if [ -n "${RPI4_SYSROOT:-}" ]; then
    FLAGS="$FLAGS --target=aarch64-linux-gnu --sysroot=$RPI4_SYSROOT"
    case " $* " in
    *" -shared "*) FLAGS="$FLAGS -fuse-ld=lld ${RPI4_CLANG_RT:+-resource-dir=$RPI4_CLANG_RT}" ;;
    *) FLAGS="$FLAGS -isystem $RPI4_SYSROOT/usr/include/aarch64-linux-gnu" ;;
    esac
fi
exec "${RPI4_CLANG:-clang-19}" $FLAGS "$@"
