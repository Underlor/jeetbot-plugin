#pragma once

#include <obs.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "link/core/source_pick.hpp"
#include "link/obs/mic_tap.hpp"

namespace jbl {

// A source with sound, as the list of microphones shows it.
struct SourceEntry {
	std::string uuid;
	std::string name;
	std::string kind; // the source type id
	bool channel;     // one of the global Mic/Aux channels
};

// The global Mic/Aux channels first, then the input captures, then every other source with sound. T-UI.
std::vector<SourceEntry> list_sources();

struct MicState {
	std::string uuid; // empty: none
	std::string name;
	bool found = false;
	bool ambiguous = false;            // several microphones and none chosen (R89)
	std::optional<int64_t> lost_at_ms; // the one in use went away and none has been found since (R85)
};

// The microphone: which source it is, and the tap on it while listening is wanted. All of it runs on the UI thread,
// except source_destroyed. A source is held by its uuid, a reference lives inside one function.
class Mic {
public:
	explicit Mic(SpscRing &ring) : tap_(ring) {}

	// Looks for the microphone when there is none, follows its name, and keeps the tap where it belongs.
	// `now_ms` is the clock of Facts::now_ms.
	void refresh(int64_t now_ms);
	// Whether the tap is wanted. Without it no source has a callback of ours (R71).
	void listen(bool on);
	// R87: from the start of a scene collection change until it is loaded nothing is tapped or looked for. A new
	// object starts suspended: OBS has not loaded the collection yet.
	void suspend(int64_t now_ms);
	void resume(int64_t now_ms);
	// The user's choice; false when there is no such source.
	bool choose(const std::string &uuid);
	// The source_destroy handler, on whichever thread destroys.
	void source_destroyed(obs_source_t *source) { tap_.source_destroyed(source); }

	// The microphones the user had, most recent first, as the settings keep them.
	void set_saved(std::vector<SavedMic> saved) { saved_ = std::move(saved); }
	const std::vector<SavedMic> &saved() const { return saved_; }
	const MicState &state() const { return state_; }
	MicTap &tap() { return tap_; }
	const MicTap &tap() const { return tap_; }

private:
	void lose(int64_t now_ms);
	void pick();
	void take(const SavedMic &mic);
	void keep(const SavedMic &mic, const char *kind);
	void apply(obs_source_t *source);

	MicTap tap_;
	std::vector<SavedMic> saved_;
	MicState state_;
	bool listening_ = false;
	bool suspended_ = true;
};

} // namespace jbl
