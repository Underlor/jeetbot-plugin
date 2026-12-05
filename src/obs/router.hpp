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

	Router(Dispatcher &ui, Controller &controller);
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
	// "" when undone, "running" while a test or move runs, "no_record" when the record does not count.
	std::string undo();
	// The ask step: [Play], then [Yes] / [No]. false when the step is not waiting for that.
	bool play();
	bool answer(bool heard);

	// From the reconcile tick: the routed device is still listed (R66); an unanswered question counts as no
	// after kAskSeconds.
	void tick();
	// Any reason a test must not go on: the monitoring device changed, the collection or profile goes, exit.
	void abort(const char *why);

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
	void next_candidate();
	void test_candidate();
	void on_candidate(const CheckOutcome &o);
	void reject_candidate(const char *how);
	void write_profile(const jbm::Candidate &c);
	void restore();
	void end(const char *result);

	Controller &controller_;
	SelfTest test_;
	jbm::ResultStore results_;
	bool started_ = false;

	Step step_ = Step::Idle;
	bool holding_ = false;
	jbm::AudioSnapshot snapshot_;
	std::vector<jbm::Candidate> candidates_;
	size_t next_ = 0;
	uint64_t ask_deadline_ns_ = 0;
	int pending_answer_ = -1; // an answer given while the chime still plays: 0 no, 1 yes

	jbm::RouteRecord record_;
	bool missing_ = false;
	uint64_t last_tick_ns_ = 0;
};
