# FujiNet Go OSI Desktop

A native desktop emulator of the **Ohio Scientific Challenger 1P** with a
FujiNet card on its expansion connector: boot FujiNet's CONFIG, mount disks from
the SD folder or the network, boot OS-65D, play FujiNet games, or type in BASIC.
Part of the FujiNet Go desktop family (Linux GNOME and KDE, Windows, macOS).
The family will grow to the other OSI machines; the Challenger 1P is first.

| | |
|---|---|
| **Emulator** | This project's own C: an NMOS 6502 that is exact bus cycle by bus cycle (dummy reads and the read-modify-write double write included; all 2,560,000 of Tom Harte's 6502 tests and Klaus Dormann's functional test pass), and the C1P's Model 600 board: 4K or 8K of RAM, the 1K screen scanned as 32 x 32 or 64 x 16 characters, the keyboard matrix with its joysticks, `$D800`, the 8-bit DAC and the cassette ACIA. |
| **Machines** | Challenger 1P Series II (the 600 rev D: both screen modes, colour, the DAC) and Series I / Superboard II (32 x 32 only). 0.983 MHz or the 1.97 MHz speed-up; the original or the fixed BASIC. |
| **Model 630** | The colour/I/O expander: a 4-bit colour for each character cell (red, green, blue and invert, with osiemu's model of the board's output stage) and the tone generator. CONFIG and 5 Card Stud use it. |
| **Screen** | What a TV shows (24 x 24 from `$D085`, 48 x 12 from `$D08B`), the Superboard III's 32 x 28, or the whole screen memory. White, green or amber without the 630. |
| **ROMs** | Built in: the SYN600 monitor, Microsoft BASIC and the character generator (MAME's `sb2m600b` set, checked by CRC), at the maintainer's direction (`COMPLIANCE.md`). |
| **FujiNet card** | The FujiNet Challenger 1P card (`fujinet-firmware` `pico/osic1p`): 24K of RAM at `$2000`, the Model 610's floppy controller (a 6820 PIA and a 6850 ACIA at `$C000` playing `.65d` disks at the drive's bit rate, drives A and B) and the FujiNet pipe at `$C200`. Its sources (`c1p_card`, `c1p_disk`, the link and the track cache) are the card firmware's own, staged verbatim; it talks FujiBus to the in-process FujiNet over BoIP. |
| **Frontends** | GNOME (GTK4/libadwaita), KDE (Qt6 Widgets), macOS (AppKit/Metal), Windows (Win32/D3D11), each with the display, a Controllers window drawn from a photo of a real C1P, Preferences, a live FujiNet console log, built-in Help and a debugger. |
| **Packages** | Linux: Flatpak (GNOME and KDE runtimes), DEB, RPM, tar.gz. Windows: ZIP and an NSIS installer. macOS: one universal zip (Apple Silicon and Intel). |

The icon is the family mark in the C1P's colours, sampled from a photo of a
real one: the putty of its case (`#CDC5BA`) for the tile, the black of its keys
(`#0E0D12`) for the mark and the aluminium of its CHALLENGER 1P nameplate
(`#75859E`) for the centre disc. The UI accent is the putty with dark text on
it (dark variant `#6B6355` on light themes).

## Starting

The C1P powers on and its monitor asks `D/C/W/M ?`; the app answers **D**, so
the card boots FujiNet's CONFIG from drive A. Pick a host and a disk, mount it
in a drive, and boot. **Machine ▸ Break** (Pause) brings the question back:
**C** starts BASIC, **M** is the monitor.

**File ▸ Import Disk to SD…** copies a `.65d` image (OS-65D's layout), an
osiemu `.os5` (converted) or a zip of one into FujiNet's SD folder for CONFIG.
**File ▸ Cassette** plays a BASIC listing or a monitor `.lod` into the 300-baud
cassette port and records what SAVE sends.

## The keyboard

**Typing** keys (the default) give the C1P the characters you type, each as a
short press its keyboard scan sees; letters follow the C1P's SHIFT LOCK, which
starts down. **Positional** keys hold each C1P key for as long as the host key
in the same place is down, for games. **Edit ▸ Paste** types the clipboard in at
the speed BASIC takes it; **Copy Screen Text** copies the screen. Plain
Ctrl+letter is the C1P's CTRL, so the app's own shortcuts use Ctrl+Shift or the
function keys.

## Controllers (F9)

The C1P's keyboard as it looks on the real machine (putty deck, black keys, the
aluminium nameplate) and its two joysticks, which the 600 board wires into the
keyboard matrix. Click keys, drag the sticks; gamepads drive the joysticks. Map
mode rebinds any key or gamepad button.

## Debugger (F12)

