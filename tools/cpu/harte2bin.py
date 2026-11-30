#!/usr/bin/env python3
"""Pack Tom Harte's 6502 SingleStepTests (MIT, github.com/SingleStepTests/65x02,
6502/v1/XX.json) into the compact binary core/tests/m6502_harte_test.c reads.

usage: harte2bin.py <json-dir> <out.bin> [tests-per-opcode]

Each record: opcode u8; initial pc u16le, s a x y p u8, nram u8, nram x
(addr u16le, val u8); the same for final; ncycles u8, ncycles x (addr u16le,
val u8, write u8). The committed golden (core/tests/data/m6502_harte.bin) keeps
the first 24 tests of every opcode; pass 10000 for the whole set.
"""

import json
import struct
import sys
from pathlib import Path


def state(out, st):
    out += struct.pack("<HBBBBB", st["pc"], st["s"], st["a"], st["x"], st["y"], st["p"])
    out += struct.pack("<B", len(st["ram"]))
    for addr, val in st["ram"]:
        out += struct.pack("<HB", addr, val)


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    src, dst = Path(sys.argv[1]), Path(sys.argv[2])
    per = int(sys.argv[3]) if len(sys.argv) == 4 else 24
    out = bytearray(b"H6502\x01")
    count = 0
    for op in range(256):
        tests = json.loads((src / f"{op:02x}.json").read_text())
        for t in tests[:per]:
            out += struct.pack("<B", op)
            state(out, t["initial"])
            state(out, t["final"])
            out += struct.pack("<B", len(t["cycles"]))
            for addr, val, kind in t["cycles"]:
                out += struct.pack("<HBB", addr, val, 1 if kind == "write" else 0)
            count += 1
    dst.write_bytes(bytes(out))
    print(f"{count} tests, {len(out)} bytes -> {dst}")


if __name__ == "__main__":
    main()
