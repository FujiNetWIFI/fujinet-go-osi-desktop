# Compliance

Per-component provenance for `fujinet-go-osi-desktop`, written before the first
public build, in the family tradition (see `fujinet-go-channelf-desktop/COMPLIANCE.md`).

## What ships

| Component | Origin | Licence | How it enters the build |
|---|---|---|---|
| This application | this repository | GPL-3.0-or-later | — |
| **The 6502** (`core/osi/m6502.c`, `dasm6502.c`) | written for this project from the published behaviour of the NMOS 6502, checked bus cycle by bus cycle against Tom Harte's SingleStepTests | GPL-3.0-or-later | compiled into `osi_core` |
| **The Challenger 1P** (`core/osi/machine.c`, `video.c`, `sound.c`, `acia.c`) | written for this project; MAME's `src/mame/osi/osi.cpp` and `osi_v.cpp` (BSD-3-Clause; Curt Coder, Robbbert, Wilbert Pol) were the reference for the memory map, the keyboard matrix, `$D800`, the raster and the 630's tone, not a source of code | GPL-3.0-or-later | compiled into `osi_core` |
| **Ported from osiemu** (Ivo van Poorten's OSI emulator): the Model 630's colour output-stage model (`video.c`), the 600's DAC level table (`sound.c`), the typing table (`core/src/input.c`) and the joysticks' matrix wiring | [ivop/osiemu](https://github.com/ivop/osiemu) `src/video.c`, `src/sound.c`, `src/cooked.c`, `src/keyboard.c` | **BSD-2-Clause**, © 2024 Ivo van Poorten; the notice is kept in each file and the licence text is `LICENSES/osiemu-BSD-2-Clause.txt` (and below) | compiled into `osi_core` / `osi_session` |
| **The C1P's ROMs** (`tools/roms/`: the SYN600 monitor `monde01.u13`, Microsoft BASIC `basus01-04` and `basic3.rom`, the character generator `chgsup2.u41`; MAME's `sb2m600b` set, checked by CRC-32) | Ohio Scientific, Synertek, Microsoft | not freely licensed; **embedded at the maintainer's direction** (2026-11-30) | `tools/roms/embed-roms.py` compiles them into `osi_core` |
| **The FujiNet card's glue** (`core/osi/fujinet_card.c`) and its link (`boiplink.c`) | transposed from the firmware's MAME device, `fujinet-firmware` `pico/osic1p/emu/osic1p_fujinet.cpp` (BSD-3-Clause, © Thomas Cherryhomes) | GPL-3.0-or-later | compiled into `osi_core` |
| **The card firmware's own sources** (`c1p_card.c`, `c1p_disk.c` and their headers from `pico/osic1p/firmware`; `fujibus.c`, `fuji_iolink.c`, `fuji_tcache.c`, `fuji_pipe.h`, `fuji_ring.h` from `pico/common`) | `fujinet-firmware`, staged verbatim into `core/osi/fuji-generated/` by `cmake/StageFujiProto.cmake` | GPL-3.0-or-later (the FujiNet project's, © Thomas Cherryhomes) | compiled into `osi_core`, never patched |
| **The CONFIG client** (`autorun.65d`) | [`FujiNetWIFI/fujinet-config`](https://github.com/FujiNetWIFI/fujinet-config) `src/osic1p`, in the firmware's `data/webui/device_specific/BUILD_RS232/` | GPL-3.0 (the FujiNet project's) | in the FujiNet runtime's data; the card boots it from drive A |
| **FujiNet firmware** (`libfujinet`) | [`FujiNetWIFI/fujinet-firmware`](https://github.com/FujiNetWIFI/fujinet-firmware), PC target `RS232`, with `tools/fujinet/patches/` | GPL-3.0-or-later | built as a shared library by `tools/fujinet/build-fujinet-desktop.sh`, `dlopen`'d at run time |
| The session, debugger, Help and frontends (`core/src`, `core/debugger`, `frontends/{gnome,kde,windows,macos}`) | ported from the Channel F sibling's (this project's family, © Thomas Cherryhomes) | GPL-3.0-or-later | one executable per platform |
| GTK4, libadwaita (GNOME) / Qt6 (KDE) | the GNOME and Qt projects | LGPL-2.1-or-later / LGPL-3.0 | system libraries, dynamically linked |
| SDL3 | libsdl-org | Zlib | system package on Linux; linked statically on macOS and Windows |
| mbedTLS 3.6.x | Mbed-TLS | Apache-2.0 | for `libfujinet`: system package where it is a usable 3.x, otherwise the pinned source |

Everything above except the ROMs is GPL-3.0-or-later or compatible with it
(BSD-2-Clause and the other permissive licences are compatible): the combined
work is distributed under GPL-3.0.

## The ROMs

The Challenger 1P's ROMs are copyrighted by Ohio Scientific, Synertek and
Microsoft and are not freely licensed. They are compiled into every build of
this application at the maintainer's direction (Thomas Cherryhomes,
2026-11-30), as the ADAM and Studio II siblings' ROMs are. `embed-roms.py`
refuses any file whose size or CRC-32 is not MAME's; `core/tests/bios_embedded.py`
checks that each frontend executable carries all seven.

Disk images (OS-65D, games) are the user's own files or served from their own
FujiNet host; none ships with the application, and the tests that boot OS-65D
use a copy outside the repository.

## Test data

- `core/tests/data/m6502_harte.bin`: 24 tests of each opcode from Tom Harte's
  [SingleStepTests 6502](https://github.com/SingleStepTests/65x02) (MIT), packed
  by `tools/cpu/harte2bin.py`.
- `core/tests/data/6502_functional_test.bin`: Klaus Dormann's
  [6502 functional test](https://github.com/Klaus2m5/6502_65C02_functional_tests)
  (GPL-3.0), as published.

## osiemu's licence

```
BSD 2-Clause License

Copyright (c) 2024, Ivo van Poorten

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## Trademarks

"Ohio Scientific", "OSI", "Challenger", "Superboard" and "Microsoft" are
trademarks of their owners, used only to name the machine this program emulates.
This project is not affiliated with them.
