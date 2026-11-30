# The Video tab's controller (core/debugger/vidtab.c, osividtab.h) and the
# engine's video views under it: a stopped machine with a screen written
# through the engine's own spaces, with and without a 630. They need the
# debugger, which a OSI_CORE_ONLY build leaves out.
if(NOT OSI_CORE_ONLY)
  osi_test(vidtab_test vidtab_test.c)
  add_test(NAME vidtab COMMAND vidtab_test)
  set_tests_properties(vidtab PROPERTIES TIMEOUT 120)
endif()
