#!/bin/sh
# build-win-sdl.sh - cross-build rumbleSDLTest.exe for Windows with SDL2 linked in.
#
# Runs in WSL with zig; builds SDL2 2.0.20 for x86_64-windows-gnu, then links
# the tester statically. The exe needs no SDL2.dll and no runtime DLLs.
#
#   sh build-win-sdl.sh <source dir> <output dir>
set -e

SRC=${1:-.}
OUT=${2:-$SRC}
WORK=${WORK:-$HOME/sdlwin}
PREFIX=$WORK/inst
ZIGVER=0.17.1
SDLVER=2.0.20
ZIG=$WORK/zig-x86_64-linux-$ZIGVER/zig

mkdir -p "$WORK" "$OUT"
cd "$WORK"

if [ ! -x "$ZIG" ]; then
    echo "== zig $ZIGVER"
    if [ -x "$HOME/sdlstatic-x86_64-linux-musl/zig-x86_64-linux-$ZIGVER/zig" ]; then
        cp -r "$HOME/sdlstatic-x86_64-linux-musl/zig-x86_64-linux-$ZIGVER" .
    else
        [ -f zig.tar.xz ] || cp "$HOME/sdlstatic-x86_64-linux-musl/zig.tar.xz" . 2>/dev/null || \
            curl -fsSLo zig.tar.xz "https://ziglang.org/download/$ZIGVER/zig-x86_64-linux-$ZIGVER.tar.xz"
        tar xf zig.tar.xz
    fi
fi

echo "== SDL2 $SDLVER for x86_64-windows-gnu"
[ -f SDL2-$SDLVER.tar.gz ] || cp "$HOME/sdlstatic-x86_64-linux-musl/SDL2-$SDLVER.tar.gz" .
[ -d SDL2-$SDLVER ] || tar xzf SDL2-$SDLVER.tar.gz

cd SDL2-$SDLVER
if [ ! -f Makefile ]; then
    rm -rf build include/SDL_config.h config.cache
    # host triple must look like mingw, otherwise configure writes a unix config
    CC="$ZIG cc -target x86_64-windows-gnu" AR=ar RANLIB=ranlib ./configure \
        --host=x86_64-w64-mingw32 --build=x86_64-pc-linux-gnu \
        --prefix="$PREFIX" --disable-shared --enable-static \
        --disable-audio --disable-render --disable-power \
        --disable-sensor --disable-filesystem --disable-loadso \
        --disable-libudev --disable-dbus --disable-ime --disable-fcitx \
        --disable-ibus
fi
# no windres in this toolchain; the version resource is optional
sed -i 's|^VERSION_OBJECTS = .*|VERSION_OBJECTS =|' Makefile
if [ ! -f "$PREFIX/lib/pkgconfig/sdl2.pc" ]; then
    make -j4
    make install
fi

# no pkg-config here: its cflags add -Dmain=SDL_main and its libs add SDL2main
# and -mwindows, while the tester is a plain console main() (SDL_MAIN_HANDLED)
echo "== rumbleSDLTest.exe"
"$ZIG" cc -target x86_64-windows-gnu -O2 -Wall -Wextra -static -s -mconsole \
    -I"$PREFIX/include/SDL2" -o "$OUT/rumbleSDLTest.exe" "$SRC/rumbletestSDL_win.c" \
    -L"$PREFIX/lib" -lSDL2 -lm -ldinput8 -ldxguid -ldxerr8 -luser32 -lgdi32 \
    -lwinmm -limm32 -lole32 -loleaut32 -lshell32 -lsetupapi -lversion -luuid
echo "built $OUT/rumbleSDLTest.exe"
