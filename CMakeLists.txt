cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)
option(JBM_BUILD_TESTS "Build the unit tests" ON)
option(JBM_SANITIZE "Build with AddressSanitizer" OFF)
option(JBM_BENCH_HOOKS "Build the test interface used by the bench" OFF)

include(compilerconfig)
include(defaults)
include(helpers)

add_subdirectory(src/core)
add_subdirectory(src/link/core)

add_library(${CMAKE_PROJECT_NAME} MODULE)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE jbm_core)

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

if(ENABLE_FRONTEND_API)
  find_package(obs-frontend-api REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
endif()

if(ENABLE_QT)
  find_package(Qt6 COMPONENTS Widgets Core)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Widgets)
  target_compile_options(
    ${CMAKE_PROJECT_NAME}
    PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
  )
  set_target_properties(
    ${CMAKE_PROJECT_NAME}
    PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON
  )
endif()

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    src/plugin-main.cpp
    src/obs/settings_io.cpp
    src/obs/twin.cpp
    src/obs/tap_cb.cpp
    src/obs/listen_cb.cpp
    src/obs/selftest.cpp
    src/obs/outputs.cpp
    src/obs/router.cpp
    src/obs/conflict_watch.cpp
    src/obs/default_device.cpp
    src/obs/controller.cpp
    src/obs/config.cpp
    src/obs/events.cpp
    src/ui/band.cpp
    src/ui/dock.cpp
    src/ui/reconcile_dispatcher_qt.cpp
    src/ui/source_row.cpp
)

add_subdirectory(src/shared)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE jb_shared)

# The second module. It uses the volume module's version rule, nothing else of it.
add_library(jeetbot-link MODULE)
target_sources(
  jeetbot-link
  PRIVATE
    src/link/plugin-main.cpp
    src/link/session.cpp
    src/link/obs/events.cpp
    src/link/obs/live_gate.cpp
    src/link/obs/mic_tap.cpp
    src/link/obs/sources.cpp
    src/link/obs/tap_cb.cpp
    src/link/ui/dock.cpp
    src/link/ui/link_view.cpp
    src/link/ui/mic_view.cpp
    src/link/ui/parts.cpp
)
target_link_libraries(
  jeetbot-link
  PRIVATE jbl_core jbm_core jb_shared OBS::libobs OBS::obs-frontend-api Qt6::Core Qt6::Widgets
)

if(WIN32)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Ole32)
endif()

if(JBM_SANITIZE)
  target_compile_options(${CMAKE_PROJECT_NAME} PRIVATE -fsanitize=address)
  target_link_options(${CMAKE_PROJECT_NAME} PRIVATE -fsanitize=address)
  target_compile_options(jeetbot-link PRIVATE -fsanitize=address)
  target_link_options(jeetbot-link PRIVATE -fsanitize=address)
endif()

# The network side of «JeetBot»; that module alone links libcurl.
add_subdirectory(src/link/net)
target_link_libraries(jeetbot-link PRIVATE jbl_net)

if(JBM_BENCH_HOOKS)
  target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE JBM_BENCH_HOOKS=1)
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE src/obs/bench_api.cpp src/obs/bench_hooks.cpp)
  target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE deps)
  if(UNIX AND NOT APPLE)
    add_subdirectory(tests/bench/probe)
  endif()
  target_compile_definitions(jeetbot-link PRIVATE JBM_BENCH_HOOKS=1)
  target_sources(jeetbot-link PRIVATE src/link/bench_api.cpp)
  target_include_directories(jeetbot-link PRIVATE deps)
endif()

if(JBM_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests/unit)
endif()

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name} PLUGIN_DATA_DIR data)
set_target_properties_plugin(
  jeetbot-link
  PROPERTIES OUTPUT_NAME jeetbot-link PLUGIN_SHOWN_NAME JeetBot PLUGIN_DATA_DIR data-link
)
