Bliss-Box API CLI
=================

A menu driven command line version of the Bliss-Box API tool.
Windows: one exe, no DLLs, no runtime, no installer.
Linux / MiSTer: one static binary, no libraries.

Run
---
  BlissBoxAPI_CLI.exe              start the menus
  BlissBoxAPI_CLI.exe --port 2     start on player port 2
  BlissBoxAPI_CLI.exe --diag       list Bliss-Box devices and ports
  BlissBoxAPI_CLI.exe --no-color   plain text (for logs / screen readers)
  BlissBoxAPI_CLI.exe --help

The tool scans player ports 1-4 (VID 16D0, PID 0D04-0D07).  If one
adapter answers it is used directly; if several answer you pick one.

Menus
-----
  1   Status monitor        live controller, firmware, modes, pressure bars
  2   Adapter info          one shot details + EEPROM snapshot
  3   Modes                 hotswap, UDLR, analog to d-pad, autopause, d-pad only
  4   Rumble test           large / small / both, strength, duration, stop
  5   Stick range           default / N64 / GameCube / Atari 5200 / Wii / custom
  6   Button mapping        presets, per button edit, apply or save
  7   Talk to controller    native transfer, shows the reply
  8   Pressure              live bars (all 12 analogs), HID analog defaults
  9   EEPROM                hex dump, decoded fields, save to .bin
 10   VMU LCD               read, ASCII preview, save BMP, upload bmp/lcd/vms
 11   Player ID             change the adapter player number
 12   Save / defaults / reset, send hotkey
 13   Firmware update       flash an Intel HEX file (GPA or 4-Play)
 14   Memory card           PSX card probe (experimental, raw frame)
 15   Raw feature report    read / write any report (for support work)
 16   Change port
 17   Advanced              turbo speed, latency, alt map / forced ID

Every submenu uses numbers and B to go back.  Enter keeps a value.

Notes
-----
- Modes changes apply immediately.  "S" writes them to EEPROM; without
  saving they are lost on reset.
- Save, player ID, stick range, mapping and pressure defaults write
  EEPROM.  Flash has a limited number of writes: test first, save once.
- Restore defaults clears every setting and needs a reset.
- Changing the player ID needs a reset (menu 12) before the new ID is used.
- Firmware update: hold the adapter reset button, plug in, choose the
  model, choose the .hex, type FLASH.  Keep the button down until done.
- PSX memory card handling in the GUI is still in development; the CLI
  gives you a raw frame read.  Dreamcast / N64 card managers are not
  included.
- The LCD preview is ASCII so it works in any console.  "Save image"
  writes a 48x32 BMP you can open in an image viewer.
- Pressure bars need a Dual Shock 2 (or another pad that reports
  pressure).  Other pads show the info fields only.
- A Dual Shock 2 has 12 pressure analogs, but USB HID has room for only
  8 axes and the two sticks already use 4.  The analog defaults choose
  which 4 pressure channels normal HID sees; the API still reads all 12
  in the live view.

Firmware support
----------------
Report 0x11 works on 3.x and 4.x.  Some calls (range transfer, native
talk, pressure) behave differently on old firmware; if a menu stays
silent, check the firmware version in the header.

Build
-----
  build.bat          MSVC 2022 x64, static runtime (/MT)
  cl /O2 /MT BlissBoxAPI_CLI.c /link setupapi.lib hid.lib
  build-linux.sh     Linux x86-64 static (zig)
  build-mister.sh    MiSTer ARMv7 static (zig)

Linux / MiSTer
--------------
Ready to run binaries are in linux/ (x86-64) and mister/ (ARMv7).

  chmod +x BlissBoxAPI_CLI
  ./BlissBoxAPI_CLI --diag
  ./BlissBoxAPI_CLI

The adapter is /dev/hidrawN (VID 16d0); opening it usually needs root
or a udev rule.  See linux/README.txt and mister/README.txt.

Source layout: one file.  HID access is SetupAPI + hid.dll feature
reports (HidD_SetFeature / HidD_GetFeature) on Windows, /dev/hidraw
with HIDIOCSFEATURE / HIDIOCGFEATURE on Linux and MiSTer.  Protocol
constants are documented in the file header.

Report ids
----------
  0x11 info (5 bytes)      0x12 command (8)
  0x13 mapper (28)         0x14 LCD write (192)
  0x15 pressure (12)       0x16 native reply
  0x17 EEPROM (48)         0x18 LCD read (193)

Commands on 0x12: 01 modes, 02 extended, 03 turbo, 04 large rumble,
05 small rumble, 06 range mask, 08 player, 10 reset, 20 pressure,
25 data block, 80 hotkey, ff save / defaults (option byte).
