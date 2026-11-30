# osi_session: the frontend contract (core/include/osisession.h), included
# from core/CMakeLists.txt once SDL3 is found.

set(OSI_SESSION_SOURCES
  src/session.c
  src/settings.c
  src/paths.c
  src/media.c
  src/roms.c
  src/zipread.c
  src/controls.c
  src/input.c
  src/fujinet_runtime.c
  src/audio_sdl.c
  src/bindings.c
  src/hid_keys.c
  src/gamepad_sdl.c
  src/help.c)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

# The Help, embedded: data/help/help.md as topics of styled spans
# (core/include/osihelp.h), which every frontend lays out with its own
# toolkit. help_data.h declares the table; the build generates it.
set(OSI_HELP_C "${CMAKE_BINARY_DIR}/generated/help_content.c")
add_custom_command(
  OUTPUT "${OSI_HELP_C}"
  COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_SOURCE_DIR}/tools/help/make-help.py"
          --src "${CMAKE_SOURCE_DIR}/data/help/help.md"
          --out-c "${OSI_HELP_C}"
  DEPENDS "${CMAKE_SOURCE_DIR}/tools/help/make-help.py"
          "${CMAKE_SOURCE_DIR}/data/help/help.md"
  COMMENT "Help"
  VERBATIM)

# the session's side of the debugger engine; the shim provides its own
if(OSI_DEBUGGER_SOURCES)
  list(APPEND OSI_SESSION_SOURCES src/debug.c)
endif()

add_library(osi_session STATIC ${OSI_SESSION_SOURCES} "${OSI_HELP_C}")
set_target_properties(osi_session PROPERTIES
  C_STANDARD 11
  POSITION_INDEPENDENT_CODE ON)
target_include_directories(osi_session PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(osi_session PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/debugger")
target_link_libraries(osi_session PUBLIC osi_core SDL3::SDL3)
# setenv()/getaddrinfo() under a strict -std=c11
target_compile_definitions(osi_session PRIVATE _GNU_SOURCE _DEFAULT_SOURCE)
set_property(SOURCE ${OSI_SESSION_SOURCES} APPEND PROPERTY COMPILE_OPTIONS
  "$<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra>"
  # paths are bounded by OSI_PATH_MAX and joined with snprintf on purpose;
  # GCC's truncation analysis flags every such join
  "$<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>")

# Where an uninstalled build and an installed copy find the FujiNet runtime
# (core/src/paths.c probes these after the executable's own directory).
target_compile_definitions(osi_session PRIVATE
  OSI_DEV_FUJINET_OUT="${CMAKE_SOURCE_DIR}/tools/fujinet/work/out"
  OSI_INSTALL_DATADIR="${CMAKE_INSTALL_FULL_DATADIR}/fujinet-go-osi"
  OSI_INSTALL_LIBDIR="${CMAKE_INSTALL_FULL_LIBDIR}/fujinet-go-osi")
if(WIN32)
  target_link_libraries(osi_session PUBLIC ws2_32)
else()
  target_link_libraries(osi_session PUBLIC ${CMAKE_DL_LIBS})
endif()
