# tools/roms

The Challenger 1P's ROMs, MAME's `sb2m600b` set, compiled into every build by
`embed-roms.py` (at the maintainer's direction; see COMPLIANCE.md). The build
checks each file's size and CRC-32 before it embeds it.

| file          | CRC-32     | what                                               |
|---------------|------------|----------------------------------------------------|
| `monde01.u13` | `95a44d2e` | SYN600 monitor, $F800-$FFFF (the C1P runs its upper 1K) |
| `basus01.u9`  | `f4f5dec0` | Microsoft BASIC, $A000                             |
| `basus02.u10` | `0039ef6a` | BASIC, $A800                                       |
| `basus03.u11` | `ca25f8c1` | BASIC, $B000 (the original)                        |
| `basic3.rom`  | `ac37d575` | BASIC, $B000 with the garbage-collection fix       |
| `basus04.u12` | `8ee6030e` | BASIC, $B800                                       |
| `chgsup2.u41` | `735f5e0a` | the character generator (256 8x8 glyphs)           |

Preferences > Machine > BASIC picks the original or the fixed $B000 ROM.
