Bliss-Box API CLI - Linux x86-64
================================

One static binary, no libraries.

  chmod +x BlissBoxAPI_CLI
  ./BlissBoxAPI_CLI --diag
  ./BlissBoxAPI_CLI
  ./BlissBoxAPI_CLI --port 2
  ./BlissBoxAPI_CLI --help

The adapter appears as /dev/hidrawN (VID 16d0).  Opening it normally
needs root.  Either run with sudo, or install a udev rule:

  # /etc/udev/rules.d/99-blissbox.rules
  SUBSYSTEM=="hidraw", ATTRS{idVendor}=="16d0", MODE="0660", GROUP="plugdev"

then reload the rules, replug the adapter, and make sure your user is in
the plugdev group.

Built from ../BlissBoxAPI_CLI.c with:

  zig cc -target x86_64-linux-musl -O2 -s -static -o BlissBoxAPI_CLI BlissBoxAPI_CLI.c

Requires a kernel with hidraw support (normal on desktop Linux).
