# config_copy -- CONFIG's C COPY through the card and the in-process FujiNet
# (issue #1): SD:/copyme.65d copied into SD:/COPIES/ must land byte for byte.
# Run as cmake -P with HEADLESS (osi_headless), EMULATOR (empty, or wine),
# STEPS (scenarios/config_copy.steps), DISK (any .65d) and WORK (a scratch dir).
# Prints SKIPPED with no FujiNet runtime (the test's SKIP_REGULAR_EXPRESSION).

if(NOT EXISTS "${DISK}")
  message("SKIPPED: no FujiNet runtime (${DISK})")
  return()
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/data/fujinet/SD/COPIES")
configure_file("${DISK}" "${WORK}/copyme.65d" COPYONLY)

execute_process(
  COMMAND ${EMULATOR} "${HEADLESS}" --config "${WORK}/config" --data "${WORK}/data"
          --import "${WORK}/copyme.65d" --steps "${STEPS}"
  RESULT_VARIABLE rc)
if(rc EQUAL 77)
  message("SKIPPED: osi_headless found no FujiNet runtime")
  return()
endif()
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "the CONFIG scenario failed (${rc})")
endif()

set(copy "${WORK}/data/fujinet/SD/COPIES/copyme.65d")
if(NOT EXISTS "${copy}")
  message(FATAL_ERROR "no copy at ${copy}")
endif()
file(SHA256 "${WORK}/copyme.65d" want)
file(SHA256 "${copy}" have)
if(NOT want STREQUAL have)
  message(FATAL_ERROR "the copy differs from the disk")
endif()
message("config_copy: the copy matches the disk")
