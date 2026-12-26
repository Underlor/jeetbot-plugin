#pragma once

#include <curl/curl.h>

#include <functional>

#include "link/net/ws_client.hpp"

// What the socket and the HTTP calls set up and read in the same way. For the .cpp files of link/net only.

namespace jbl {

inline int curl_progress(void *abort, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	return (*static_cast<const std::function<bool()> *>(abort))() ? 1 : 0;
}

// The settings every handle of the module has. `abort` is asked at least once a second while the call runs, and has to
// outlive it.
inline void curl_prepare(CURL *easy, const std::function<bool()> &abort)
{
	curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
	// Without it curl_easy_cleanup waits for a name look-up that hangs, and OBS with it.
	curl_easy_setopt(easy, CURLOPT_QUICK_EXIT, 1L);
#ifdef _WIN32
	// Schannel refuses the connection when the revocation list cannot be reached (a proxy, an antivirus). A certificate
	// that is known to be revoked is still refused.
	curl_easy_setopt(easy, CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_REVOKE_BEST_EFFORT));
#endif
	curl_easy_setopt(easy, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(easy, CURLOPT_XFERINFOFUNCTION, curl_progress);
	curl_easy_setopt(easy, CURLOPT_XFERINFODATA, const_cast<std::function<bool()> *>(&abort));
}

// What a call that did not return CURLE_OK means.
inline WsClient::Open curl_failure(CURLcode code, CURL *easy)
{
	long status = 0;
	curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status);
	if (status != 0)
		return WsClient::Open::Http;
	if (code == CURLE_PEER_FAILED_VERIFICATION || code == CURLE_SSL_CACERT_BADFILE ||
	    code == CURLE_SSL_ISSUER_ERROR)
		return WsClient::Open::Tls;
	return WsClient::Open::Transport;
}

} // namespace jbl
