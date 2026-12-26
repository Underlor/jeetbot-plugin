#pragma once

#include <optional>
#include <string>

#include "link/net/oauth.hpp"

namespace jbl {

// The sign-in in link.json: {"v":1,"refresh":base64(sealed),"channel":{"id","name"}}. `path` is the whole path of the
// file; its folder is created when it is first written. A file whose content cannot be read is renamed to .bad; one that
// cannot be opened just now is left as it is (R115).
TokenStore token_store(std::string path);

// The platform's part. Nothing: it could not be done.
// Windows: DPAPI for the current user (dpapi_win.cpp). Elsewhere, where the module is built and tested but not released:
// the text as it is, in a file only its owner can read.
std::optional<std::string> seal(const std::string &secret);
std::optional<std::string> unseal(const std::string &sealed);

} // namespace jbl