Twelve tabs: Console, Disassembly, Memory (CPU, screen, colour and card RAM),
Breakpoints (exec, read, write, access, with conditions), Watches, Card & I/O
(the card's RAM blocks, floppy, pipe; the key matrix, `$D800`, the cassette),
Trace, History, Video (the visible area, the whole raster, the beam, the
character codes, the colour memory and the character set), Sound, Symbols (ld65
`-Ln` label files and maps) and FujiNet (every FujiBus packet).

## External FujiNet

A switch in Preferences makes the card dial another FujiNet instance at a
host:port you enter, e.g. `127.0.0.1:11528`, instead of starting the built-in
one.

## Building

```sh
cmake -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

fujinet-firmware is fetched at its pinned commit by the configure step, so a
plain `git clone` is enough. To develop against a working checkout of the card
firmware (absolute path):

```sh
cmake -B build -DFUJINET_SRC=$HOME/Workspace/fujinet-firmware
```

`-DFRONTEND=none` builds just the core, the session and the tests;
`-DOSI_CORE_ONLY=ON` builds only the core and its tests (no SDL3);
`-DWITH_FUJINET=OFF` skips the firmware build (the card runs with its link
down). `-DOSI_DISKS=<folder>` with the firmware rig's disks
(`pico/osic1p/tools/fetch-disks.sh`) adds the OS-65D boot test.

The core is C11. Qt >= 6.7 and GTK >= 4.16 are needed for the Linux frontends.
The macOS bundle needs macOS 13.3 or later.

### Testing headless

`core/tests/osi_headless` runs the whole app without a window from a script of
steps (`core/tests/scenarios/*.steps`: wait for text, type, press keys, dump the
screen), with the in-process FujiNet: `config_boot` boots CONFIG through the
card, `basic_typing` types into BASIC, `os65d33` mounts OS-65D in CONFIG and
boots it.

### The 6502

`core/tests/m6502_harte` runs 24 of each opcode's 10,000 SingleStepTests;
`tools/cpu/harte2bin.py <json dir> <out> 10000` packs the whole set for
`m6502_harte_test <out>`.

### Cross-building Windows on Linux

`.github/workflows/mingw-deps.sh` builds the static dependencies and the
toolchain file the Windows job uses; the job runs the tests under Wine.

## Ports

FujiNet's BoIP listener is on **11528** and its web admin UI on **11529**,
continuing the family's table so a standalone `fujinet-pc` or a sibling app
never collides:

| App | BoIP | Web UI |
|---|---|---|
| ADAM | 65216 | 65214 |
| Apple II | 1985 | 64001 |
| CoCo | 65504 | 64002 |
| Intellivision | 65503 | 64003 |
| MSX | 65505 | 64003 |
| Astrocade | 11500 | 11501 |
| ColecoVision | 11502 | 11503 |
| Atari 2600 | 11504 | 11505 |
| NES | 11506 | 11507 |
| Master System | 11508 | 11509 |
| Atari 7800 | 11510 | 11511 |
| H89 | 11512 | 11513 |
| Atari 800 | 11514 | 11515 |
| MS-DOS | 11516 | 11517 |
| Studio II | 11518 | 11519 |
| Odyssey 2 | 11520 | 11521 |
| Arcadia 2001 | 11522 | 11523 |
| Atari 5200 | 11524 | 11525 |
| Channel F | 11526 | 11527 |
| **OSI** | **11528** | **11529** |

## Installing the Flatpak

Each release has `online.fujinet.go.osi.gnome.flatpak` and `.kde.flatpak`:

```sh
flatpak install --user online.fujinet.go.osi.gnome.flatpak
```

or add the family's remote, `https://fujinetwifi.github.io/fujinet-go-desktop-flatpaks/`.

## Cutting a release

Pushing a `v*` tag builds every platform and, only if all of it passes,
publishes a **draft** release with `fujinet-go-osi-{gnome,kde}-<version>-Linux.{deb,rpm,tar.gz}`,
`fujinet-go-osi-<version>-windows.zip` and `-windows-setup.exe`,
`fujinet-go-osi-<version>-macos-universal.zip` and
`online.fujinet.go.osi.{gnome,kde}.flatpak`. The version is declared in the
tree (`project(… VERSION …)` and both metainfo files, which template it);
`check-version` stops the release if they disagree. Running the workflow by hand
is a dry run.

## Licence

GPL-3.0-or-later. See `COMPLIANCE.md` for per-component provenance (osiemu's
BSD-2-Clause parts, the ROMs). "Ohio Scientific", "Challenger" and "Superboard"
are trademarks of their owners, used to name the machine emulated; this project
is not affiliated with them.
