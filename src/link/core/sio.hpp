#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace jbl {

// One message of the server, decoded.
struct Packet {
	enum class Type {
		Open, // data: the handshake object
		Ping,
		Pong,
		Connect,      // data: the object
		Disconnect,   // the server closed the namespace: a loss although the socket stays open
		Ack,          // ack_id, args
		Event,        // event, args, attachment
		ConnectError, // data: the object
		Error,        // data: what was wrong; the connection counts as lost
	};

	Type type = Type::Error;
	std::string data{};
	std::string event{};             // any name: an unknown one is for the caller to ignore
	std::vector<std::string> args{}; // each one as JSON text
	int64_t ack_id = -1;
	std::string attachment{};
};

// Engine.IO 4 and Socket.IO 5 over a WebSocket, for one namespace: only what this server sends is accepted. The JSON is
// checked to be well formed and handed on as text.
class SioCodec {
public:
	static constexpr size_t kMaxMessage = 1024 * 1024;
	static constexpr std::string_view kPong = "3";

	explicit SioCodec(std::string nsp);

	// One WebSocket message. Nothing comes out of the first half of a binary event, the next message completes it.
	std::vector<Packet> feed(std::string_view text_or_binary, bool binary);
	void reset(); // for a new connection

	std::string encode_connect() const;
	// json_payload is one JSON value; an ack_id of -1 asks for no answer.
	std::string encode_event(std::string_view name, std::string_view json_payload, int64_t ack_id = -1) const;
	// The text half of an event that carries bytes; the bytes follow as one binary message.
	std::string encode_binary_event(std::string_view name) const;

private:
	std::vector<Packet> packet(std::string_view text);
	std::vector<Packet> message(char type, std::string_view rest);
	std::vector<Packet> arguments(char type, std::string_view rest, bool attached);

	std::string nsp_;
	std::optional<Packet> pending_; // an event that waits for its bytes
};

} // namespace jbl
