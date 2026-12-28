#!/bin/sh
# rumblecheck.sh - collect everything needed to see why rumble is silent on MiSTer.
#
#   cd /media/fat/BlisSTer
#   chmod +x rumblecheck.sh
#   ./rumblecheck.sh
#
# Prints the report and also leaves it in /media/fat/rumble-diag.txt so it can be
# copied off the MiSTer (or pasted here).

OUT=/media/fat/rumble-diag.txt
cd "$(dirname "$0")" 2>/dev/null

{
    echo "===== date ====="
    date
    uname -a
    cat /MiSTer.version 2>/dev/null

    echo
    echo "===== user ====="
    id

    echo
    echo "===== MiSTer.ini rumble related ====="
    if [ -f /media/fat/MiSTer.ini ]; then
        grep -inE '^[[:space:]]*(rumble|wheel_force|wheel_range|blisster|no_merge|debug|fast_polling)' /media/fat/MiSTer.ini
        echo "(blank above = none of those keys set, rumble defaults to on)"
    else
        echo "no /media/fat/MiSTer.ini"
    fi

    echo
    echo "===== what is plugged in (usb) ====="
    if command -v lsusb >/dev/null 2>&1; then
        lsusb
    else
        cat /sys/kernel/debug/usb/devices 2>/dev/null | grep -E '^(T:|P:|S:|I:)' || echo "no lsusb and no usb debugfs"
    fi

    echo
    echo "===== kernel input devices ====="
    cat /proc/bus/input/devices 2>/dev/null || echo "no /proc/bus/input/devices"

    echo
    echo "===== /dev/input ====="
    ls -l /dev/input/ 2>/dev/null

    echo
    echo "===== who holds an event node (the menu does) ====="
    for p in /proc/[0-9]*; do
        for f in "$p"/fd/*; do
            l=$(readlink "$f" 2>/dev/null) || continue
            case "$l" in
                /dev/input/event*)
                    echo "$(basename "$p") $(cat "$p/comm" 2>/dev/null) -> $l"
                    ;;
            esac
        done
    done 2>/dev/null

    echo
    echo "===== kernel log (input / hid / ff) ====="
    dmesg 2>/dev/null | grep -iE 'ff-|force feedback|input:|hid-|xpad|blisster|usbhid' | tail -80

    echo
    echo "===== rumbletest --diag ====="
    if [ -x ./rumbletest ]; then
        ./rumbletest --diag
    else
        echo "./rumbletest not found or not executable here ($(pwd))"
    fi
} 2>&1 | tee "$OUT"

echo
echo "report saved to $OUT"
