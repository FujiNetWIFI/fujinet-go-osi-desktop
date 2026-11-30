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
