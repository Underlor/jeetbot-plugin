#include "obs/conflict_watch.hpp"

#include <obs.h>

#include <mutex>

#include "obs/bench_hooks.hpp"
#include "obs/default_device.hpp"
#include "obs/log.hpp"

namespace {

// The trigger lives for the whole process: per-source connections are never disconnected, so their handlers
// must have something valid to run against whenever a capture signals. stop() empties it; a handler
// that finds it empty does nothing. The mutex is held across the call, so after stop() returns no
// handler is inside the trigger.
struct TriggerSlot {
	std::mutex mutex;
	std::function<void()> fn;
};

TriggerSlot &slot()
{
	static TriggerSlot s;
	return s;
}

void on_signal(void *, calldata_t *)
{
	TriggerSlot &s = slot();
	std::lock_guard<std::mutex> lock(s.mutex);
	if (s.fn)
		s.fn();
}

constexpr uint32_t kDedupVersion = 32u << 24;

#ifdef _WIN32
constexpr jbm::IdRules kRules = jbm::IdRules::Windows;
#else
constexpr jbm::IdRules kRules = jbm::IdRules::Pulse;
#endif

void connect_capture_signals(obs_source_t *src)
{
	signal_handler_t *sh = obs_source_get_signal_handler(src);
	if (!sh)
		return;
	// Same callback and data connect once, so doing this on every scan is safe.
	for (const char *sig : {"mute", "volume", "activate", "deactivate", "update"})
		signal_handler_connect(sh, sig, on_signal, nullptr);
}

const char *match_text(jbm::DeviceMatch m)
{
	switch (m) {
	case jbm::DeviceMatch::Yes:
		return "yes";
	case jbm::DeviceMatch::No:
		return "no";
	default:
		return "unknown";
	}
}

std::vector<std::string> output_capture_candidates()
{
	std::vector<std::string> uuids;
	obs_enum_sources(
		[](void *param, obs_source_t *src) {
			if (!(obs_source_get_output_flags(src) & OBS_SOURCE_DO_NOT_SELF_MONITOR))
				return true;
			if (const char *uuid = obs_source_get_uuid(src))
				static_cast<std::vector<std::string> *>(param)->push_back(uuid);
			return true;
		},
		&uuids);
	return uuids;
}

std::string device_id_of(obs_source_t *src)
{
	obs_data_t *settings = obs_source_get_settings(src);
	std::string id = settings ? obs_data_get_string(settings, "device_id") : "";
	obs_data_release(settings);
	return id;
}

} // namespace

void ConflictWatch::start(std::function<void()> trigger)
{
	{
		TriggerSlot &s = slot();
		std::lock_guard<std::mutex> lock(s.mutex);
		s.fn = std::move(trigger);
	}
	if (obs_get_version() >= kDedupVersion && !dedup_connected_) {
		signal_handler_connect(obs_get_signal_handler(), "deduplication_changed", on_signal, nullptr);
		dedup_connected_ = true;
	}
}

void ConflictWatch::stop()
{
	// Disconnect first: it waits for a handler that is running, and the global handler is the only
	// one we can take away. The per-source ones stay and find the slot empty.
	if (dedup_connected_) {
		signal_handler_disconnect(obs_get_signal_handler(), "deduplication_changed", on_signal, nullptr);
		dedup_connected_ = false;
	}
	TriggerSlot &s = slot();
	std::lock_guard<std::mutex> lock(s.mutex);
	s.fn = nullptr;
}

void ConflictWatch::rescan()
{
	const char *mon_name = nullptr;
	const char *mon_id_c = nullptr;
	obs_get_audio_monitoring_device(&mon_name, &mon_id_c);
	const std::string mon_id = mon_id_c ? mon_id_c : "";

	std::vector<Entry> fresh;
	for (const std::string &uuid : output_capture_candidates()) {
		obs_source_t *src = obs_get_source_by_uuid(uuid.c_str());
		if (!src)
			continue;
		const std::string device_id = device_id_of(src);
		if (!device_id.empty()) {
			connect_capture_signals(src);

			// The default endpoint is resolved only when exactly one of the two ids is "default".
			std::string def;
			if ((device_id == "default") != (mon_id == "default"))
				def = default_render_device_id();

			Entry e;
			e.uuid = uuid;
			e.name = obs_source_get_name(src) ? obs_source_get_name(src) : "";
			e.device_id = device_id;
			e.cap.match = jbm::match_device_ids(device_id, mon_id, def, kRules);
			e.cap.active = obs_source_active(src);
			e.cap.muted = obs_source_muted(src);
			e.cap.mul = obs_source_get_volume(src);

			bool changed = true;
			for (const Entry &old : captures_) {
				if (old.uuid == uuid) {
					changed = old.cap.match != e.cap.match ||
						  jbm::capture_live(old.cap) != jbm::capture_live(e.cap);
					break;
				}
			}
			if (changed)
				jb_log(LOG_INFO,
				       "conflict: capture \"%s\" id=%s monitor=%s default=%s match=%s live=%d",
				       e.name.c_str(), device_id.c_str(), mon_id.c_str(),
				       def.empty() ? "-" : def.c_str(), match_text(e.cap.match),
				       jbm::capture_live(e.cap) ? 1 : 0);
			fresh.push_back(std::move(e));
		}
		obs_source_release(src);
	}
	captures_ = std::move(fresh);
}

bool ConflictWatch::active() const
{
	if (bench_ignore_conflict())
		return false;
	std::vector<jbm::Capture> caps;
	for (const Entry &e : captures_)
		caps.push_back(e.cap);
	return jbm::conflict_active(caps);
}

bool ConflictWatch::any_capture_live() const
{
	std::vector<jbm::Capture> caps;
	for (const Entry &e : captures_)
		caps.push_back(e.cap);
	return jbm::any_capture_live(caps);
}

bool ConflictWatch::is_feedback_capture(const std::string &uuid) const
{
	for (const Entry &e : captures_)
		if (e.uuid == uuid)
			return e.cap.match != jbm::DeviceMatch::No;
	return false;
}

std::string ConflictWatch::source_name() const
{
	for (const Entry &e : captures_)
		if (e.cap.match != jbm::DeviceMatch::No && jbm::capture_live(e.cap))
			return e.name;
	return "";
}
