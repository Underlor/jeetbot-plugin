#include "link/net/ws_client.hpp"

#include "link/net/curl_global.hpp"

#include <curl/curl.h>

#include <utility>

namespace jbl {

namespace {

constexpr long CONNECT_TIMEOUT_MS = 10000; // name look-up, TCP and TLS
constexpr long UPGRADE_TIMEOUT_MS = 15000; // the whole of open()
// The server's messages are a few hundred bytes; this only bounds what a broken one could make us collect.
constexpr std::size_t MESSAGE_MAX_BYTES = 2 * 1024 * 1024;

int progress(void *abort, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	return (*static_cast<const std::function<bool()> *>(abort))() ? 1 : 0;
}

WsClient::Open classify(CURLcode code, CURL *easy)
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

} // namespace

WsClient::WsClient()
{
	curl_global_once();
	poll_ = curl_multi_init();
}

WsClient::~WsClient()
{
	close();
	curl_multi_cleanup(static_cast<CURLM *>(poll_));
}

WsClient::Open WsClient::open(const std::string &url, const std::function<bool()> &abort)
{
	close();
	CURL *easy = curl_easy_init();
	if (!easy) {
		error_ = "curl_easy_init failed";
		return Open::Transport;
	}
	char detail[CURL_ERROR_SIZE] = "";
	curl_easy_setopt(easy, CURLOPT_URL, url.c_str());
	curl_easy_setopt(easy, CURLOPT_CONNECT_ONLY, 2L); // stop after the WebSocket upgrade
	curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
	// Without it curl_easy_cleanup waits for a name look-up that hangs, and OBS with it.
	curl_easy_setopt(easy, CURLOPT_QUICK_EXIT, 1L);
	curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, CONNECT_TIMEOUT_MS);
	curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, UPGRADE_TIMEOUT_MS);
	// libcurl calls this at least once a second while it connects.
	curl_easy_setopt(easy, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(easy, CURLOPT_XFERINFOFUNCTION, progress);
	curl_easy_setopt(easy, CURLOPT_XFERINFODATA, const_cast<std::function<bool()> *>(&abort));
	curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, detail);
	const CURLcode code = curl_easy_perform(easy);
	curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, nullptr);
	if (code != CURLE_OK) {
		error_ = detail[0] ? detail : curl_easy_strerror(code);
		const Open result = classify(code, easy);
		curl_easy_cleanup(easy);
		return result;
	}
	easy_ = easy;
	return Open::Ok;
}

void WsClient::close()
{
	if (easy_)
		curl_easy_cleanup(static_cast<CURL *>(easy_));
	easy_ = nullptr;
	out_.clear();
	offset_ = 0;
	mid_frame_ = false;
	blocked_ = false;
	in_.clear();
}

void WsClient::queue(std::string data, bool binary)
{
	if (easy_)
		out_.push_back({std::move(data), binary});
}

// The send contract of libcurl 8.12.1: CURLE_OK may mean that only a part left, and after that or after CURLE_AGAIN the
// next call must carry the rest of the same message.
WsClient::Status WsClient::flush()
{
	while (!out_.empty()) {
		const Out &front = out_.front();
		std::size_t sent = 0;
		const CURLcode code = curl_ws_send(static_cast<CURL *>(easy_), front.data.data() + offset_,
						   front.data.size() - offset_, &sent, 0,
						   front.binary ? CURLWS_BINARY : CURLWS_TEXT);
		offset_ += sent;
		sent_bytes_ += sent;
		if (code == CURLE_OK && offset_ == front.data.size()) {
			out_.pop_front();
			offset_ = 0;
			mid_frame_ = false;
			continue;
		}
		if (code == CURLE_OK || code == CURLE_AGAIN) {
			mid_frame_ = true;
			return Status::Again;
		}
		error_ = curl_easy_strerror(code);
		return Status::Lost;
	}
	return Status::Ok;
}

bool WsClient::writable()
{
	curl_waitfd fd{};
	curl_easy_getinfo(static_cast<CURL *>(easy_), CURLINFO_ACTIVESOCKET, &fd.fd);
	fd.events = CURL_WAIT_POLLOUT;
	curl_multi_poll(static_cast<CURLM *>(poll_), &fd, 1, 0, nullptr);
	return (fd.revents & CURL_WAIT_POLLOUT) != 0;
}

WsClient::Status WsClient::receive(std::string &message, bool &binary)
{
	if (mid_frame_)
		return Status::Again;
	// A ping is answered from inside curl_ws_recv. If the socket cannot take that answer, libcurl 8.12.1 retries it in
	// a loop it never leaves on a dead network, so read only while there is room.
	blocked_ = !writable();
	if (blocked_)
		return Status::Again;
	char buffer[4096];
	for (;;) {
		std::size_t n = 0;
		const curl_ws_frame *frame = nullptr;
		const CURLcode code = curl_ws_recv(static_cast<CURL *>(easy_), buffer, sizeof(buffer), &n, &frame);
		if (code == CURLE_AGAIN)
			return Status::Again;
		if (code != CURLE_OK) {
			error_ = curl_easy_strerror(code);
			return Status::Lost;
		}
		if (frame->flags & CURLWS_CLOSE) {
			error_ = "closed by the server";
			return Status::Lost;
		}
		if (!(frame->flags & (CURLWS_TEXT | CURLWS_BINARY | CURLWS_CONT)))
			continue; // ping and pong
		// This libcurl does not tell where a fragmented message ends; our server sends every message in one frame.
		if (frame->flags & CURLWS_CONT) {
			error_ = "fragmented message";
			return Status::Lost;
		}
		in_.append(buffer, n);
		if (in_.size() > MESSAGE_MAX_BYTES) {
			error_ = "message too long";
			return Status::Lost;
		}
		if (frame->bytesleft == 0) {
			binary = (frame->flags & CURLWS_BINARY) != 0;
			message.swap(in_);
			in_.clear();
			return Status::Ok;
		}
	}
}

void WsClient::wait(std::chrono::milliseconds timeout)
{
	curl_waitfd fd{};
	unsigned int count = 0;
	if (easy_) {
		curl_easy_getinfo(static_cast<CURL *>(easy_), CURLINFO_ACTIVESOCKET, &fd.fd);
		fd.events = static_cast<short>(mid_frame_ || blocked_ ? CURL_WAIT_POLLOUT : CURL_WAIT_POLLIN);
		count = 1;
	}
	curl_multi_poll(static_cast<CURLM *>(poll_), count ? &fd : nullptr, count, static_cast<int>(timeout.count()),
			nullptr);
}

void WsClient::wake()
{
	curl_multi_wakeup(static_cast<CURLM *>(poll_));
}

} // namespace jbl
