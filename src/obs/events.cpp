#include "obs/events.hpp"

#include <obs.h>

#include <atomic>
#include <cstring>
#include <string>

#include "obs/bench_hooks.hpp"
#include "shared/log.hpp"

namespace {

// Source signals fire on any thread. No lock of ours is held while a handler runs: OBS's UI thread emits
// source_remove while it holds its sources lock, and a source_destroy handler on libobs's destruction thread
// takes that lock when it releases a twin, so a lock shared by the two would hang OBS.
// stop() needs none either: signal_handler_disconnect takes the signal's mutex, which signal_handler_signal
// holds across its callback loop, so it returns once no handler of that signal runs on another thread.
std::atomic<Events *> g_self{nullptr};

// Signals whose handler only posts a pass for the source.
const char *kPostSignals[] = {"source_create", "source_load", "source_rename", "source_audio_activate",
			      "source_audio_deactivate"};
constexpr const char *kRemove = "source_remove";
constexpr const char *kDestroy = "source_destroy";

} // namespace

void Events::source_signal_cb(void *signal, calldata_t *cd)
{
	obs_source_t *src = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!src)
		return;
	if (Events *self = g_self.load())
		self->on_source_signal(static_cast<const char *>(signal), src);
}

void Events::on_source_signal(const char *signal, obs_source_t *src)
{
	const bool destroy = std::strcmp(signal, kDestroy) == 0;
	const bool remove = std::strcmp(signal, kRemove) == 0;

	if (destroy) {
		bench_pause("source_destroy");
		// Posts the pass itself.
		controller_.source_gone(src);
	} else {
		if (remove)
			controller_.yield_now(src);
		if (const char *uuid = obs_source_get_uuid(src))
			ui_.post([this, id = std::string(uuid)] { controller_.reconcile(id); });
	}

	// The capture set may have changed. Its other half, a device_id, is a setting that only T-UI reads, so any
	// input with audio counts here; the posts coalesce into one pass.
	if ((destroy || remove || std::strcmp(signal, "source_create") == 0 ||
	     std::strcmp(signal, "source_load") == 0) &&
	    obs_source_get_type(src) == OBS_SOURCE_TYPE_INPUT && (obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO))
		ui_.post_reconcile_all();
	if (remove)
		bench_pause("source_remove");
}

void Events::frontend_cb(enum obs_frontend_event event, void *self)
{
	static_cast<Events *>(self)->on_frontend_event(event);
}

void Events::on_frontend_event(enum obs_frontend_event event)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		controller_.resume();
		controller_.reconcile_all();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
		controller_.suspend();
		break;
	case OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN:
	case OBS_FRONTEND_EVENT_EXIT:
		controller_.shutdown();
		break;
	default:
		break;
	}
}

void Events::start()
{
	if (started_)
		return;
	started_ = true;
	g_self.store(this);
	signal_handler_t *sh = obs_get_signal_handler();
	for (const char *name : kPostSignals)
		signal_handler_connect(sh, name, source_signal_cb, const_cast<char *>(name));
	signal_handler_connect(sh, kRemove, source_signal_cb, const_cast<char *>(kRemove));
	signal_handler_connect(sh, kDestroy, source_signal_cb, const_cast<char *>(kDestroy));
	obs_frontend_add_event_callback(frontend_cb, this);
}

void Events::stop()
{
	if (!started_)
		return;
	started_ = false;
	obs_frontend_remove_event_callback(frontend_cb, this);
	signal_handler_t *sh = obs_get_signal_handler();
	for (const char *name : kPostSignals)
		signal_handler_disconnect(sh, name, source_signal_cb, const_cast<char *>(name));
	signal_handler_disconnect(sh, kRemove, source_signal_cb, const_cast<char *>(kRemove));
	signal_handler_disconnect(sh, kDestroy, source_signal_cb, const_cast<char *>(kDestroy));
	// Every handler that was running has returned, and none will start.
	g_self.store(nullptr);
}
