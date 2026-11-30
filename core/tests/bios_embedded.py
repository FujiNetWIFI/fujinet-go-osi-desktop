#!/usr/bin/env python3
"""Assert that a frontend executable carries the Challenger 1P's ROMs.

The ROMs (tools/roms/, embedded at the maintainer's direction: COMPLIANCE.md)
are compiled into every frontend, so each of the seven images must be found
whole in the binary.

usage: bios_embedded.py <binary> <rom-dir>
"""

import sys
from pathlib import Path

ROMS = ("monde01.u13", "basus01.u9", "basus02.u10", "basus03.u11", "basic3.rom",
        "basus04.u12", "chgsup2.u41")


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    binary = Path(sys.argv[1]).read_bytes()
    romdir = Path(sys.argv[2])
    missing = [n for n in ROMS if (romdir / n).read_bytes() not in binary]
    for n in missing:
        print(f"FAIL: {n} is not embedded in {sys.argv[1]}")
    if missing:
        return 1
    print(f"bios_embedded: all {len(ROMS)} ROM images embedded")
    return 0


if __name__ == "__main__":
    sys.exit(main())
