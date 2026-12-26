#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "link/core/decide.hpp"
#include "link/core/errors.hpp"

namespace jbl {

// What the dock says for what the session knows. The words are in the locale files: here are their keys.

// A page of the service's site that a line of the dock links to.
enum class Page {
	None,
	Plans,    // R96
	Download, // R98, R99
};

// What the status line depends on.
struct StatusFacts {
	Status status = Status::NotLinked;  // the one decide() picked
	std::optional<ServerError> refusal; // with Status::Refused
	bool insecure = false;              // the last certificate check failed
	bool unreachable = false;           // the last try to reach the server failed
	bool mic_lost = false;              // there was a microphone and it went away
};

struct Line {
	const char *key;
	Page page = Page::None; // the link that follows the words
};

Line status_text(const StatusFacts &);
const char *page_link_key(Page page); // the words of the link; not for Page::None

// The red dot: the server takes the sound now.
bool takes_sound(Status status);

struct CheckButton {
	bool shown;
	bool enabled;
	bool stops; // a check runs: the button ends it
};

// R83: during a stream the phrase is shown in the button's place.
CheckButton check_button(bool live, bool listen, int64_t check_left_ms);

// Whole minutes of a check left, counted up.
int minutes_left(int64_t ms);

// site: "https://jeetbot.cc" or the other name.
std::string page_url(Page page, std::string_view site);

// Whether the dock may open this address: a page on one of the service's two names, over TLS.
bool site_page(std::string_view url);

} // namespace jbl
