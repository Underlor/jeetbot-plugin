#include "link/net/sio_client.hpp"

#include <obs-data.h>

#include <algorithm>
#include <chrono>
#include <utility>

#include "link/core/backoff.hpp"
#include "link/core/decide.hpp"

namespace jbl {

namespace {

constexpr int64_t kProtocol = 1;
constexpr const char *kPath = "/socket.io/?EIO=4&transport=websocket";
constexpr int64_t kSendBlockedMs = 10000;
constexpr int64_t kTickMs = 20;
// The server drops, without a word, what goes over 15 messages in a window of one second: 12 a second at most, which is
// 1.2 times real time.
constexpr int64_t kAudioGapMs = 84;
constexpr size_t kBacklogMessages = 50; // five seconds
constexpr int64_t kGoodbyeMs = 1000;    // waiting for the answer to asr_stop
constexpr int64_t kTokenWaitMs = 1000;

int64_t now_ms()
{
	using namespace std::chrono;
	return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// The fields of one JSON object the server sent; empty, zero or false when absent.
class Object {
public:
	explicit Object(const std::string &json) : data_(obs_data_create_from_json(json.c_str())) {}
	~Object() { obs_data_release(data_); }
	Object(const Object &) = delete;
	Object &operator=(const Object &) = delete;

	std::string text(const char *key) const { return data_ ? obs_data_get_string(data_, key) : ""; }
	int64_t number(const char *key) const { return data_ ? obs_data_get_int(data_, key) : 0; }
	bool flag(const char *key) const { return data_ && obs_data_get_bool(data_, key); }
	// the fields of the object under `key`
	std::string object(const char *key) const
	{
		obs_data_t *inner = data_ ? obs_data_get_obj(data_, key) : nullptr;
		std::string json = inner ? obs_data_get_json(inner) : "{}";
		obs_data_release(inner);
		return json;
	}

private:
	obs_data_t *data_;
};

std::string authentication(const std::string &token, const LinkSetup &setup)
{
	obs_data_t *client = obs_data_create();
	obs_data_set_int(client, "protocol", kProtocol);
	obs_data_set_string(client, "entry", setup.entry.c_str());
	obs_data_t *data = obs_data_create();
	obs_data_set_string(data, "auth_token", token.c_str());
	obs_data_set_string(data, "run_id", setup.run_id.c_str());
	obs_data_set_obj(data, "client", client);
	std::string json = obs_data_get_json(data);
	obs_data_release(data);
	obs_data_release(client);
	return json;
}

} // namespace

SioClient::SioClient(LinkSetup setup, SpscRing &ring, const SendFlag &flag, LinkOwner owner)
	: setup_(std::move(setup)),
	  ring_(ring),
	  flag_(flag),
	  owner_(std::move(owner)),
	  resampler_(setup_.mix_rate),
	  thread_([this] { run(); })
{
}

SioClient::~SioClient()
{
	stop();
}

void SioClient::request_stop()
{
	stop_.store(true);
	ws_.wake();
}

void SioClient::stop()
{
	request_stop();
	if (thread_.joinable())
		thread_.join();
}

void SioClient::run()
{
	int64_t wait_ms = 0;
	while (!stop_) {
		pause(wait_ms);
		if (stop_)
			break;
		end_.reset();
		if (connect())
			converse();
		ws_.close();
		listening_ = false;
		if (!end_)
			break; // stopped
		wait_ms = end_->retry_ms;
		if (end_->halt)
			wait_ms = -1;
	}
	done_.store(true);
}

// Waits for the given time, or for good when negative, taking the audio out of the ring meanwhile.
void SioClient::pause(int64_t ms)
{
	const int64_t until = now_ms() + ms;
	while (!stop_) {
		intake();
		const int64_t left = ms < 0 ? kTickMs : until - now_ms();
		if (left <= 0)
			return;
		ws_.wait(std::chrono::milliseconds(std::min(left, kTickMs)));
	}
}

bool SioClient::connect()
{
	owner_.event(LinkEvent(LinkEvent::Kind::Connecting));
	const WsClient::Open result = ws_.open(owner_.url() + kPath, [this] {
		intake();
		return stop_.load();
	});
	if (stop_)
		return false;
	if (result == WsClient::Open::Ok) {
		owner_.event(LinkEvent(LinkEvent::Kind::Connected));
		return true;
	}
	end_ = End{next_retry(), false, ws_.error()};
	LinkEvent event(LinkEvent::Kind::ConnectFailed);
	event.open = result;
	event.retry_ms = end_->retry_ms;
	event.text = end_->why;
	owner_.event(event);
	return false;
}

void SioClient::converse()
{
	codec_.reset();
	listening_ = false;
	waiting_ = Waiting::Open;
	waiting_since_ms_ = heard_ms_ = moved_ms_ = now_ms();
	silence_limit_ms_ = kAckTimeoutMs;
	while (!end_) {
		if (stop_) {
			goodbye();
			return;
		}
		step();
	}
	if (!end_->why.empty()) {
		LinkEvent event(LinkEvent::Kind::Lost);
		event.retry_ms = end_->retry_ms;
		event.text = end_->why;
		owner_.event(event);
	}
}

void SioClient::step()
{
	intake();
	send_audio();
	flush();
	read();
	check_deadlines();
	if (end_)
		return;
	int64_t timeout = kTickMs;
	if (listening_ && !backlog_.empty() && ws_.queue_empty())
		timeout = std::clamp(next_audio_ms_ - now_ms(), int64_t(0), kTickMs);
	ws_.wait(std::chrono::milliseconds(timeout));
}

// One message at a time: a second one is queued only when the first has left, so a closed flag stops the audio after the
// message already on its way.
void SioClient::send_audio()
{
	if (!listening_ || !ws_.queue_empty() || backlog_.empty() || now_ms() < next_audio_ms_)
		return;
	const float peak = peak_s16le(backlog_.front());
	for (float seen = peak_.load(); peak > seen && !peak_.compare_exchange_weak(seen, peak);) {
	}
	ws_.queue(codec_.encode_binary_event("asr_audio"), false);
	ws_.queue(std::move(backlog_.front()), true);
	backlog_.pop_front();
	next_audio_ms_ = now_ms() + kAudioGapMs;
}

void SioClient::flush()
{
	if (end_)
		return;
	const size_t before = ws_.sent_bytes();
	const WsClient::Status status = ws_.flush();
	if (status == WsClient::Status::Lost)
		lose(ws_.error());
	else if (status == WsClient::Status::Ok || ws_.sent_bytes() != before)
		moved_ms_ = now_ms();
}

void SioClient::read()
{
	std::string message;
	bool binary = false;
	while (!end_) {
		const WsClient::Status status = ws_.receive(message, binary);
		if (status == WsClient::Status::Lost)
			lose(ws_.error());
		if (status != WsClient::Status::Ok)
			return;
		heard_ms_ = now_ms();
		for (const Packet &packet : codec_.feed(message, binary))
			handle(packet);
	}
}

void SioClient::check_deadlines()
{
	const int64_t now = now_ms();
	if (end_)
		return;
	if (waiting_ != Waiting::Nothing) {
		if (const auto overdue = ack_overdue(waiting_since_ms_, now)) {
			refused(*overdue);
			return;
		}
	}
	if (now - heard_ms_ > silence_limit_ms_)
		lose("nothing from the server");
	else if (now - moved_ms_ >= kSendBlockedMs)
		lose("a send was blocked for too long");
}

// asr_stop, if we were listening, and a short wait for its answer: the server finishes the last phrase before that.
void SioClient::goodbye()
{
	if (!listening_)
		return;
	listening_ = false;
	const int64_t id = ask(Waiting::Nothing, "asr_stop", "{}");
	const int64_t until = now_ms() + kGoodbyeMs;
	std::string message;
	bool binary = false;
	while (now_ms() < until) {
		if (ws_.flush() == WsClient::Status::Lost)
			return;
		WsClient::Status status = ws_.receive(message, binary);
		while (status == WsClient::Status::Ok) {
			for (const Packet &packet : codec_.feed(message, binary)) {
				if (packet.type == Packet::Type::Ack && packet.ack_id == id)
					return;
			}
			status = ws_.receive(message, binary);
		}
		if (status == WsClient::Status::Lost)
			return;
		ws_.wait(std::chrono::milliseconds(kTickMs));
	}
}

// Ring -> 16 kHz -> messages of 100 ms. With the flag closed everything is thrown away, also what was waiting to go.
void SioClient::intake()
{
	Frame frame;
	if (!flag_.open()) {
		while (ring_.pop(frame)) {
		}
		resampler_.reset();
		gap_.reset();
		samples_.clear();
		backlog_.clear();
		return;
	}
	uint32_t received = 0;
	while (ring_.pop(frame)) {
		resampler_.push(frame.s, frame.n, samples_);
		received += frame.n;
	}
	// R88: a device that gives nothing is filled with silence at real time.
	if (const uint32_t zeros = gap_.zeros_due(now_ms(), received, setup_.mix_rate)) {
		const std::vector<float> silence(zeros, 0.0f);
		resampler_.push(silence.data(), zeros, samples_);
	}
	while (samples_.size() >= kPacketSamples) {
		// s16le: every platform OBS runs on is little-endian
		backlog_.emplace_back(reinterpret_cast<const char *>(samples_.data()),
				      kPacketSamples * sizeof(int16_t));
		samples_.erase(samples_.begin(), samples_.begin() + kPacketSamples);
		if (backlog_.size() > kBacklogMessages)
			backlog_.pop_front();
	}
}

void SioClient::handle(const Packet &packet)
{
	if (end_)
		return;
	switch (packet.type) {
	case Packet::Type::Open: {
		const Object handshake(packet.data);
		const int64_t limit = handshake.number("pingInterval") + handshake.number("pingTimeout");
		if (limit > 0)
			silence_limit_ms_ = limit;
		ws_.queue(codec_.encode_connect(), false);
		waiting_ = Waiting::Connect;
		waiting_since_ms_ = now_ms();
		break;
	}
	case Packet::Type::Ping:
		ws_.queue(std::string(SioCodec::kPong), false);
		break;
	case Packet::Type::Connect:
		sign_in();
		break;
	case Packet::Type::Ack:
		handle_ack(packet);
		break;
	case Packet::Type::Event:
		handle_event(packet);
		break;
	case Packet::Type::Disconnect: // the engine socket stays open, the namespace is gone
		lose("the server closed the namespace");
		break;
	case Packet::Type::ConnectError:
		lose("connect error: " + packet.data);
		break;
	case Packet::Type::Error:
		lose("protocol: " + packet.data);
		break;
	case Packet::Type::Pong:
		break;
	}
}

int64_t SioClient::ask(Waiting what, const char *name, const std::string &payload)
{
	ws_.queue(codec_.encode_event(name, payload, ++ack_id_), false);
	waiting_ = what;
	waiting_since_ms_ = now_ms();
	return ack_id_;
}

void SioClient::sign_in()
{
	const std::string token = owner_.token(token_refused_);
	if (token.empty()) {
		// R110: the call above asked for a new one, which is there in a moment. The first time that is not a
		// failure of the connection, whose pause may be 30 s by now.
		if (token_awaited_)
			lose("no access token yet");
		else
			end_ = End{kTokenWaitMs, false, "no access token yet"};
		token_awaited_ = true;
		return;
	}
	token_awaited_ = false;
	ask(Waiting::Authenticate, "authenticate", authentication(token, setup_));
}

void SioClient::start_recognition()
{
	ask(Waiting::Start, "asr_start", "{\"sample_rate\":" + std::to_string(kSendRate) + "}");
}

void SioClient::handle_ack(const Packet &packet)
{
	if (waiting_ == Waiting::Nothing || packet.ack_id != ack_id_)
		return;
	const Waiting answered = waiting_;
	waiting_ = Waiting::Nothing;
	const Object answer(packet.args.empty() ? "{}" : packet.args.front());
	if (!answer.flag("ok")) {
		refused(server_error(answer.text("error")));
		return;
	}
	if (answered == Waiting::Authenticate) {
		token_refused_ = false;
		const Object channel(answer.object("channel"));
		LinkEvent event(LinkEvent::Kind::SignedIn);
		event.channel_id = channel.number("id");
		event.text = channel.text("name");
		event.latest_version = answer.text("latest_version");
		owner_.event(event);
		start_recognition();
	} else if (answered == Waiting::Start) {
		listening_ = true;
		listening_since_ms_ = next_audio_ms_ = now_ms();
		owner_.event(LinkEvent(LinkEvent::Kind::Listening));
	}
}

void SioClient::handle_event(const Packet &packet)
{
	const Object data(packet.args.empty() ? "{}" : packet.args.front());
	if (packet.event == "asr_status") {
		if (data.text("state") == "error")
			refused(server_error(data.text("error")));
		return;
	}
	const bool partial = packet.event == "asr_partial";
	if (!partial && packet.event != "asr_segment")
		return; // asr_segment_failed and whatever a newer server says
	LinkEvent event(partial ? LinkEvent::Kind::Partial : LinkEvent::Kind::Segment);
	event.text = data.text("text");
	owner_.event(event);
}

void SioClient::refused(ServerError error)
{
	LinkEvent event(LinkEvent::Kind::Refused);
	event.error = error;
	owner_.event(event);
	waiting_ = Waiting::Nothing;
	switch (reaction(error)) {
	case Reaction::StartAgain: // R100: on the same socket
		listening_ = false;
		start_recognition();
		return;
	case Reaction::RetryAfterPause:
		end_ = End{kTakenOverPauseMs, false, "refused"};
		return;
	case Reaction::RefreshToken:
		// at once the first time; a second refusal in a row waits
		end_ = End{token_refused_ ? next_retry() : 0, false, "refused"};
		token_refused_ = true;
		return;
	case Reaction::NotBeforeLive:
	case Reaction::NotUntilUser:
		end_ = End{0, true, ""}; // the owner knows enough from Refused
		return;
	case Reaction::Retry:
		break;
	}
	lose("refused");
}

void SioClient::lose(std::string why)
{
	if (!end_)
		end_ = End{next_retry(), false, std::move(why)};
}

int64_t SioClient::next_retry()
{
	const int64_t listened = listening_ ? now_ms() - listening_since_ms_ : 0;
	listening_ = false;
	failures_ = Backoff::after_loss(failures_, listened);
	return Backoff::next(failures_, random_());
}

} // namespace jbl
