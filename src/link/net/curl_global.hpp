#pragma once

#include <string>

namespace jbl {

// Initialises libcurl for this module, once. It is never cleaned up: on Windows the library is the one OBS itself uses.
void curl_global_once();

// The library this module talks to, for the log: "libcurl/8.12.1 OpenSSL/3.0.13, wss". Without "wss" the library cannot
// open a secure WebSocket.
std::string curl_library();

} // namespace jbl
