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

#include "obs/router.hpp"

#include "obs/log.hpp"
#include "obs/outputs.hpp"

namespace {

const char *output_text(jbm::OutputKind k)
{
	switch (k) {
	case jbm::OutputKind::Stream:
		return "stream";
	case jbm::OutputKind::Recording:
		return "recording";
	case jbm::OutputKind::ReplayBuffer:
		return "replay_buffer";
	case jbm::OutputKind::Other:
		return "output";
	case jbm::OutputKind::None:
		break;
	}
	return "";
}

} // namespace

Router::Router(Dispatcher &ui, Controller &controller)
	: controller_(controller),
	  test_(ui, [this](bool on) {
		  if (on)
			  controller_.hold_taps();
		  else
			  controller_.release_taps();
	  })
{
}

Router::~Router()
{
	stop();
}

void Router::start()
{
	if (started_)
		return;
	started_ = true;
	obs_frontend_add_event_callback(frontend_cb, this);
}

void Router::stop()
{
	if (!started_)
		return;
	started_ = false;
	obs_frontend_remove_event_callback(frontend_cb, this);
	abort("unload");
}

void Router::frontend_cb(enum obs_frontend_event event, void *self)
{
	static_cast<Router *>(self)->on_frontend_event(event);
}

void Router::on_frontend_event(enum obs_frontend_event event)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_PROFILE_CHANGING:
		abort("profile change");
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		abort("collection change");
		break;
	case OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN:
	case OBS_FRONTEND_EVENT_EXIT:
		abort("exit");
		break;
	default:
		break;
	}
}

// R56, R57: only the buttons start a test, and only while no audio output is active.
std::string Router::refusal(jbm::CheckEvent event, const char *what)
{
	const AudioOutputs o = active_audio_outputs();
	jbm::CheckFacts f;
	f.event = event;
	f.streaming = o.streaming;
	f.recording = o.recording;
	f.replay_buffer = o.replay_buffer;
	f.other_output = o.other;
	f.test_running = test_.running() || step_ != Step::Idle;
	const jbm::CheckRequest r = jbm::check_request(f);
	if (r.kind == jbm::CheckRequest::Run)
		return "";
	if (r.kind == jbm::CheckRequest::Nothing)
		return "running";
	jb_log(LOG_INFO, "%s: blocked by %s", what, output_text(r.output));
	return output_text(r.output);
}

std::string Router::check()
{
	std::string why = refusal(jbm::CheckEvent::CheckClicked, "check");
	if (!why.empty())
		return why;
	step_ = Step::Checking;
	if (!test_.start({"button", {}}, [this](const CheckOutcome &) { step_ = Step::Idle; })) {
		step_ = Step::Idle;
		return "running";
	}
	return "";
}

void Router::abort(const char *why)
{
	test_.abort(why);
}
