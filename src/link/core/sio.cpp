#include "link/core/sio.hpp"

#include <utility>

namespace jbl {

namespace {

constexpr size_t kBad = std::string_view::npos;
constexpr int kMaxDepth = 32; // the parser recurses: a message of brackets must not overflow the stack

bool digit(std::string_view s, size_t i)
{
	return i < s.size() && s[i] >= '0' && s[i] <= '9';
}

bool hex(char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

size_t spaces(std::string_view s, size_t i)
{
	while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
		i++;
	return i;
}

// The skip_* functions return the position after the JSON item that starts at i, or kBad.
size_t skip_string(std::string_view s, size_t i)
{
	if (i >= s.size() || s[i] != '"')
		return kBad;
	for (i++; i < s.size(); i++) {
		if (s[i] == '"')
			return i + 1;
		if (static_cast<unsigned char>(s[i]) < 0x20)
			return kBad;
		if (s[i] != '\\')
			continue;
		if (++i >= s.size())
			return kBad;
		if (s[i] == 'u') {
			for (int k = 0; k < 4; k++)
				if (++i >= s.size() || !hex(s[i]))
					return kBad;
		} else if (std::string_view("\"\\/bfnrt").find(s[i]) == kBad) {
			return kBad;
		}
	}
	return kBad;
}

size_t skip_digits(std::string_view s, size_t i)
{
	if (!digit(s, i))
		return kBad;
	while (digit(s, i))
		i++;
	return i;
}

size_t skip_number(std::string_view s, size_t i)
{
	if (i < s.size() && s[i] == '-')
		i++;
	i = i < s.size() && s[i] == '0' ? i + 1 : skip_digits(s, i);
	if (i != kBad && i < s.size() && s[i] == '.')
		i = skip_digits(s, i + 1);
	if (i != kBad && i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
		i++;
		if (i < s.size() && (s[i] == '+' || s[i] == '-'))
			i++;
		i = skip_digits(s, i);
	}
	return i;
}

size_t skip_value(std::string_view s, size_t i, int depth);

// An array or an object that starts at i.
size_t skip_group(std::string_view s, size_t i, int depth)
{
	const bool object = s[i] == '{';
	const char close = object ? '}' : ']';
	i = spaces(s, i + 1);
	if (i < s.size() && s[i] == close)
		return i + 1;
	while (i < s.size()) {
		if (object) {
			i = skip_string(s, spaces(s, i));
			if (i == kBad)
				return kBad;
			i = spaces(s, i);
			if (i >= s.size() || s[i] != ':')
				return kBad;
			i++;
		}
		i = skip_value(s, i, depth);
		if (i == kBad)
			return kBad;
		i = spaces(s, i);
		if (i >= s.size())
			return kBad;
		if (s[i] == close)
			return i + 1;
		if (s[i] != ',')
			return kBad;
		i++;
	}
	return kBad;
}

size_t skip_value(std::string_view s, size_t i, int depth)
{
	i = spaces(s, i);
	if (i >= s.size())
		return kBad;
	if (s[i] == '"')
		return skip_string(s, i);
	if (s[i] == '{' || s[i] == '[')
		return depth < kMaxDepth ? skip_group(s, i, depth + 1) : kBad;
	for (std::string_view word : {std::string_view("true"), std::string_view("false"), std::string_view("null")})
		if (s.compare(i, word.size(), word) == 0)
			return i + word.size();
	return skip_number(s, i);
}

bool whole_value(std::string_view s, char first)
{
	return !s.empty() && s.front() == first && skip_value(s, 0, 0) == s.size();
}

// The items of a JSON array that whole_value() has accepted, each as its own text.
std::vector<std::string> items(std::string_view array)
{
	std::vector<std::string> out;
	size_t i = spaces(array, 1);
	while (i < array.size() && array[i] != ']') {
		const size_t end = skip_value(array, i, 0);
		out.emplace_back(array.substr(i, end - i));
		i = spaces(array, end);
		if (array[i] == ',')
			i = spaces(array, i + 1);
	}
	return out;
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
		return whole_value(text.substr(1), '{') ? one(Packet::Type::Open, text.substr(1))
							: error("bad handshake");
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
		return whole_value(rest, '{') ? one(Packet::Type::Connect, rest) : error("bad connect");
	case '1':
		return rest.empty() ? one(Packet::Type::Disconnect) : error("bad disconnect");
	case '4':
		return whole_value(rest, '{') ? one(Packet::Type::ConnectError, rest) : error("bad connect error");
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
	while (digit(rest, i) && i < 18)
		i++;
	for (size_t k = 0; k < i; k++)
		p.ack_id = (p.ack_id < 0 ? 0 : p.ack_id * 10) + (rest[k] - '0');
	rest.remove_prefix(i);

	if (!whole_value(rest, '['))
		return error("bad payload");
	p.args = items(rest);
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
