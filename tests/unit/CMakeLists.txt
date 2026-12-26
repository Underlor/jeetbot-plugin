# Works two ways: included from the root project, or configured on its own
# (cmake -S tests/unit -B build-unit), which needs nothing but a C++17 compiler.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  cmake_minimum_required(VERSION 3.28...3.30)
  project(jbm_unit CXX)
  set(CMAKE_CXX_STANDARD 17)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  enable_testing()
  add_subdirectory(../../src/core core)
  add_subdirectory(../../src/link/core link-core)
endif()

add_executable(
  jbm_unit
  main.cpp
  smoke.cpp
  conflict.cpp
  gain_test.cpp
  link/backoff_test.cpp
  link/decide_test.cpp
  link/errors_test.cpp
  link/json_test.cpp
  link/load_test.cpp
  link/oauth_test.cpp
  link/pcm_test.cpp
  link/ring_test.cpp
  link/send_flag_test.cpp
  link/sio_test.cpp
  link/source_pick_test.cpp
  link/store_model_test.cpp
  link/view_test.cpp
  listen_test.cpp
  routing_test.cpp
  selftest_test.cpp
  settings_test.cpp
  state_test.cpp
  # the account's rules: in link/net, but they need neither libcurl nor libobs
  ../../src/link/net/oauth.cpp
)
target_include_directories(jbm_unit PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../deps)
find_package(Threads REQUIRED)
target_link_libraries(jbm_unit PRIVATE jbm_core jbl_core Threads::Threads)
# view_test.cpp reads the locale files of the «JeetBot» module
target_compile_definitions(jbm_unit PRIVATE JB_REPO_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../..")
# MSVC prints a std::string_view only with the whole <ostream>, which doctest otherwise leaves out
target_compile_definitions(jbm_unit PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS)
add_test(NAME jbm_unit COMMAND jbm_unit)
