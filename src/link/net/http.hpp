#pragma once

#include <functional>

#include "link/net/oauth.hpp"

namespace jbl {

// One request over libcurl, with the certificate checked and no redirect followed. Blocks; calls `abort` at least once a
// second meanwhile and gives up as soon as it says true.
HttpReply http_call(const HttpRequest &request, const std::function<bool()> &abort);

} // namespace jbl
