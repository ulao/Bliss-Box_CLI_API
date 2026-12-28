#!/bin/sh
# build-mister-sdl.sh - cross-build rumbletestSDL for MiSTer (armhf, static).
#
# Runs on any Linux box (or WSL) with curl, tar, make and sh. It downloads
# zig (a C compiler that needs no ARM toolchain package) and SDL2 source,
# builds SDL2 for arm-linux-musl with only joystick/haptic/events, then links
# the tester statically. No libraries are needed on the MiSTer afterwards.
#
#   sh build-mister-sdl.sh            build next to this script
#   sh build-mister-sdl.sh /some/dir  build into /some/dir
set -e

SRC=${1:-$(cd "$(dirname "$0")" && pwd)}
WORK=${WORK:-$HOME/armsdl}
ZIGVER=0.17.1
SDLVER=2.0.20
ZIG=$WORK/zig-x86_64-linux-$ZIGVER/zig

mkdir -p "$WORK"
cd "$WORK"

if [ ! -x "$ZIG" ]; then
    echo "== zig $ZIGVER"
    [ -f zig.tar.xz ] || curl -fsSLo zig.tar.xz \
        "https://ziglang.org/download/$ZIGVER/zig-x86_64-linux-$ZIGVER.tar.xz"
    tar xf zig.tar.xz
fi

echo "== SDL2 $SDLVER"
[ -f SDL2-$SDLVER.tar.gz ] || curl -fsSLo SDL2-$SDLVER.tar.gz \
    "https://www.libsdl.org/release/SDL2-$SDLVER.tar.gz"
[ -d SDL2-$SDLVER ] || tar xzf SDL2-$SDLVER.tar.gz

cd SDL2-$SDLVER
if [ ! -f build/.libs/libSDL2.a ]; then
    CC="$ZIG cc -target arm-linux-musleabihf" AR=ar RANLIB=ranlib ./configure \
        --host=arm-linux-musleabihf --build=x86_64-pc-linux-gnu \
        --prefix="$WORK/inst" --disable-shared --enable-static \
        --disable-video --disable-audio --disable-render --disable-power \
        --disable-sensor --disable-filesystem --disable-loadso \
        --disable-libudev --disable-dbus --disable-ime --disable-fcitx \
        --disable-ibus
    make -j4
fi

echo "== rumbletestSDL"
"$ZIG" cc -target arm-linux-musleabihf -O2 -Wall -Wextra -static -s \
    -I"$WORK/SDL2-$SDLVER/include" -o "$SRC/rumbletestSDL" "$SRC/rumbletestSDL.c" \
    "$WORK/SDL2-$SDLVER/build/.libs/libSDL2.a" -lm

file "$SRC/rumbletestSDL"
echo "built $SRC/rumbletestSDL"
