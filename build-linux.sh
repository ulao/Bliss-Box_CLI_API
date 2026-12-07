#!/bin/sh
# Build the Linux x86-64 static binary into linux/.
# Needs zig on PATH (https://ziglang.org), or set ZIG to its full path.
set -e

ZIG=${ZIG:-zig}

"$ZIG" cc -target x86_64-linux-musl -O2 -Wall -Wextra -s -static \
    -o linux/BlissBoxAPI_CLI BlissBoxAPI_CLI.c

echo "built linux/BlissBoxAPI_CLI"
