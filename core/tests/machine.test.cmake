# The 6502 and the machine, no session.

# Tom Harte's per-cycle 6502 tests (MIT): 24 of every opcode's 10000, packed
# by tools/cpu/harte2bin.py into data/m6502_harte.bin. Pass a full pack as the
# argument to run them all (core/tests/m6502_harte_test.c).
osi_test(m6502_harte_test m6502_harte_test.c)
target_compile_definitions(m6502_harte_test PRIVATE
  HARTE_DEFAULT="${CMAKE_CURRENT_SOURCE_DIR}/data/m6502_harte.bin")
add_test(NAME m6502_harte COMMAND m6502_harte_test)

# Klaus Dormann's 6502 functional test (GPL-3.0), as published.
osi_test(m6502_dormann_test m6502_dormann_test.c)
target_compile_definitions(m6502_dormann_test PRIVATE
  DORMANN_BIN="${CMAKE_CURRENT_SOURCE_DIR}/data/6502_functional_test.bin")
add_test(NAME m6502_dormann COMMAND m6502_dormann_test)

# The C1P from power-on: the ROM's D/C/W/M? in the TV's window, BASIC's cold
# start (both BASIC ROMs, 4K and 8K), the keyboard matrix, 64 x 16 and the
# 630's colour memory and decode, the DAC and the tone, the cassette.
osi_test(machine_test machine_test.c)
add_test(NAME machine COMMAND machine_test)
