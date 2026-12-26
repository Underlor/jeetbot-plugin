# The pure parts of the «JeetBot» module: standard library only.
add_library(
  jbl_core
  STATIC
  backoff.cpp
  decide.cpp
  errors.cpp
  json.cpp
  pcm.cpp
  ring.cpp
  sio.cpp
  source_pick.cpp
  store_model.cpp
  view.cpp
)
target_include_directories(jbl_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_compile_features(jbl_core PUBLIC cxx_std_17)
set_target_properties(jbl_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(JBM_SANITIZE)
  target_compile_options(jbl_core PUBLIC -fsanitize=address)
  target_link_options(jbl_core PUBLIC -fsanitize=address)
endif()
