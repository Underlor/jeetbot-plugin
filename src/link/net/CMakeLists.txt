# The network side of the «JeetBot» module: the only code that includes curl/, and only that module links libcurl (R119).
# On Windows it is the libcurl OBS ships. On Linux, which is built and tested but not released, it has to be a static
# one with WebSocket (the one of tests/bench/Dockerfile.build, found through CMAKE_PREFIX_PATH).
find_package(CURL 8.12.1 REQUIRED)

add_library(
  jbl_net
  OBJECT
  account_thread.cpp
  curl_global.cpp
  http.cpp
  oauth.cpp
  sio_client.cpp
  token_store.cpp
  ws_client.cpp
)
target_include_directories(jbl_net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_compile_features(jbl_net PUBLIC cxx_std_17)
target_link_libraries(jbl_net PUBLIC jbl_core OBS::libobs CURL::libcurl)
set_target_properties(jbl_net PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(WIN32)
  target_sources(jbl_net PRIVATE dpapi_win.cpp)
  target_link_libraries(jbl_net PUBLIC Crypt32)
endif()
if(UNIX AND NOT APPLE)
  # OBS has the system's libcurl loaded. With the static one's symbols hidden, the module's calls are bound to its own
  # copy when it is linked, and no other code can see it.
  target_link_options(jbl_net INTERFACE "LINKER:--exclude-libs,libcurl.a")
endif()
if(JBM_SANITIZE)
  target_compile_options(jbl_net PUBLIC -fsanitize=address)
  target_link_options(jbl_net PUBLIC -fsanitize=address)
endif()
