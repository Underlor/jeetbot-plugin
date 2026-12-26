#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace jbl {

// Just enough JSON to read what the server says. A value is handed around as its own JSON text.

// Whether text is one well-formed value that starts with `first` ('{' or '['), with nothing around it.
bool json_is(std::string_view text, char first);
// The items of an array that json_is(array, '[') accepts.
std::vector<std::string_view> json_items(std::string_view array);
// The value under `key` of an object; empty when there is none or `object` is not a well-formed object.
std::string_view json_member(std::string_view object, std::string_view key);
// A string value, unescaped; empty when the value is not a string.
std::string json_string(std::string_view value);
// A whole number of zero or more; zero when the value is anything else.
int64_t json_int(std::string_view value);

} // namespace jbl
