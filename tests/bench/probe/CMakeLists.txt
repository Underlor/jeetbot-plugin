# The socket code of the «JeetBot» module as a program of its own, and a library that plays two bad networks. Both are
# for tests/bench/test_link_socket.py; neither is part of a release.
find_package(Threads REQUIRED)
add_executable(link_probe link_probe.cpp)
target_link_libraries(link_probe PRIVATE jbl_net Threads::Threads)
add_library(bad_net MODULE bad_net.c)
# its functions have to be seen: they stand in front of those of libc
set_target_properties(bad_net PROPERTIES PREFIX "" C_VISIBILITY_PRESET default)
target_link_libraries(bad_net PRIVATE ${CMAKE_DL_LIBS})
