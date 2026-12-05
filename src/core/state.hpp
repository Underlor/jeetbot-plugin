#pragma once

#include "core/settings.hpp"

#include <optional>

namespace jbm {

// What OBS's own monitoring says about a source. MonitorOnly is reported on 31.1 and 32.x only.
enum class CoreMon { Off, On, MonitorOnly };

enum class RowState { Hidden, NeedsSetup, Off, Stock, StockOnly, Own, OwnMuted, OwnBlocked };

struct SourceFacts {
	bool is_audio_input = false;   // public input, has the audio flag, not removed
	bool audio_active = false;     // obs_source_audio_active
	bool feedback_capture = false; // in the leak set: records the monitoring device by id or measured (R14)
	bool browser_unrouted = false; // browser source without "Control audio via OBS"
	bool mixer_hidden = false;
	bool conflict = false;
	CoreMon core = CoreMon::Off;
	SourceSettings s;
	float fader_db = 0;
};

struct Decision {
	RowState row = RowState::Hidden;
	bool attach = false;         // a twin and a capture callback exist for the source
	bool forward = false;        // the callback passes audio to the twin
	float twin_mul = 0;          // volume of the twin
	bool write_mode_off = false; // OBS's own monitoring wins: persist mode=off
	bool can_enter_own = false;  // false on StockOnly and on Stock during the conflict
	float shown_db = 0;
};

Decision decide(const SourceFacts &);

struct UserAction {
	enum Kind { ToggleEar, SetLevel, SetMuted, UseStock } kind = ToggleEar;
	float db = 0;
	bool muted = false;
};

struct ActionPlan {
	bool ok = false;
	// "monitor_only" | "blocked" | "suspended" | "not_listed"; null when ok.
	// "suspended" is raised by the caller while the plugin is suspended; plan_action never returns it.
	const char *error = nullptr;
	SourceSettings s;                        // the settings to store; the current ones when not ok
	bool write_settings = false;             // s differs from the stored settings
	bool detach_first = false;               // let go of the source before anything else
	std::optional<bool> set_core_monitoring; // set OBS's own monitoring on or off
};

ActionPlan plan_action(const SourceFacts &, const UserAction &);

} // namespace jbm
