#pragma once

#include <string_view>
#include <vector>

namespace jbm {

enum class DeviceMatch { Yes, No, Unknown };
enum class IdRules { Windows, Pulse };

// Does an output capture record the monitoring device? default_id is the id of the default render endpoint
// ("" if unknown or not applicable).
DeviceMatch match_device_ids(std::string_view capture_id, std::string_view monitor_id, std::string_view default_id,
			     IdRules rules);

// One capture-set input. Tracks are deliberately absent: the loopback lands on the capture's tracks
// whatever the source's are.
struct Capture {
	DeviceMatch match;
	bool active;
	bool muted;
	float mul;
	bool heard = false; // the last valid check measured it hearing the monitoring device (R58)
};

// active, unmuted and a fader above 0.0001
bool capture_live(const Capture &c);
// some live capture is in the leak set: match != No, or heard. A measurement never clears an id match.
bool conflict_active(const std::vector<Capture> &captures);
// some capture is live, whatever device it matches (R53)
bool any_capture_live(const std::vector<Capture> &captures);

} // namespace jbm
