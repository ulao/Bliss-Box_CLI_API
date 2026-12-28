#!/bin/sh
# rumble.sh - MiSTer launcher for rumbletest (BlisSTer / any FF pad).
#
#   sh rumble.sh          open the tester menu
#   sh rumble.sh 1        same, starting on device 1
#   sh rumble.sh --diag   report every input node, its FF effects, permissions
#                         and whether a test effect uploads (start here)
#   sh rumblecheck.sh     --diag plus ini, usb, input list and dmesg in one file
#
# Copy rumbletest + rumble.sh to /media/fat/BlisSTer/ (or /media/fat/Scripts/
# to get a Scripts-menu entry) and run it over SSH:
#
#   ssh root@mister.local      (password: 1)
#   cd /media/fat/BlisSTer
#   chmod +x rumbletest rumble.sh
#   ./rumble.sh
#
# MiSTer notes: rumble=1 must be set in MiSTer.ini, the controller has to be
# in XInput mode, and the tool wants root because the menu core opens the
# input devices itself.

cd "$(dirname "$0")" || exit 1

if [ ! -f ./rumbletest ]; then
    echo "rumbletest is missing from $(pwd)"
    exit 1
fi

[ -x ./rumbletest ] || chmod +x ./rumbletest 2>/dev/null

if [ "$(id -u)" != "0" ]; then
    echo "note: not root - FF access may be refused (try: sudo ./rumble.sh)"
fi

exec ./rumbletest "$@"
