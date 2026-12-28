#!/bin/sh
# buildSDL.sh - compile rumbletestSDL against the SDL2 on this machine.
#
#   sh buildSDL.sh
#
# Needs the SDL2 development files (headers + libSDL2):
#   Debian/Ubuntu:  sudo apt install libsdl2-dev
#   Fedora:         sudo dnf install SDL2-devel
#   Arch:           sudo pacman -S sdl2
#   MiSTer:         no SDL2 dev files on the device; build elsewhere.
set -e
cd "$(dirname "$0")"

if pkg-config --exists sdl2 2>/dev/null; then
    SDL_CFLAGS=$(pkg-config --cflags sdl2)
    SDL_LIBS=$(pkg-config --libs sdl2)
elif command -v sdl2-config >/dev/null 2>&1; then
    SDL_CFLAGS=$(sdl2-config --cflags)
    SDL_LIBS=$(sdl2-config --libs)
else
    echo "SDL2 development files not found." >&2
    echo "  Debian/Ubuntu: sudo apt install libsdl2-dev" >&2
    echo "  Fedora:        sudo dnf install SDL2-devel" >&2
    echo "  Arch:          sudo pacman -S sdl2" >&2
    exit 1
fi

${CC:-cc} -O2 -Wall -Wextra $SDL_CFLAGS -o rumbletestSDL rumbletestSDL.c $SDL_LIBS
echo "built $(pwd)/rumbletestSDL"
