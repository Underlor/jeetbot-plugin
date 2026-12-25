#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace jbl {

// A microphone the user had, as the settings keep it: most recent first.
struct SavedMic {
	std::string uuid;
	std::string name;
};

// A source with sound that exists now.
struct SourceInfo {
	std::string uuid;
	std::string name;
	std::string kind; // the source type id
};

struct Pick {
	std::string uuid;       // empty: none
	bool ambiguous = false; // none, because there are several to choose from
};

bool input_capture_kind(std::string_view kind);

// R85-R89. The first saved uuid that exists; else the first saved name that exists on an input capture; else the only
// candidate, a global Mic/Aux channel (mic_channels holds their uuids) or an input capture.
Pick pick_source(const std::vector<SavedMic> &saved, const std::vector<SourceInfo> &existing,
		 const std::vector<std::string> &mic_channels);

} // namespace jbl
