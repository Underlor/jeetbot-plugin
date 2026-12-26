#include "link/core/decide.hpp"

#include <algorithm>

namespace jbl {

namespace {

// The refusal that still applies, if any.
std::optional<ServerError> standing_refusal(const Facts &f)
{
	if (!f.refusal)
		return std::nullopt;
	const Reaction r = reaction(f.refusal->code);
	const int64_t age = f.now_ms - f.refusal->at_ms;
	if (r == Reaction::NotBeforeLive && age >= kRefusalPauseMs)
		return std::nullopt;
	if (r == Reaction::RetryAfterPause && age >= kTakenOverPauseMs)
		return std::nullopt;
	return f.refusal->code;
}

// No socket is opened while a refusal of this kind stands.
bool keeps_away(ServerError code)
{
	const Reaction r = reaction(code);
	return r == Reaction::NotBeforeLive || r == Reaction::RetryAfterPause || r == Reaction::NotUntilUser;
}

// How long the source in use has been gone; nothing when there is one, or never was one.
std::optional<int64_t> missing_for(const Facts &f)
{
	if (f.source_found || !f.source_lost_at_ms)
		return std::nullopt;
	return f.now_ms - *f.source_lost_at_ms;
}

Status status_line(const Facts &f, const Decision &d, bool refused, bool checking)
{
	const std::optional<int64_t> missing = missing_for(f);
	if (!f.source_found && !(missing && *missing < kSourceMissingSaidMs))
		return f.source_ambiguous && !missing ? Status::ChooseMicrophone : Status::NoMicrophone;
	if (refused)
		return Status::Refused;
	if (d.want_socket && f.sock != Sock::Listening)
		return Status::NoConnection;
	if (!f.enabled)
		return Status::Off;
	// "listening" and "checking" mean that the microphone is heard: a muted one is said to be muted
	if (f.muted)
		return Status::Muted;
	if (checking)
		return Status::Checking;
	return d.want_socket ? Status::Listening : Status::Waiting;
}

} // namespace

Decision decide(const Facts &f)
{
	Decision d;
	d.end_check = f.live && f.check_left_ms > 0;
	if (!f.linked)
		return d;

	const bool checking = !f.live && f.check_left_ms > 0;
	const std::optional<int64_t> missing = missing_for(f);
	// R85: for a while after the source is gone the session stays and carries zeroes
	const bool has_source = f.source_found || (missing && *missing < kSourceMissingStopMs);
	const std::optional<ServerError> refusal = standing_refusal(f);
	const bool away = refusal && keeps_away(*refusal);

	d.want_socket = f.enabled && (f.live || checking) && has_source && !away;
	d.may_send = d.want_socket;
	d.status = status_line(f, d, refusal.has_value(), checking);
	return d;
}

int64_t check_left(std::optional<int64_t> started_ms, int64_t now_ms)
{
	if (!started_ms)
		return 0;
	return std::max<int64_t>(*started_ms + kCheckMs - now_ms, 0);
}

LiveState live_state(const std::vector<OutputFact> &outputs)
{
	LiveState state;
	for (const OutputFact &o : outputs) {
		if (!o.service || !o.active || o.stopping)
			continue;
		state.live = true;
		state.tracks |= o.track;
	}
	return state;
}

bool on_air_for_viewers(bool obs_muted, bool active, bool monitor_only, float volume, uint32_t source_mixers,
			uint32_t live_tracks)
{
	if (obs_muted || !active || monitor_only || !(volume > 0.0f))
		return false;
	return live_tracks == kAnyTrack || (source_mixers & live_tracks) != 0;
}

} // namespace jbl
