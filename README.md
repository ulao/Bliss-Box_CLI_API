# Bliss-Box API CLI

A menu driven command line version of the Bliss-Box API tool for Windows,
Linux and MiSTer. One exe (one static binary on Linux / MiSTer), no DLLs,
no installer: it talks to the adapter over HID with the same feature
reports the official API tool and Device Buddy use.

```
================================================================
  Bliss-Box API CLI   menu driven HID tool for Bliss-Box adapters
  Port 1   PSX Dual Shock 2   FW 4.5   player 1
  modes: UDLR
================================================================

  [1] Status monitor                 live controller / pressure view
  [2] Adapter info
  [3] Modes                          hotswap, UDLR, combos, autopause
  ...
```

## Run

```
BlissBoxAPI_CLI.exe              start the menus
BlissBoxAPI_CLI.exe --port 2     start on player port 2
BlissBoxAPI_CLI.exe --diag       list Bliss-Box devices and ports
BlissBoxAPI_CLI.exe --no-color   plain text (logs, screen readers)
BlissBoxAPI_CLI.exe --help
```

Linux and MiSTer use the same switches:

```
./BlissBoxAPI_CLI                start the menus
./BlissBoxAPI_CLI --port 2       start on player port 2
./BlissBoxAPI_CLI --diag         list Bliss-Box devices and ports
./BlissBoxAPI_CLI --no-color     plain text
./BlissBoxAPI_CLI --help
```

The tool scans player ports 1-4 (VID `16D0`, PID `0D04`-`0D07`). If one
adapter answers it is used directly; if several answer you pick one.

## Menus

| # | Menu | What it does |
|---|------|--------------|
| 1 | Status monitor | live controller, firmware, player, modes, PSX pressure bars |
| 2 | Adapter info | one shot details plus an EEPROM snapshot |
| 3 | Modes | hotswap, UDLR, analog to d-pad, autopause, d-pad only |
| 4 | Rumble test | large / small / both, strength, duration, stop |
| 5 | Stick range | default / N64 / GameCube / Atari 5200 / Wii / custom |
| 6 | Button mapping | presets, per button edit, apply or save |
| 7 | Talk to controller | native transfer, shows the reply |
| 8 | Pressure | live bars for all 12 analogs, which 4 go over HID |
| 9 | EEPROM | hex dump, decoded fields, save to `.bin` |
| 10 | VMU LCD | read, ASCII preview, save BMP, upload bmp / lcd / vms |
| 11 | Player ID | change the adapter player number |
| 12 | Maintenance | save, restore defaults, reset, send hotkey |
| 13 | Firmware update | flash an Intel HEX file (GPA or 4-Play) |
| 14 | Memory card | PSX card probe (experimental, raw frame) |
| 15 | Raw feature report | read / write any report (support work) |
| 16 | Change port | rescan and select another adapter |
| 17 | Advanced | turbo speed, latency, alt map / forced ID |

Every submenu uses numbers and `B` to go back. Enter keeps a value.

## Notes

- Modes changes apply immediately. `S` writes them to EEPROM; without
  saving they are lost on reset.
- Save, player ID, stick range, mapping and pressure defaults write
  EEPROM. Flash has a limited number of writes: test first, save once.
- Restore defaults clears every setting and needs a reset.
- Changing the player ID needs a reset (menu 12) before the new ID is used.
- Firmware update: hold the adapter reset button, plug in, choose the
  model, choose the `.hex`, type `FLASH`. Keep the button down until done.
- PSX memory card handling in the GUI is still in development; the CLI
  gives you a raw frame read. Dreamcast / N64 card managers are not
  included.
- The LCD preview is ASCII so it works in any console. "Save image"
  writes a 48x32 BMP you can open in an image viewer.
- Pressure bars need a Dual Shock 2 (or another pad that reports
  pressure). Other pads show the info fields only.
- A Dual Shock 2 has 12 pressure analogs, but USB HID has room for only
  8 axes and the two sticks already use 4. The analog defaults choose
  which 4 pressure channels normal HID sees; the API still reads all 12
  in the live view.

## Build

Windows:

```
build.bat
```

or

```
cl /nologo /O2 /MT /W3 BlissBoxAPI_CLI.c /link setupapi.lib hid.lib
```

Linux x86-64 and MiSTer (ARMv7) use the same source with the hidraw
backend. Both scripts need [zig](https://ziglang.org) on `PATH` (or set
`ZIG` to the full path):

```
./build-linux.sh     # linux/BlissBoxAPI_CLI
./build-mister.sh    # mister/BlissBoxAPI_CLI
```

or

```
zig cc -target x86_64-linux-musl -O2 -s -static -o linux/BlissBoxAPI_CLI BlissBoxAPI_CLI.c
zig cc -target arm-linux-musleabihf -O2 -s -static -o mister/BlissBoxAPI_CLI BlissBoxAPI_CLI.c
```

The Windows build uses the MSVC x64 static runtime (`/MT`), so the exe
needs nothing beyond Windows. `build.bat` calls `vcvars64.bat` from
Visual Studio 2022; adjust that path if your install is elsewhere. The
Linux and MiSTer builds are static musl binaries, so they need no
libraries on the target.

## Protocol

HID access is SetupAPI plus `hid.dll` feature reports
(`HidD_SetFeature` / `HidD_GetFeature`) on Windows, and `/dev/hidraw`
with `HIDIOCSFEATURE` / `HIDIOCGFEATURE` on Linux and MiSTer. Everything
is in `BlissBoxAPI_CLI.c`.

| Report | Use | Size |
|--------|-----|------|
| `0x11` | info | 5 |
| `0x12` | command | 8 |
| `0x13` | mapper | 28 |
| `0x14` | LCD write | 192 |
| `0x15` | pressure | 12 |
| `0x16` | native reply | 256 |
| `0x17` | EEPROM | 48 |
| `0x18` | LCD read | 193 |

Commands on `0x12`: `01` modes, `02` extended, `03` turbo, `04` large
rumble, `05` small rumble, `06` range mask, `08` player, `10` reset,
`20` pressure, `25` data block, `80` hotkey, `FF` save / defaults
(option byte).

## Status

Compiled and menu-tested on Windows with a simulated adapter, and built
and launched on Linux (x86-64 static). The USB paths have not been
verified against hardware in this repo; report what your adapter does
and it will be fixed.
