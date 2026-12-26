#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "link/core/errors.hpp"
#include "link/core/pcm.hpp"
#include "link/core/ring.hpp"
#include "link/core/send_flag.hpp"
#include "link/core/sio.hpp"
#include "link/net/ws_client.hpp"

namespace jbl {

// What happened on the socket, for the owner.
struct LinkEvent {
	enum class Kind {
		Connecting,    // a new attempt begins
		ConnectFailed, // open, retry_ms, text
		Connected,     // the server answered and the socket is open
		SignedIn,      // channel_id, text (the channel's name), latest_version
		Listening,     // the server takes the audio from now on
		Refused,       // error
		Lost,          // an open connection is over: retry_ms, text (why)
		Partial,       // text: words recognised so far
		Segment,       // text: a finished phrase
	};

	explicit LinkEvent(Kind k) : kind(k) {}

	Kind kind;
	WsClient::Open open = WsClient::Open::Ok;
	ServerError error = ServerError::Unknown;
	std::string text;
	std::string latest_version;
	int64_t channel_id = 0;
	int64_t retry_ms = 0;
};

// What the socket asks of its owner. Every call comes on the network thread.
struct LinkOwner {
	std::function<std::string()> url; // "wss://host", asked before each connection
	// The access token to sign in with; "" when there is none yet. `refused`: the server did not take the last one,
	// so it has to be refreshed first.
	std::function<std::string(bool refused)> token;
	std::function<void(const LinkEvent &)> event;
};

struct LinkSetup {
	std::string run_id; // a UUID, new for every OBS process
	std::string entry;  // "obs-link/<version>"
	uint32_t mix_rate;  // of the samples in the ring
};

// The network thread: Engine.IO and Socket.IO on the /obs-microphone namespace. It signs in, asks for recognition and
// sends what comes through the ring in 100 ms messages, reconnecting by itself; while there is no connection it keeps
// the last five seconds. It runs from construction to stop().
class SioClient {
public:
	SioClient(LinkSetup setup, SpscRing &ring, const SendFlag &flag, LinkOwner owner);
	~SioClient();
	SioClient(const SioClient &) = delete;
	SioClient &operator=(const SioClient &) = delete;

	// Asks the thread to end: it says goodbye if it was listening. Returns at once.
	void request_stop();
	// request_stop() and wait for the thread, which takes less than two seconds whatever the network does. Not from a
	// call of LinkOwner: those run on that thread.
	void stop();
	// Whether the thread has run to its end, so that stop() returns at once. Any thread.
	bool done() const { return done_.load(); }
	// The loudest sample of the messages sent since the last call, 0 to 1: what leaves the computer. Any thread.
	float take_peak() { return peak_.exchange(0.0f); }

private:
	// How a connection ended: the wait before the next one, or none while the server's answer stands.
	struct End {
		int64_t retry_ms = 0;
		bool halt = false;
		std::string why;
	};
	enum class Waiting { Nothing, Open, Connect, Authenticate, Start };

	void run();
	bool connect();
	void converse();
	void step();
	void send_audio();
	void flush();
	void read();
	void check_deadlines();
	void goodbye();
	void pause(int64_t ms);
	void intake();

	void handle(const Packet &packet);
	void handle_ack(const Packet &packet);
	void handle_event(const Packet &packet);
	void sign_in();
	void start_recognition();
	void refused(ServerError error);
	void lose(std::string why);
	int64_t next_retry();
	int64_t ask(Waiting what, const char *name, const std::string &payload);

	LinkSetup setup_;
	SpscRing &ring_;
	const SendFlag &flag_;
	LinkOwner owner_;
	std::atomic<bool> stop_{false};
	std::atomic<bool> done_{false};
	std::atomic<float> peak_{0.0f};

	// everything below belongs to the network thread
	WsClient ws_;
	SioCodec codec_{"/obs-microphone"};
	Resampler resampler_;
	GapFiller gap_;
	std::vector<int16_t> samples_;    // resampled, not yet a whole message
	std::deque<std::string> backlog_; // messages of 100 ms to send, the oldest first
	std::minstd_rand random_{std::random_device{}()};

	std::optional<End> end_;
	Waiting waiting_ = Waiting::Nothing;
	int64_t waiting_since_ms_ = 0;
	int64_t ack_id_ = 0;
	int64_t silence_limit_ms_ = 0; // the server says nothing for this long: the connection is dead
	int64_t heard_ms_ = 0;         // the last message of the server
	int64_t moved_ms_ = 0;         // the last time sending made progress, or had nothing to do
	int64_t next_audio_ms_ = 0;
	int64_t listening_since_ms_ = 0;
	bool listening_ = false;
	bool token_refused_ = false;
	bool token_awaited_ = false; // there was none at the last sign-in
	int failures_ = 0;

	std::thread thread_; // last: it uses everything above
};

} // namespace jbl
