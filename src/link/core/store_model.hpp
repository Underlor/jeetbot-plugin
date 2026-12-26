#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "link/core/source_pick.hpp"

namespace jbl {

// What the two files of the module hold: link.json (the account) and config.json (the settings).
inline constexpr int kStoreVersion = 1;
inline constexpr size_t kMaxSavedMics = 32;

// link.json as read, before any checking; a missing or broken file leaves the defaults.
struct RawLink {
	long long v = 0;
	std::string refresh; // base64 of the encrypted refresh token
	long long channel_id = 0;
	std::string channel_name;
};

struct Link {
	std::string refresh;
	int64_t channel_id = 0; // 0: linked, but the question about the channel had no answer yet
	std::string channel_name;
};

// R115: nothing means "not linked".
std::optional<Link> read_link(const RawLink &);

struct RawConfig {
	long long v = 0;
	bool has_listen = false;
	bool listen = false;
	long long host = 0;
	std::vector<SavedMic> mics;
	bool dock_shown_once = false;
	std::string latest_seen;
};

struct Config {
	bool listen = true; // on right after linking; nothing is sent before a stream
	int host = 0;
	std::vector<SavedMic> mics;
	bool dock_shown_once = false;
	std::string latest_seen;
};

Config read_config(const RawConfig &);

// Puts mic first; at most kMaxSavedMics are kept.
void remember_mic(std::vector<SavedMic> &mics, const SavedMic &mic);

// R99: whether the version the server names ("1.2.0") is above this one. An unreadable one is not.
bool newer_version(std::string_view latest, std::string_view current);

} // namespace jbl
