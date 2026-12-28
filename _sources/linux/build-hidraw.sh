#!/bin/sh
# build-hidraw.sh - cross-build rumbleBlissBoxAPI (hidraw) for linux x86-64 and MiSTer armhf.
#   sh build-hidraw.sh <source dir> <output dir>
set -e
SRC=${1:-.}
OUT=${2:-.}
ZIG=$HOME/sdlstatic-x86_64-linux-musl/zig-x86_64-linux-0.17.1/zig
[ -x "$ZIG" ] || ZIG=$HOME/armsdl/zig-x86_64-linux-0.17.1/zig
mkdir -p "$OUT"

echo "== x86_64-linux-musl"
"$ZIG" cc -target x86_64-linux-musl -O2 -Wall -Wextra -static -s \
    -o "$OUT/rumbleBlissBoxAPI" "$SRC/rumbletest_api_hidraw.c"

echo "== arm-linux-musleabihf"
"$ZIG" cc -target arm-linux-musleabihf -O2 -Wall -Wextra -static -s \
    -o "$OUT/rumbleBlissBoxAPI-arm" "$SRC/rumbletest_api_hidraw.c"

echo "== done"
ls -l "$OUT"
