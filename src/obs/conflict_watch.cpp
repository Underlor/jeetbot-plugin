#include "obs/conflict_watch.hpp"

#include <obs.h>

#include <set>

#include "obs/bench_hooks.hpp"
#include "obs/default_device.hpp"
#include "obs/handler_gate.hpp"
#include "shared/log.hpp"

namespace {

// The trigger the capture handlers run against; it lives as long as the process, like their connections.
struct Trigger {
	HandlerGate<const std::function<void()>> gate;
	std::function<void()> fn;
};

Trigger &capture_trigger()
{
	static Trigger t;
	return t;
}

void on_signal(void *, calldata_t *)
{
	capture_trigger().gate.run([](const std::function<void()> &fn) { fn(); });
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

std::vector<std::string> input_uuids()
{
	std::vector<std::string> uuids;
	obs_enum_sources(
		[](void *param, obs_source_t *src) {
			if (obs_source_get_type(src) != OBS_SOURCE_TYPE_INPUT ||
			    !(obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO))
				return true;
			if (const char *uuid = obs_source_get_uuid(src))
				static_cast<std::vector<std::string> *>(param)->push_back(uuid);
			return true;
		},
		&uuids);
	return uuids;
}

std::string setting(obs_source_t *src, const char *key)
{
	obs_data_t *settings = obs_source_get_settings(src);
	std::string v = settings ? obs_data_get_string(settings, key) : "";
	obs_data_release(settings);
	return v;
}

} // namespace

jbm::MonKey monitoring_key()
{
	const char *name = nullptr;
	const char *id = nullptr;
	obs_get_audio_monitoring_device(&name, &id);
	jbm::MonKey k;
	k.id = id ? id : "";
	if (k.id == "default")
		k.resolved_default = default_render_device_id();
	return k;
}

// Output and application captures carry OBS_SOURCE_DO_NOT_SELF_MONITOR, input captures a device_id; media, browser
// and image sources have neither. A video capture device's audio (dshow_input, its own or a custom audio device) is
// not in the set: DirectShow lists capture endpoints only, never a render endpoint, so it hears the monitoring
// device only through a capture endpoint that mixes the output in (a "Stereo Mix"), which the check leaves out.
bool capture_input_key(obs_source_t *src, jbm::InputKey &key, bool *output_device)
{
	if (obs_source_removed(src))
		return false;
	const bool self_monitor_flag = obs_source_get_output_flags(src) & OBS_SOURCE_DO_NOT_SELF_MONITOR;
	std::string device = setting(src, "device_id");
	if (output_device)
		*output_device = self_monitor_flag && !device.empty();
	if (device.empty() && self_monitor_flag)
		device = setting(src, "window"); // application audio capture
	if (!self_monitor_flag && device.empty())
		return false;
	const char *uuid = obs_source_get_uuid(src);
	const char *kind = obs_source_get_id(src);
	key = {};
	key.uuid = uuid ? uuid : "";
	key.kind = kind ? kind : "";
	key.device_or_window = device;
	if (device == "default" && self_monitor_flag)
		key.resolved_default = default_render_device_id();
	return true;
}

void ConflictWatch::start(std::function<void()> trigger)
{
	Trigger &t = capture_trigger();
	t.fn = std::move(trigger);
	t.gate.open(&t.fn);
	if (obs_get_version() >= kDedupVersion && !dedup_connected_) {
		signal_handler_connect(obs_get_signal_handler(), "deduplication_changed", on_signal, nullptr);
		dedup_connected_ = true;
	}
}

void ConflictWatch::stop()
{
	// The global handler is the only one we can take away. The per-source ones stay and find the gate closed.
	if (dedup_connected_) {
		signal_handler_disconnect(obs_get_signal_handler(), "deduplication_changed", on_signal, nullptr);
		dedup_connected_ = false;
	}
	Trigger &t = capture_trigger();
	t.gate.close();
	t.fn = nullptr;
}

void ConflictWatch::rescan()
{
	mon_ = monitoring_key();
	const std::string &mon_id = mon_.id;

	std::vector<Entry> fresh;
	for (const std::string &uuid : input_uuids()) {
		obs_source_t *src = obs_get_source_by_uuid(uuid.c_str());
		if (!src)
			continue;
		Entry e;
		if (capture_input_key(src, e.in.key, &e.in.output_device)) {
			connect_capture_signals(src);
			e.in.name = obs_source_get_name(src) ? obs_source_get_name(src) : "";
			const std::string &device_id = e.in.key.device_or_window;

			// The id rule is for output captures of a device. The default endpoint is resolved only when exactly
			// one of the two ids is "default".
			std::string def;
			e.cap.match = jbm::DeviceMatch::No;
			if (e.in.output_device) {
				if ((device_id == "default") != (mon_id == "default"))
					def = default_render_device_id();
				e.cap.match = jbm::match_device_ids(device_id, mon_id, def, kRules);
			}
			e.cap.active = obs_source_active(src);
			e.cap.muted = obs_source_muted(src);
			e.cap.mul = obs_source_get_volume(src);
			fresh.push_back(std::move(e));
		}
		obs_source_release(src);
	}

	// R58: the stored results add the inputs measured as hearing the monitoring device; never under the bench
	// override, which ignores the conflict as a whole.
	std::vector<std::string> id_matches;
	std::vector<jbm::InputKey> keys;
	for (const Entry &e : fresh) {
		if (e.cap.match != jbm::DeviceMatch::No)
			id_matches.push_back(e.in.key.uuid);
		keys.push_back(e.in.key);
	}
	const std::set<std::string> leaks = jbm::leak_set(id_matches, results_, mon_, keys);
	for (Entry &e : fresh)
		e.cap.heard = e.cap.match == jbm::DeviceMatch::No && leaks.count(e.in.key.uuid) &&
			      !bench_ignore_conflict();

	for (const Entry &e : fresh) {
		bool changed = true;
		for (const Entry &old : captures_) {
			if (old.in.key.uuid == e.in.key.uuid) {
				changed = old.cap.match != e.cap.match || old.cap.heard != e.cap.heard ||
					  jbm::capture_live(old.cap) != jbm::capture_live(e.cap);
				break;
			}
		}
		if (changed)
			jb_log(LOG_INFO, "conflict: capture \"%s\" id=%s monitor=%s match=%s heard=%d live=%d",
			       e.in.name.c_str(), e.in.key.device_or_window.c_str(), mon_id.c_str(),
			       match_text(e.cap.match), e.cap.heard ? 1 : 0, jbm::capture_live(e.cap) ? 1 : 0);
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
		if (e.in.key.uuid == uuid)
			return e.cap.match != jbm::DeviceMatch::No || e.cap.heard;
	return false;
}

std::string ConflictWatch::source_name() const
{
	for (const Entry &e : captures_)
		if ((e.cap.match != jbm::DeviceMatch::No || e.cap.heard) && jbm::capture_live(e.cap))
			return e.in.name;
	return "";
}

std::vector<CaptureInput> ConflictWatch::inputs() const
{
	std::vector<CaptureInput> out;
	for (const Entry &e : captures_)
		out.push_back(e.in);
	return out;
}
