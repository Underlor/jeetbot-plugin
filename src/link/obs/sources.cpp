#include "link/obs/sources.hpp"

#include <obs.hpp>

#include <algorithm>

#include "link/core/store_model.hpp"
#include "shared/log.hpp"
#include "shared/mon_api.hpp"

namespace jbl {

namespace {

// The output channels OBS uses for the global Mic/Aux devices of Settings -> Audio.
constexpr uint32_t kMicChannels[] = {3, 4, 5, 6};

std::string text(const char *s)
{
	return s ? s : "";
}

std::vector<std::string> mic_channel_uuids()
{
	std::vector<std::string> uuids;
	for (uint32_t channel : kMicChannels) {
		OBSSourceAutoRelease source = obs_get_output_source(channel);
		if (source)
			uuids.push_back(text(obs_source_get_uuid(source)));
	}
	return uuids;
}

int group_of(const SourceEntry &e)
{
	if (e.channel)
		return 0;
	return input_capture_kind(e.kind) ? 1 : 2;
}

// The source with this uuid, unless it is on its way out.
OBSSourceAutoRelease alive(const std::string &uuid)
{
	OBSSourceAutoRelease source = uuid.empty() ? nullptr : obs_get_source_by_uuid(uuid.c_str());
	if (source && obs_source_removed(source))
		return nullptr;
	return source;
}

} // namespace

std::vector<SourceEntry> list_sources()
{
	std::vector<SourceEntry> entries;
	obs_enum_sources(
		[](void *param, obs_source_t *source) {
			if (obs_source_get_type(source) != OBS_SOURCE_TYPE_INPUT || obs_source_removed(source) ||
			    !(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO))
				return true;
			static_cast<std::vector<SourceEntry> *>(param)->push_back(
				{text(obs_source_get_uuid(source)), text(obs_source_get_name(source)),
				 text(obs_source_get_unversioned_id(source)), false});
			return true;
		},
		&entries);

	const std::vector<std::string> channels = mic_channel_uuids();
	for (SourceEntry &e : entries)
		e.channel = std::find(channels.begin(), channels.end(), e.uuid) != channels.end();
	std::stable_sort(entries.begin(), entries.end(),
			 [](const SourceEntry &a, const SourceEntry &b) { return group_of(a) < group_of(b); });
	return entries;
}

void Mic::refresh(int64_t now_ms)
{
	if (suspended_)
		return;
	if (state_.found && !alive(state_.uuid))
		lose(now_ms);
	if (!state_.found)
		pick();
	OBSSourceAutoRelease source = state_.found ? alive(state_.uuid) : nullptr;
	if (source)
		apply(source);
}

void Mic::listen(bool on)
{
	listening_ = on;
	if (!on) {
		tap_.detach();
		return;
	}
	OBSSourceAutoRelease source = state_.found && !suspended_ ? alive(state_.uuid) : nullptr;
	if (source)
		apply(source);
}

void Mic::suspend(int64_t now_ms)
{
	suspended_ = true;
	if (state_.found)
		lose(now_ms);
	tap_.detach();
}

void Mic::resume(int64_t now_ms)
{
	suspended_ = false;
	refresh(now_ms);
}

bool Mic::choose(const std::string &uuid)
{
	OBSSourceAutoRelease source = alive(uuid);
	if (!source)
		return false;
	const SavedMic mic{uuid, text(obs_source_get_name(source))};
	remember_mic(saved_, mic);
	take(mic);
	if (!suspended_)
		apply(source);
	return true;
}

void Mic::lose(int64_t now_ms)
{
	tap_.detach();
	jb_log(LOG_INFO, "microphone \"%s\" is gone", state_.name.c_str());
	state_.uuid.clear();
	state_.found = false;
	if (!state_.lost_at_ms)
		state_.lost_at_ms = now_ms;
}

void Mic::pick()
{
	const std::vector<SourceEntry> entries = list_sources();
	std::vector<SourceInfo> existing;
	std::vector<std::string> channels;
	for (const SourceEntry &e : entries) {
		existing.push_back({e.uuid, e.name, e.kind});
		if (e.channel)
			channels.push_back(e.uuid);
	}
	const Pick p = pick_source(saved_, existing, channels);
	state_.ambiguous = p.ambiguous;
	for (const SourceEntry &e : entries) {
		if (e.uuid != p.uuid)
			continue;
		keep({e.uuid, e.name}, e.kind.c_str());
		take({e.uuid, e.name});
		return;
	}
}

void Mic::take(const SavedMic &mic)
{
	state_.uuid = mic.uuid;
	state_.name = mic.name;
	state_.found = true;
	state_.ambiguous = false;
	state_.lost_at_ms.reset();
	jb_log(LOG_INFO, "microphone \"%s\"", mic.name.c_str());
}

// A saved microphone found again under another uuid keeps its place, and the first one ever used is saved. One that was
// taken only because it was the only one is not put above the user's own.
void Mic::keep(const SavedMic &mic, const char *kind)
{
	if (saved_.empty()) {
		remember_mic(saved_, mic);
		return;
	}
	for (const SavedMic &m : saved_)
		if (m.uuid == mic.uuid)
			return;
	if (!input_capture_kind(kind))
		return;
	for (SavedMic &m : saved_)
		if (m.name == mic.name) {
			m.uuid = mic.uuid;
			return;
		}
}

// The tap on the source when listening is wanted, and what has to be read on this thread for the callback.
void Mic::apply(obs_source_t *source)
{
	const std::string name = text(obs_source_get_name(source));
	if (name != state_.name) {
		for (SavedMic &m : saved_)
			if (m.uuid == state_.uuid)
				m.name = name;
		state_.name = name;
	}
	if (!listening_)
		tap_.detach();
	else if (!tap_.attached_to(source))
		tap_.attach(source);
	else
		// «Monitor Only»: the getter logs on OBS 33, so it is never asked from the audio callback
		tap_.set_monitor_only(mon_api_get(source) == jbm::CoreMon::MonitorOnly);
}

} // namespace jbl
