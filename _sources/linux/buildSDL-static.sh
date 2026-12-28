#!/bin/sh
# buildSDL-static.sh - rumbletestSDL with SDL2 compiled into the binary.
#
# The result needs no SDL2, no libc version and no other shared library on the
# machine it runs on, which is what the plain `rumbletest` build already does.
# Same method as build-mister-sdl.sh, just a different target.
#
#   sh buildSDL-static.sh                          build for this PC (x86-64)
#   TARGET=arm-linux-musleabihf sh buildSDL-static.sh   build for MiSTer
#   sh buildSDL-static.sh /some/dir                build into /some/dir
#
# Needs curl, tar, make and sh; downloads zig and the SDL2 source once into
# $HOME/sdlstatic-<target>.
set -e

SRC=${1:-$(cd "$(dirname "$0")" && pwd)}
TARGET=${TARGET:-x86_64-linux-musl}
WORK=${WORK:-$HOME/sdlstatic-$TARGET}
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

echo "== SDL2 $SDLVER for $TARGET"
[ -f SDL2-$SDLVER.tar.gz ] || curl -fsSLo SDL2-$SDLVER.tar.gz \
    "https://www.libsdl.org/release/SDL2-$SDLVER.tar.gz"
[ -d SDL2-$SDLVER ] || tar xzf SDL2-$SDLVER.tar.gz

cd SDL2-$SDLVER
if [ ! -f build/.libs/libSDL2.a ]; then
    CC="$ZIG cc -target $TARGET" AR=ar RANLIB=ranlib ./configure \
        --host=$TARGET --build=x86_64-pc-linux-gnu \
        --prefix="$WORK/inst" --disable-shared --enable-static \
        --disable-video --disable-audio --disable-render --disable-power \
        --disable-sensor --disable-filesystem --disable-loadso \
        --disable-libudev --disable-dbus --disable-ime --disable-fcitx \
        --disable-ibus
    make -j4
fi

echo "== rumbletestSDL"
"$ZIG" cc -target "$TARGET" -O2 -Wall -Wextra -static -s \
    -I"$WORK/SDL2-$SDLVER/include" -o "$SRC/rumbletestSDL" "$SRC/rumbletestSDL.c" \
    "$WORK/SDL2-$SDLVER/build/.libs/libSDL2.a" -lm

file "$SRC/rumbletestSDL"
echo "built $SRC/rumbletestSDL"
