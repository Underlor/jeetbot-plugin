#include "link/core/json.hpp"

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

// The character of a JSON escape other than \u.
char unescaped(char c)
{
	switch (c) {
	case 'b':
		return '\b';
	case 'f':
		return '\f';
	case 'n':
		return '\n';
	case 'r':
		return '\r';
	case 't':
		return '\t';
	default:
		return c; // a quote, a backslash or a slash
	}
}

// The four hex digits at i of a string that skip_string has accepted.
uint32_t code_unit(std::string_view s, size_t i)
{
	uint32_t unit = 0;
	for (size_t k = 0; k < 4; k++) {
		const char c = s[i + k];
		unit = unit * 16 + static_cast<uint32_t>(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
	}
	return unit;
}

void append_utf8(std::string &out, uint32_t code)
{
	const auto byte = [&](uint32_t b) {
		out.push_back(static_cast<char>(b));
	};
	if (code < 0x80) {
		byte(code);
		return;
	}
	if (code < 0x800) {
		byte(0xC0 | (code >> 6));
	} else {
		if (code < 0x10000) {
			byte(0xE0 | (code >> 12));
		} else {
			byte(0xF0 | (code >> 18));
			byte(0x80 | ((code >> 12) & 0x3F));
		}
		byte(0x80 | ((code >> 6) & 0x3F));
	}
	byte(0x80 | (code & 0x3F));
}

} // namespace

bool json_is(std::string_view s, char first)
{
	return !s.empty() && s.front() == first && skip_value(s, 0, 0) == s.size();
}

std::vector<std::string_view> json_items(std::string_view array)
{
	std::vector<std::string_view> out;
	size_t i = spaces(array, 1);
	while (i < array.size() && array[i] != ']') {
		const size_t end = skip_value(array, i, 0);
		out.push_back(array.substr(i, end - i));
		i = spaces(array, end);
		if (array[i] == ',')
			i = spaces(array, i + 1);
	}
	return out;
}

std::string_view json_member(std::string_view object, std::string_view key)
{
	const size_t first = spaces(object, 0);
	const size_t last = skip_value(object, first, 0);
	if (last == kBad || object[first] != '{' || spaces(object, last) != object.size())
		return {};
	size_t i = spaces(object, first + 1);
	while (i < object.size() && object[i] == '"') {
		const size_t colon = spaces(object, skip_string(object, i));
		const size_t value = spaces(object, colon + 1);
		const size_t end = skip_value(object, value, 0);
		if (object.substr(i + 1, key.size()) == key && object[i + 1 + key.size()] == '"')
			return object.substr(value, end - value);
		i = spaces(object, end);
		if (object[i] == ',')
			i = spaces(object, i + 1);
	}
	return {};
}

std::string json_string(std::string_view value)
{
	std::string out;
	if (value.empty() || value.front() != '"' || skip_string(value, 0) != value.size())
		return out;
	for (size_t i = 1; i + 1 < value.size(); i++) {
		if (value[i] != '\\') {
			out.push_back(value[i]);
			continue;
		}
		if (value[++i] != 'u') {
			out.push_back(unescaped(value[i]));
			continue;
		}
		uint32_t code = code_unit(value, i + 1);
		i += 4;
		// a character beyond the first 65536 comes as two halves
		if (code >= 0xD800 && code < 0xDC00 && value.substr(i + 1, 2) == "\\u") {
			code = 0x10000 + ((code - 0xD800) << 10) + (code_unit(value, i + 3) - 0xDC00);
			i += 6;
		}
		append_utf8(out, code);
	}
	return out;
}

int64_t json_int(std::string_view value)
{
	int64_t number = 0;
	if (value.size() > 18)
		return 0;
	for (const char c : value) {
		if (c < '0' || c > '9')
			return 0;
		number = number * 10 + (c - '0');
	}
	return number;
}

} // namespace jbl
