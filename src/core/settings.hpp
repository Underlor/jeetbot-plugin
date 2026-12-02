#pragma once

#include <string>

namespace jbm {

inline constexpr int kSchemaVersion = 1;
// Key of our object in a source's private settings.
inline constexpr const char *kSettingsKey = "jeetbot_monitor";

enum class Mode { Off, Own };

struct SourceSettings {
	Mode mode = Mode::Off;
	bool has_db = false;
	float db = 0;
	bool muted = false;
};

// What was read from the stored object, before any checking.
struct RawSettings {
	bool present = false;
	long long v = 0;
	std::string mode;
	bool has_db = false;
	double db = 0;
	bool muted = false;
};

// Unknown mode -> Off; db goes through clamp_db, so it is never non-finite and never louder than 0.
SourceSettings normalize(const RawSettings &);
const char *mode_name(Mode); // "off" | "own"

} // namespace jbm
