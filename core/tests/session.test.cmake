# The session's tests: they need the session layer, which needs SDL3.
if(NOT TARGET osi_session)
  return()
endif()

function(osi_session_test name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE osi_session)
  target_include_directories(${name} PRIVATE "${CMAKE_SOURCE_DIR}/core/src"
    "${CMAKE_SOURCE_DIR}/core/debugger")
  target_compile_definitions(${name} PRIVATE _GNU_SOURCE _DEFAULT_SOURCE
    OSI_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  set_target_properties(${name} PROPERTIES C_STANDARD 11)
  if(WIN32)
    target_link_options(${name} PRIVATE -static)
  endif()
endfunction()

# The whole app headless: a session with the in-process FujiNet, a script of
# steps like a user, the screen read as text (core/tests/scenarios).
osi_session_test(osi_headless osi_headless.c)

# CONFIG boots through the card's floppy from the real FujiNet and lists its
# hosts. SKIPs (77) when the runtime was not built. Serial: it owns the ports.
add_test(NAME config_boot
         COMMAND osi_headless --steps "${CMAKE_CURRENT_SOURCE_DIR}/scenarios/config_boot.steps")
set_tests_properties(config_boot PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL ON)

# CONFIG's C COPY on SD, compared byte for byte (issue #1). The disk copied
# is CONFIG's own, from the runtime build; SKIPs without the runtime.
add_test(NAME config_copy
         COMMAND ${CMAKE_COMMAND}
                 "-DHEADLESS=$<TARGET_FILE:osi_headless>"
                 "-DEMULATOR=${CMAKE_CROSSCOMPILING_EMULATOR}"
                 "-DSTEPS=${CMAKE_CURRENT_SOURCE_DIR}/scenarios/config_copy.steps"
                 "-DDISK=${CMAKE_SOURCE_DIR}/tools/fujinet/work/out/data/autorun.65d"
                 "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/config_copy"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/config_copy.cmake")
set_tests_properties(config_copy PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED:"
                     TIMEOUT 180 RUN_SERIAL ON)

# BASIC from cold, typed through the typing table, no FujiNet.
add_test(NAME basic_typing
         COMMAND osi_headless --fujinet-lib "" --set boot_fujinet=0
                 --steps "${CMAKE_CURRENT_SOURCE_DIR}/scenarios/basic_typing.steps")
set_tests_properties(basic_typing PROPERTIES TIMEOUT 120)

# OS-65D 3.3 through CONFIG (local only: the disk is the firmware rig's,
# OSI_DISKS=<dir of .65d images>; SKIPs without it).
set(OSI_DISKS "$ENV{OSI_DISKS}" CACHE PATH "Folder of the firmware rig's .65d disks (local tests)")
if(OSI_DISKS AND EXISTS "${OSI_DISKS}/os65d33.65d")
  add_test(NAME os65d33
           COMMAND osi_headless --import "${OSI_DISKS}/os65d33.65d"
                   --steps "${CMAKE_CURRENT_SOURCE_DIR}/scenarios/os65d33.steps")
  set_tests_properties(os65d33 PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 RUN_SERIAL ON)
  add_test(NAME drives33
           COMMAND osi_headless --import "${OSI_DISKS}/os65d31.65d"
                   --import "${OSI_DISKS}/os65d32.65d" --import "${OSI_DISKS}/os65d33.65d"
                   --steps "${CMAKE_CURRENT_SOURCE_DIR}/scenarios/drives33.steps")
  set_tests_properties(drives33 PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 RUN_SERIAL ON)
endif()

# The host at real speed: the prompt, the frame size, 60 Hz within 2% at both
# clock speeds.
osi_test(boot_smoke boot_smoke.c)
add_test(NAME boot_smoke COMMAND boot_smoke)
set_tests_properties(boot_smoke PROPERTIES TIMEOUT 60)

# The external-FujiNet address field's parser.
osi_session_test(hostport_test hostport_test.c)
add_test(NAME hostport COMMAND hostport_test)

# External FujiNet: the card dials a stand-in listener and no built-in runtime
# is started. SKIPs (77) on Windows (POSIX sockets).
osi_session_test(external_test external_test.c)
add_test(NAME external COMMAND external_test)
set_tests_properties(external PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)

# The audio ring: rate control, the prime gate, the emergency trim.
osi_test(audioring_test audioring_test.c)
add_test(NAME audioring COMMAND audioring_test)

# The Help covers the contexts, the settings, the prompt, the shortcuts.
osi_session_test(help_test help_test.c)
add_test(NAME help COMMAND help_test)

# The Controllers window's layout: every key once, no overlaps, the hit test,
# the stick's gesture.
osi_session_test(controls_test controls_test.c)
add_test(NAME controls COMMAND controls_test)

# The bindings: positional defaults, joysticks, BREAK, steal, persistence.
osi_session_test(bindings_test bindings_test.c)
add_test(NAME bindings COMMAND bindings_test)

# Import Disk to SD: .65d, .os5, a zip of one; where a dropped file goes.
osi_session_test(media_test media_test.c)
add_test(NAME media COMMAND media_test)

# The user's FujiNet tree: the first run, and an update reaching data/ (CONFIG's
# disk) without losing the saved settings.
osi_session_test(provision_test provision_test.c)
add_test(NAME provision COMMAND provision_test)

# The contract with a running C1P and no FujiNet: BASIC typed, SHIFT LOCK,
# positional keys and the pointer, the card's NVRAM, a cassette LOAD, BREAK,
# the display area at a power cycle.
osi_session_test(session_test session_test.c)
add_test(NAME session COMMAND session_test)
set_tests_properties(session PROPERTIES TIMEOUT 180)

# The gamepad layer's pure helpers (the stick's hysteresis, its directions as
# joystick contacts, pads to joysticks), and SDL's gamepad subsystem starting
# and stopping with no hardware.
osi_session_test(gamepad_test gamepad_test.c)
add_test(NAME gamepad COMMAND gamepad_test)
