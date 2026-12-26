#include "link/core/sio.hpp"

#include "link/core/json.hpp"

#include <utility>

namespace jbl {

namespace {

bool digit(char c)
{
	return c >= '0' && c <= '9';
}

std::vector<Packet> one(Packet::Type type, std::string_view data = {})
{
	Packet p{type};
	p.data = std::string(data);
	return {std::move(p)};
}

std::vector<Packet> error(std::string_view what)
{
	return one(Packet::Type::Error, what);
}

} // namespace

SioCodec::SioCodec(std::string nsp) : nsp_(std::move(nsp)) {}

void SioCodec::reset()
{
	pending_.reset();
}

std::vector<Packet> SioCodec::feed(std::string_view data, bool binary)
{
	if (data.size() > kMaxMessage) {
		reset();
		return error("message too long");
	}
	if (!binary)
		return packet(data);
	if (!pending_)
		return error("bytes nothing announced");
	Packet p = std::move(*pending_);
	reset();
	p.attachment = std::string(data);
	return {std::move(p)};
}

std::vector<Packet> SioCodec::packet(std::string_view text)
{
	// the server's ping may arrive between an event and its bytes
	if (text == "2")
		return one(Packet::Type::Ping);
	if (text == "3")
		return one(Packet::Type::Pong);
	if (pending_) {
		reset();
		return error("bytes of an event are missing");
	}
	if (!text.empty() && text[0] == '0')
		return json_is(text.substr(1), '{') ? one(Packet::Type::Open, text.substr(1)) : error("bad handshake");
	if (text.size() < 2 || text[0] != '4')
		return error("unexpected packet");

	char type = text[1];
	std::string_view rest = text.substr(2);
	const bool attached = type == '5';
	if (attached) {
		if (rest.substr(0, 2) != "1-")
			return error("an event must carry one attachment");
		rest.remove_prefix(2);
		type = '2';
	}
	if (rest.substr(0, nsp_.size()) != nsp_)
		return error("foreign namespace");
	rest.remove_prefix(nsp_.size());
	if (!rest.empty()) {
		if (rest[0] != ',')
			return error("foreign namespace");
		rest.remove_prefix(1);
	}
	return attached ? arguments(type, rest, true) : message(type, rest);
}

std::vector<Packet> SioCodec::message(char type, std::string_view rest)
{
	switch (type) {
	case '0':
		return json_is(rest, '{') ? one(Packet::Type::Connect, rest) : error("bad connect");
	case '1':
		return rest.empty() ? one(Packet::Type::Disconnect) : error("bad disconnect");
	case '4':
		return json_is(rest, '{') ? one(Packet::Type::ConnectError, rest) : error("bad connect error");
	case '2':
	case '3':
		return arguments(type, rest, false);
	default:
		return error("unexpected packet");
	}
}

// An event ('2') or an ack ('3'): an optional id and an array.
std::vector<Packet> SioCodec::arguments(char type, std::string_view rest, bool attached)
{
	Packet p{type == '2' ? Packet::Type::Event : Packet::Type::Ack};
	size_t i = 0;
	while (i < rest.size() && digit(rest[i]) && i < 18)
		i++;
	for (size_t k = 0; k < i; k++)
		p.ack_id = (p.ack_id < 0 ? 0 : p.ack_id * 10) + (rest[k] - '0');
	rest.remove_prefix(i);

	if (!json_is(rest, '['))
		return error("bad payload");
	for (std::string_view item : json_items(rest))
		p.args.emplace_back(item);
	if (p.type == Packet::Type::Ack)
		return p.ack_id >= 0 ? std::vector<Packet>{std::move(p)} : error("an ack without an id");

	if (p.args.empty() || p.args.front().front() != '"')
		return error("an event without a name");
	p.event = p.args.front().substr(1, p.args.front().size() - 2);
	p.args.erase(p.args.begin());
	if (!attached)
		return {std::move(p)};
	pending_ = std::move(p);
	return {};
}

std::string SioCodec::encode_connect() const
{
	return "40" + nsp_ + ",";
}

std::string SioCodec::encode_event(std::string_view name, std::string_view json_payload, int64_t ack_id) const
{
	std::string out = "42" + nsp_ + ",";
	if (ack_id >= 0)
		out += std::to_string(ack_id);
	out.append("[\"").append(name).append("\",").append(json_payload).append("]");
	return out;
}

std::string SioCodec::encode_binary_event(std::string_view name) const
{
	std::string out = "451-" + nsp_ + ",[\"";
	out.append(name).append("\",{\"_placeholder\":true,\"num\":0}]");
	return out;
}

} // namespace jbl
