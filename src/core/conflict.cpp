#include "core/conflict.hpp"

#include <algorithm>
#include <string>

namespace jbm {

namespace {
constexpr std::string_view kDefault = "default";
constexpr std::string_view kPulseMonitorSuffix = ".monitor";
constexpr float kLiveFloor = 0.0001f;

DeviceMatch match_windows(std::string_view capture_id, std::string_view monitor_id, std::string_view default_id)
{
	const bool cap_default = capture_id == kDefault;
	const bool mon_default = monitor_id == kDefault;
	if (cap_default && mon_default)
		return DeviceMatch::Yes;
	if (cap_default || mon_default) {
		if (default_id.empty())
			return DeviceMatch::Unknown;
		(cap_default ? capture_id : monitor_id) = default_id;
	}
	return capture_id == monitor_id ? DeviceMatch::Yes : DeviceMatch::No;
}

DeviceMatch match_pulse(std::string_view capture_id, std::string_view monitor_id)
{
	if (capture_id == monitor_id)
		return DeviceMatch::Yes;
	if (capture_id == std::string(monitor_id) + std::string(kPulseMonitorSuffix))
		return DeviceMatch::Yes;
	if (capture_id == kDefault || monitor_id == kDefault)
		return DeviceMatch::Unknown;
	return DeviceMatch::No;
}
} // namespace

DeviceMatch match_device_ids(std::string_view capture_id, std::string_view monitor_id, std::string_view default_id,
			     IdRules rules)
{
	if (capture_id.empty() || monitor_id.empty())
		return DeviceMatch::No;
	return rules == IdRules::Windows ? match_windows(capture_id, monitor_id, default_id)
					 : match_pulse(capture_id, monitor_id);
}

bool capture_live(const Capture &c)
{
	return c.active && !c.muted && c.mul > kLiveFloor;
}

bool conflict_active(const std::vector<Capture> &captures)
{
	return std::any_of(captures.begin(), captures.end(),
			   [](const Capture &c) { return capture_live(c) && (c.match != DeviceMatch::No || c.heard); });
}

bool any_capture_live(const std::vector<Capture> &captures)
{
	return std::any_of(captures.begin(), captures.end(), capture_live);
}

} // namespace jbm
