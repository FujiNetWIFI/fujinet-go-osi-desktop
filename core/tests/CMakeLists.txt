# core tests (see each file's header). Network and ROM-dependent tests exit
# 77, which ctest reports as skipped.

function(osi_test name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE osi_core)
  target_include_directories(${name} PRIVATE "${CMAKE_SOURCE_DIR}/core/debugger")
  target_compile_definitions(${name} PRIVATE _GNU_SOURCE _DEFAULT_SOURCE
    OSI_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  set_target_properties(${name} PROPERTIES C_STANDARD 11)
  if(WIN32)
    target_link_options(${name} PRIVATE -static)
  endif()
endfunction()

# The core links and runs alone: no SDL, no session (a session symbol would
# fail the link).
osi_test(no_sdl_link_test no_sdl_link_test.c)
add_test(NAME no_sdl_link COMMAND no_sdl_link_test)

# The remembered pad -> port table (the "pad_assign" setting's text form):
# encode, decode, lookup by GUID then name, the cap, malformed input. Pure.
osi_test(pad_assign_test pad_assign_test.c)
target_include_directories(pad_assign_test PRIVATE "${CMAKE_SOURCE_DIR}/core/src")
add_test(NAME pad_assign COMMAND pad_assign_test)

# Module tests live in <name>.test.cmake fragments beside their sources, each
# registering its own tests with osi_test() / add_test(); they are picked up
# here so a module can land with its tests without touching this file.
file(GLOB _osi_test_fragments "${CMAKE_CURRENT_SOURCE_DIR}/*.test.cmake")
list(SORT _osi_test_fragments)
if(OSI_CORE_ONLY OR NOT OSI_DEBUGGER_SOURCES)
  # the debugger's tests need the debugger, which this build leaves out
  list(FILTER _osi_test_fragments EXCLUDE REGEX "(debugger|vidtab)\\.test\\.cmake$")
endif()
foreach(_frag IN LISTS _osi_test_fragments)
  include("${_frag}")
endforeach()

# These need the session layer, which needs SDL3.
if(TARGET osi_session AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/session.test.cmake")
  include("${CMAKE_CURRENT_SOURCE_DIR}/session.test.cmake")
endif()
