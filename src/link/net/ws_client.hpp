#pragma once

#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>
#include <string>

namespace jbl {

// One WebSocket over libcurl, which does not block once it is open. Used by one thread; wake() by any.
//
// A message may leave in pieces: flush() then returns Again, and until it returns Ok nothing is read, because libcurl
// answers a WebSocket ping by itself from inside the read, and that answer would land inside the unfinished frame.
class WsClient {
public:
	enum class Open {
		Ok,
		Transport, // DNS, TCP, a time-out: no answer
		Tls,       // the server's certificate did not pass the check
		Http,      // the server answered and refused the upgrade
	};
	enum class Status { Ok, Again, Lost };

	WsClient();
	~WsClient();
	WsClient(const WsClient &) = delete;
	WsClient &operator=(const WsClient &) = delete;

	// Name look-up, TCP, TLS and the upgrade. Calls `abort` at least once a second meanwhile and gives up as soon as it
	// says true.
	Open open(const std::string &url, const std::function<bool()> &abort);
	void close(); // drops the connection together with whatever was queued
	bool is_open() const { return easy_ != nullptr; }
	const std::string &error() const { return error_; } // what failed last, for the log

	void queue(std::string data, bool binary);
	Status flush(); // sends what is queued; Again: not all of it has left yet
	bool queue_empty() const { return out_.empty(); }
	std::size_t sent_bytes() const { return sent_bytes_; } // payload bytes that left, ever: a sign of progress
	// The next complete message. Again: nothing more for now.
	Status receive(std::string &message, bool &binary);

	// Returns when the socket has something to do, on wake() or after the timeout.
	void wait(std::chrono::milliseconds timeout);
	void wake();

private:
	bool writable();
	void limit_send();

	struct Out {
		std::string data;
		bool binary;
	};

	void *easy_ = nullptr;                           // CURL *
	void *poll_ = nullptr;                           // CURLM *, used only to wait on the socket and to be woken
	std::chrono::steady_clock::time_point opened_{}; // when open() began
	std::deque<Out> out_;
	std::size_t offset_ = 0; // bytes of out_.front() that have left
	std::size_t sent_bytes_ = 0;
	bool mid_frame_ = false; // a frame is open: nothing else may be sent or read
	bool blocked_ = false;   // the socket takes nothing: wait for that, not for input
	std::string in_;         // the message being received
	std::string error_;
};

} // namespace jbl
