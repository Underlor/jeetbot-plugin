/*
Jeetbot plugin for OBS Studio
Copyright (C) 2026 Underlor

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#pragma once

#include <obs-frontend-api.h>

#include <cstdint>
#include <string>
#include <vector>

#include "core/routing.hpp"
#include "obs/controller.hpp"
#include "obs/selftest.hpp"

// The routing check's buttons and the move of OBS monitoring (R56, R57, R62-R68). T-UI only.
//
// "Enable" moves monitoring, through libobs and the profile's [Audio] keys, to an endpoint no input hears and the
// streamer hears; "Undo" puts back the exact name and id it found, and restores or removes each [Audio] key as it
// was. The undo record is in the profile's [Jeetbot] section and counts only while monitoring is still where
// "Enable" put it.
class Router {
public:
	enum class Step {
		Idle,
		Checking,  // "Check" runs
		Testing,   // "Enable" runs a test
		AskPlay,   // waits for the click that plays the chime (R63)
		Chiming,   // the chime plays
		AskAnswer, // waits for "heard it?"
	};

	Router(ReconcileDispatcher &ui, Controller &controller);
	~Router();

	Router(const Router &) = delete;
	Router &operator=(const Router &) = delete;

	// Loads the stored results and connects the frontend events.
	void start();
	// Ends a test or a move under way (monitoring goes back to where it was) and disconnects.
	void stop();

	// The buttons. "" when it started; otherwise why not: "running", or the output to stop first ("stream",
	// "recording", "replay_buffer", "output"). Nothing plays unless it started.
	std::string check();
	std::string route();
	// "" when undone, "running" while a test or move runs, "no_record" when the record does not count, "failed"
	// when libobs did not take the device (the profile and the record stay as they were).
	std::string undo();
	// The ask step: [Play], then [Yes] / [No]. false when the step is not waiting for that.
	bool play();
	bool answer(bool heard);
	// The dock's "Check again" on a clean setup: the line comes back with "Check" under its warning; nothing plays
	// until that click. Off again by the same toggle, by a check or "Enable", or when the line has more to say.
	void recheck(bool on);

	// From the reconcile tick: the routed device is still listed (R66); an unanswered question counts as no
	// after kAskSeconds.
	void tick();
	// Any reason a test or move must not go on: the collection or profile goes, an output starts during a move, exit.
	void abort(const char *why);
	// What the routing line shows; the controller calls it on every publish.
	RoutingView view(const RoutingInputs &in);

	Step step() const { return step_; }
	const jbm::ResultStore &results() const { return results_; }

	static constexpr int kAskSeconds = 30;

private:
	static void frontend_cb(enum obs_frontend_event, void *self);
	void on_frontend_event(enum obs_frontend_event);

	std::string refusal(jbm::CheckEvent event, const char *what);
	void store(const CheckOutcome &o);
	void read_record();
	void on_first(const CheckOutcome &o);
	void log_not_candidates(const jbm::RouteFacts &f, const std::vector<EarsResult> &ears);
	void next_candidate();
	void test_candidate();
	void on_candidate(const CheckOutcome &o);
	void reject_candidate(const char *how);
	bool moving() const { return step_ != Step::Idle && step_ != Step::Checking; }
	bool same_profile() const;
	bool move_intact();
	void write_profile(const jbm::Candidate &c);
	void restore();
	void drop_stale_record();
	void note_untested(const CheckOutcome &o);
	void untested_line(const jbm::MonKey &mon, const std::vector<CaptureInput> &inputs, RoutingView &v) const;
	void end(const char *result);
	void take_baseline();
	void take_stored_baseline();
	bool can_route();
	void set_step(Step s);

	ReconcileDispatcher &ui_;
	Controller &controller_;
	SelfTest test_;
	jbm::ResultStore results_;
	bool started_ = false;

	Step step_ = Step::Idle;
	bool holding_ = false;
	jbm::AudioSnapshot snapshot_;      // monitoring as "Enable" found it: what restore() goes back to
	jbm::AudioSnapshot origin_;        // what the record names as the origin (route_origin)
	config_t *move_profile_ = nullptr; // the profile "Enable" started in, as an object and a name (R67)
	std::string move_profile_name_;
	std::string moved_to_id_; // the device the move set last; "" before the first move and after restore()
	std::vector<jbm::Candidate> candidates_;
	size_t next_ = 0;
	uint64_t ask_deadline_ns_ = 0;
	int pending_answer_ = -1; // an answer given while the chime still plays: 0 no, 1 yes

	jbm::RouteRecord record_;
	bool missing_ = false;
	// R64: OBS did not take the device of the last "Undo"; the band says so, naming it, until the line changes or a
	// button is pressed.
	bool undo_failed_ = false;
	std::string undo_failed_device_;
	// R59: the inputs the last valid run on each device could not hear, so the line can say why.
	struct UntestedNote {
		jbm::MonKey mon;
		jbm::InputKey key;
		bool filter = false;
	};
	std::vector<UntestedNote> untested_;
	uint64_t last_tick_ns_ = 0;

	// R60: the hint. The inputs and device as they were after loading or the last check; a change from them shows it.
	uint64_t loaded_ns_ = 0; // the baseline is taken a moment after loading, when the sources have settled
	bool baseline_taken_ = false;
	jbm::MonKey baseline_mon_;
	std::vector<jbm::InputKey> baseline_;
	bool started_with_mixer_ = false;
	bool checked_since_start_ = false;
	bool route_checked_ = false; // "Enable" ran its first check: its end takes the baseline
	bool recheck_ = false;

	// R61: whether "Enable" has a device to try, refreshed every few seconds; not after it found none for the
	// same device and endpoints.
	std::string can_route_mon_;
	uint64_t can_route_ns_ = 0;
	bool can_route_ = false;
	std::string failed_mon_;
	std::vector<std::string> failed_endpoints_;
};
