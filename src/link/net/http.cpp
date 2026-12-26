#include "link/net/http.hpp"

#include "link/net/curl_call.hpp"
#include "link/net/curl_global.hpp"

#include <curl/curl.h>

#include <string>

namespace jbl {

namespace {

constexpr long CONNECT_TIMEOUT_MS = 10000;
constexpr long CALL_TIMEOUT_MS = 15000;
// The answers are a few hundred bytes; this only bounds what a broken server could make us collect.
constexpr size_t BODY_MAX_BYTES = 1024 * 1024;

size_t collect(char *data, size_t size, size_t count, void *body)
{
	std::string &out = *static_cast<std::string *>(body);
	if (out.size() + size * count > BODY_MAX_BYTES)
		return 0; // fails the call
	out.append(data, size * count);
	return size * count;
}

} // namespace

HttpReply http_call(const HttpRequest &request, const std::function<bool()> &abort)
{
	curl_global_once();
	HttpReply reply;
	CURL *easy = curl_easy_init();
	if (!easy)
		return reply;
	const std::string authorization = "Authorization: Bearer " + request.bearer;
	curl_slist *headers = request.bearer.empty() ? nullptr : curl_slist_append(nullptr, authorization.c_str());
	curl_prepare(easy, abort);
	curl_easy_setopt(easy, CURLOPT_URL, request.url.c_str());
	curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, CONNECT_TIMEOUT_MS);
	curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, CALL_TIMEOUT_MS);
	curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers);
	if (!request.form.empty())
		curl_easy_setopt(easy, CURLOPT_POSTFIELDS, request.form.c_str());
	curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, collect);
	curl_easy_setopt(easy, CURLOPT_WRITEDATA, &reply.body);

	const CURLcode code = curl_easy_perform(easy);
	if (code == CURLE_OK) {
		reply.outcome = WsClient::Open::Ok;
		curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &reply.status);
	} else {
		reply.outcome = curl_failure(code, easy);
		reply.aborted = code == CURLE_ABORTED_BY_CALLBACK;
		reply.body.clear(); // half an answer is none
	}
	curl_easy_cleanup(easy);
	curl_slist_free_all(headers);
	return reply;
}

} // namespace jbl
