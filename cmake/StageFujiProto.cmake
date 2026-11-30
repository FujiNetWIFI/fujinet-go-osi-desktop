# Provide the fujinet-firmware checkout (see cmake/Dependencies.cmake) and
# stage the FujiNet Challenger 1P card's own sources into core/osi/fuji-generated,
# which is what core/CMakeLists.txt compiles into the emulator core.
#
# These are the card firmware's OWN sources, from two roots:
#
#   pico/osic1p/firmware  c1p_card.c / c1p_card.h (the card: its RAM blocks,
#                      the settings CONTROL takes, the INFO stream, the bus
#                      decode c1p_peek / c1p_write), c1p_disk.c / c1p_disk.h (the
#                      Model 610's PIA and ACIA playing .65d tracks at bit-rate
#                      timing), c1p_inline.h and fuji_tcache_cfg.h (the track
#                      cache's shape: two drives of nine 256-byte blocks a track)
#   pico/common         fujibus.c / fujibus.h (the SLIP + FujiBus wire codec),
#                      fuji_iolink.c / .h (the one link to the ESP32: the pipe's
#                      host frames, the cache's sector traffic), fuji_tcache.c / .h
#                      (the track cache), fuji_pipe.h and fuji_ring.h
#
# The firmware's pico/osic1p/emu/apply.sh grafts the identical set into a
# MAME tree; this file is that graft for this repository. Emulator and card
# stay identical by construction, not by discipline: nothing here is patched,
# only copied. The one port-specific file, the card's glue, is this
# repository's own core/osi/fujinet_card.c (transposed from the firmware's MAME
# device, pico/osic1p/emu/osic1p_fujinet.cpp), and its TCP link is
# core/osi/boiplink.c.
#
# apply.sh additionally renames symbols (fujins.h) because several FujiNet
# cards share one MAME binary, and every .c to .cpp for MAME's precompiled
# header. Only one card is ever linked here and the sources are C, so neither
# is reproduced.
#
# Staging is automatic: it runs when the staged tree is missing, when the pin
# has moved, when this file changes, or on demand with -DFUJI_RESTAGE=ON
# (which is also how to pick up uncommitted edits in a working checkout
# pointed at by FUJINET_SRC).

set(FUJI_GEN "${CMAKE_SOURCE_DIR}/core/osi/fuji-generated")

option(FUJI_RESTAGE "Re-stage the FujiNet protocol sources from the firmware checkout" OFF)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

osi_provide_dependency(
  NAME fujinet-firmware
  PATH third_party/fujinet-firmware
  URL "${FUJINET_URL}"
  COMMIT "${FUJINET_COMMIT}"
  SENTINEL build.sh
  OVERRIDE FUJINET_SRC
  RESULT FUJINET_DIR)

set(FUJI_PROTO_DIR "${FUJINET_DIR}/pico")
if(NOT EXISTS "${FUJI_PROTO_DIR}/osic1p/firmware/include/c1p_card.h"
   OR NOT EXISTS "${FUJI_PROTO_DIR}/common/include/fuji_iolink.h")
  message(FATAL_ERROR
    "${FUJINET_DIR} has no pico/osic1p/firmware/include/c1p_card.h or "
    "pico/common/include/fuji_iolink.h -- see cmake/Dependencies.cmake.")
endif()

# The exact file list apply.sh grafts into MAME, relative to pico/.
set(FUJI_STAGE_FILES
  osic1p/firmware/src/c1p_card.c
  osic1p/firmware/src/c1p_disk.c
  osic1p/firmware/include/c1p_card.h
  osic1p/firmware/include/c1p_disk.h
  osic1p/firmware/include/c1p_inline.h
  osic1p/firmware/include/fuji_tcache_cfg.h
  common/src/fujibus.c
  common/src/fuji_iolink.c
  common/src/fuji_tcache.c
  common/include/fujibus.h
  common/include/fuji_iolink.h
  common/include/fuji_tcache.h
  common/include/fuji_pipe.h
  common/include/fuji_ring.h)

# What the staged tree was made from: the source identity plus a hash of this
# file (the only transform), so that editing the stage re-stages rather than
# silently leaving the old result in place.
set(_fuji_head "")
if(GIT_EXECUTABLE)
  execute_process(
    COMMAND ${GIT_EXECUTABLE} -C "${FUJINET_DIR}" rev-parse HEAD
    OUTPUT_VARIABLE _fuji_head OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
endif()
if(NOT _fuji_head)
  set(_fuji_head "${FUJINET_COMMIT} ${FUJINET_DIR}")
endif()
file(SHA256 "${CMAKE_CURRENT_LIST_FILE}" _fuji_stage_hash)
set(_fuji_want "${_fuji_head} ${_fuji_stage_hash}")

set(_fuji_staged "")
if(EXISTS "${FUJI_GEN}/.source-info")
  file(READ "${FUJI_GEN}/.source-info" _fuji_staged)
  string(STRIP "${_fuji_staged}" _fuji_staged)
endif()

if(FUJI_RESTAGE OR NOT EXISTS "${FUJI_GEN}/c1p_card.h"
   OR NOT _fuji_staged STREQUAL _fuji_want)
  message(STATUS "Staging FujiNet protocol sources from ${FUJI_PROTO_DIR}")
  file(REMOVE_RECURSE "${FUJI_GEN}")
  file(MAKE_DIRECTORY "${FUJI_GEN}")

  foreach(_f IN LISTS FUJI_STAGE_FILES)
    if(NOT EXISTS "${FUJI_PROTO_DIR}/${_f}")
      file(REMOVE_RECURSE "${FUJI_GEN}")
      message(FATAL_ERROR
        "FujiNet protocol staging failed: ${FUJI_PROTO_DIR}/${_f} is missing "
        "(pin drift? see cmake/Dependencies.cmake).")
    endif()
    get_filename_component(_base "${_f}" NAME)
    file(COPY_FILE "${FUJI_PROTO_DIR}/${_f}" "${FUJI_GEN}/${_base}")
  endforeach()

  file(WRITE "${FUJI_GEN}/.source-info" "${_fuji_want}\n")
endif()

message(STATUS "FujiNet protocol sources staged from ${FUJI_PROTO_DIR}")
