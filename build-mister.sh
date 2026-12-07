#!/bin/sh
# Build the MiSTer (ARMv7 hard-float) static binary into mister/.
# Needs zig on PATH (https://ziglang.org), or set ZIG to its full path.
set -e

ZIG=${ZIG:-zig}

"$ZIG" cc -target arm-linux-musleabihf -O2 -Wall -Wextra -s -static \
    -o mister/BlissBoxAPI_CLI BlissBoxAPI_CLI.c

echo "built mister/BlissBoxAPI_CLI"
