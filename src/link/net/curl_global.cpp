#include "link/net/curl_global.hpp"

#include <curl/curl.h>

#include <cstring>
#include <mutex>

namespace jbl {

void curl_global_once()
{
	static std::once_flag once;
	std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

std::string curl_library()
{
	std::string out = curl_version();
	out = out.substr(0, out.find(' ', out.find(' ') + 1)); // "libcurl/x TLS/y", without the rest of the features
	for (const char *const *p = curl_version_info(CURLVERSION_NOW)->protocols; *p; ++p) {
		if (std::strcmp(*p, "wss") == 0)
			out += ", wss";
	}
	return out;
}

} // namespace jbl
