add_library(
  jbm_core
  STATIC
  version.cpp
  conflict.cpp
  correlate.cpp
  gain.cpp
  listen.cpp
  marker.cpp
  routing.cpp
  settings.cpp
  state.cpp
)
target_include_directories(jbm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(jbm_core PUBLIC cxx_std_17)
set_target_properties(jbm_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(JBM_SANITIZE)
  target_compile_options(jbm_core PUBLIC -fsanitize=address)
  target_link_options(jbm_core PUBLIC -fsanitize=address)
endif()
