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

#include <string>

#include "core/routing.hpp"
#include "obs/controller.hpp"
#include "obs/selftest.hpp"

// The routing check's button (R56, R57). T-UI only.
class Router {
public:
	enum class Step {
		Idle,
		Checking, // "Check" runs
	};

	Router(Dispatcher &ui, Controller &controller);
	~Router();

	Router(const Router &) = delete;
	Router &operator=(const Router &) = delete;

	// Connects the frontend events.
	void start();
	// Ends a test under way and disconnects.
	void stop();

	// The button. "" when it started; otherwise why not: "running", or the output to stop first ("stream",
	// "recording", "replay_buffer", "output"). Nothing plays unless it started.
	std::string check();

	// Any reason a test must not go on: the monitoring device changed, the collection or profile goes, exit.
	void abort(const char *why);

	Step step() const { return step_; }

private:
	static void frontend_cb(enum obs_frontend_event, void *self);
	void on_frontend_event(enum obs_frontend_event);

	std::string refusal(jbm::CheckEvent event, const char *what);

	Controller &controller_;
	SelfTest test_;
	bool started_ = false;

	Step step_ = Step::Idle;
};
