#!/bin/sh
# rumbletestSDL.sh - launcher for the SDL2 build of the tester.
#   sh rumbletestSDL.sh            opens the tester menu
#   sh rumbletestSDL.sh 1          same, starting on device 1
#   sh rumbletestSDL.sh --diag     prints what SDL2 sees
cd "$(dirname "$0")" || exit 1
if [ ! -f ./rumbletestSDL ]; then
    echo "rumbletestSDL is missing from $(pwd)"
    echo "build it with: sh buildSDL.sh"
    exit 1
fi
[ -x ./rumbletestSDL ] || chmod +x ./rumbletestSDL 2>/dev/null
exec ./rumbletestSDL "$@"
