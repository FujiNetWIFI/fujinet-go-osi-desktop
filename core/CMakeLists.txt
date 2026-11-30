# osi_core: the toolkit-agnostic, SDL-free Ohio Scientific Challenger 1P core.
#
#   osi/               the emulator: m6502 and dasm6502 (the NMOS 6502, bus
#                      cycle by bus cycle, and its disassembler), machine (the
#                      Model 600's memory map, keyboard matrix, $D800, BREAK,
#                      the 630's registers), video (the raster and the 630's
#                      colour), sound (the 8-bit DAC and the 630's tone), acia
#                      (the cassette's 6850), fujinet_card (the FujiNet card's
#                      glue) and boiplink (its TCP link to FujiNet), and the
#                      paced host thread. The ROMs are generated into the
#                      build tree from tools/roms (osi_roms.c).
#
#   osi/fuji-generated/ the card firmware's OWN sources -- c1p_card.c and
#                      c1p_disk.c (the card and the 610's floppy), fujibus.c,
#                      fuji_iolink.c and fuji_tcache.c (the wire codec, the
#                      link, the track cache) -- staged by
#                      cmake/StageFujiProto.cmake. Compiling these rather than
#                      reimplementing them is what makes the emulated card and
#                      the real one identical by construction.
#
#   debugger/          the debugger engine (core/include/osidebug.h).
#
# Nothing here links SDL. The session layer (SDL3 audio + gamepad) is a
# separate target so that stays true; no_sdl_link guards it.

set(FUJI_GEN "${CMAKE_SOURCE_DIR}/core/osi/fuji-generated")

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

if(NOT EXISTS "${FUJI_GEN}/c1p_card.h")
  message(FATAL_ERROR
    "Staged FujiNet sources are missing. cmake/StageFujiProto.cmake should "
    "have produced them; re-run with -DFUJI_RESTAGE=ON.")
endif()

set(OSI_FUJI_SOURCES
  ${FUJI_GEN}/c1p_card.c
  ${FUJI_GEN}/c1p_disk.c
  ${FUJI_GEN}/fujibus.c
  ${FUJI_GEN}/fuji_iolink.c
  ${FUJI_GEN}/fuji_tcache.c)

# The ROMs, checked by CRC and compiled in (COMPLIANCE.md).
set(OSI_ROMS_C "${CMAKE_CURRENT_BINARY_DIR}/osi_roms.c")
file(GLOB OSI_ROM_INPUTS CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tools/roms/*.u*"
     "${CMAKE_SOURCE_DIR}/tools/roms/*.rom")
add_custom_command(
  OUTPUT "${OSI_ROMS_C}"
  COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_SOURCE_DIR}/tools/roms/embed-roms.py"
          "${OSI_ROMS_C}" "${CMAKE_SOURCE_DIR}/tools/roms"
  DEPENDS "${CMAKE_SOURCE_DIR}/tools/roms/embed-roms.py" ${OSI_ROM_INPUTS}
  COMMENT "Embedding the Challenger 1P ROMs"
  VERBATIM)

set(OSI_EMU_SOURCES
  osi/m6502.c
  osi/dasm6502.c
  osi/machine.c
  osi/video.c
  osi/sound.c
  osi/acia.c
  osi/fujinet_card.c
  osi/boiplink.c
  osi/host.c)

option(OSI_CORE_ONLY "Build only the emulator and its machine-level tests (no debugger, no session)" OFF)
set(OSI_DEBUGGER_SOURCES)
if(NOT OSI_CORE_ONLY AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/debugger/debugger.c")
  foreach(_f debugger.c expr.c fujitrace.c prompt.c symbols.c symbols_builtin.c vidview.c
             memtools.c vidtab.c)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/debugger/${_f}")
      list(APPEND OSI_DEBUGGER_SOURCES debugger/${_f})
    endif()
  endforeach()
endif()

set(OSI_PAD_ASSIGN_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/pad_assign.c")

add_library(osi_core STATIC
  ${OSI_EMU_SOURCES} ${OSI_FUJI_SOURCES} ${OSI_DEBUGGER_SOURCES}
  ${OSI_PAD_ASSIGN_SOURCE} "${OSI_ROMS_C}")
set(OSI_DEBUG_SHIM "" CACHE FILEPATH "A debugger stand-in source (development only)")
if(OSI_DEBUG_SHIM AND NOT OSI_DEBUGGER_SOURCES)
  target_sources(osi_core PRIVATE "${OSI_DEBUG_SHIM}")
  target_include_directories(osi_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/debugger")
endif()
set_target_properties(osi_core PROPERTIES
  C_STANDARD 11
  POSITION_INDEPENDENT_CODE ON)

target_include_directories(osi_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/osi"
  # public: the debugger and the tests read the card through c1p_card.h
  "${FUJI_GEN}")
target_include_directories(osi_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/debugger")

target_compile_definitions(osi_core PRIVATE _GNU_SOURCE _DEFAULT_SOURCE)

target_link_libraries(osi_core PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(osi_core PUBLIC ws2_32)
else()
  target_link_libraries(osi_core PUBLIC m)
endif()

set(OSI_WARN_SOURCES ${OSI_EMU_SOURCES} ${OSI_DEBUGGER_SOURCES} ${OSI_PAD_ASSIGN_SOURCE})
list(REMOVE_ITEM OSI_WARN_SOURCES debugger/symbols_builtin.c)
set_property(SOURCE ${OSI_WARN_SOURCES} APPEND PROPERTY COMPILE_OPTIONS
  "$<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra>")

# ---- osi_session: the frontend contract ----------------------------------
if(NOT OSI_CORE_ONLY AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/session.c"
   AND (OSI_DEBUGGER_SOURCES OR OSI_DEBUG_SHIM))
  find_package(SDL3 CONFIG QUIET)
  if(NOT SDL3_FOUND)
    message(STATUS "osi_session: SDL3 not found -- building the core and its "
                   "tests only (no audio, no gamepads, no frontends)")
  else()
    include(session.cmake)
  endif()
endif()

add_subdirectory(tests)
