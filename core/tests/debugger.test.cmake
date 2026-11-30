# The debugger engine's tests. They drive the host (core/osi/host.h) directly,
# with the console's own ROMs and a little program poked into RAM through the
# engine, so they need neither a session nor SDL; they link osi_core only.

# The FujiNet trace on byte streams built in the test: both directions, split
# frames, a send dropping a cut-short reply, repeats and repeated exchanges
# counted as one, the ring's limit and Clear.
osi_test(fujitrace_test fujitrace_test.c)
add_test(NAME fujitrace COMMAND fujitrace_test)

# The debugger contract (core/include/osidebug.h) on the host's machine: attach
# stops it, registers and their edits, every step kind (over a JSR, out by RTS),
# disassembly with labels and I/O comments, breakpoints of every class (exec,
# read incl. the 6502's dummy reads, write, access) with conditions and `old`,
# stop reasons, the trace ring, search, the gap-free memory map, symbols
# (built-ins and the three file formats), the I/O log, the card, Save, the
# prompt and its completion, detach, and a run to the monitor's keyboard routine
# with a break there. Run it 70+ times, 6-12 in parallel, after a change: it
# races the machine thread by design.
osi_test(debug_test debug_test.c)
add_test(NAME debug COMMAND debug_test)
set_tests_properties(debug PROPERTIES TIMEOUT 120)

# The debugger's memory tools (core/include/osimemtools.h): search parsing, the
# space-aware range parser, the watch list, trace filters, breakpoint text and
# region names. No machine.
osi_test(memtools_test memtools_test.c)
add_test(NAME memtools COMMAND memtools_test)

# The FujiNet trace through the card's real link: a stand-in FujiNet on
# loopback answers the card's FujiBus requests, and the trace shows both
# directions from the start of the link, attached or not.
osi_test(debug_fujinet_test debug_fujinet_test.c)
add_test(NAME debug_fujinet COMMAND debug_fujinet_test)
set_tests_properties(debug_fujinet PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
