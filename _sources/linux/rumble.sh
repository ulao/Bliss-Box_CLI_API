#!/bin/sh
# rumble.sh - Linux launcher for rumbletest, same job as rumble.bat on Windows.
#   sh rumble.sh          opens the tester menu
#   sh rumble.sh 1        same, starting on device 1
cd "$(dirname "$0")" || exit 1
if [ ! -f ./rumbletest ]; then
    echo "rumbletest is missing from $(pwd)"
    exit 1
fi
[ -x ./rumbletest ] || chmod +x ./rumbletest 2>/dev/null
exec ./rumbletest "$@"
