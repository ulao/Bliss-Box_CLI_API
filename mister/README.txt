Bliss-Box API CLI - MiSTer (ARMv7)
==================================

One static ARM binary, hard-float EABI5, no libraries.

Copy this folder to the MiSTer, for example /media/fat/BlissBoxAPI_CLI/,
then over SSH:

  cd /media/fat/BlissBoxAPI_CLI
  chmod +x BlissBoxAPI_CLI
  ./BlissBoxAPI_CLI --diag
  ./BlissBoxAPI_CLI

Run it as root (the default MiSTer SSH login) so /dev/hidraw* can be
opened, or install the udev rule described in ../linux/README.txt.

The MiSTer kernel must expose the adapter as /dev/hidrawN.  Check with:

  ls /dev/hidraw*
  cat /sys/class/hidraw/hidraw*/device/uevent

Built from ../BlissBoxAPI_CLI.c with:

  zig cc -target arm-linux-musleabihf -O2 -s -static -o BlissBoxAPI_CLI BlissBoxAPI_CLI.c
