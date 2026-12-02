#include "obs/events.hpp"

#include <obs.h>

#include <cstring>
#include <mutex>
#include <string>

#include "obs/log.hpp"

namespace {

// Source signals fire on any thread, and a handler may be running when stop() is called. The mutex is held
// across the call, so after stop() has emptied the slot no handler is inside Events or will enter it.
struct Slot {
	std::mutex mutex;
	Events *self = nullptr;
};

Slot &slot()
{
	static Slot s;
	return s;
}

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
	Slot &s = slot();
	std::lock_guard<std::mutex> lock(s.mutex);
	if (s.self)
		s.self->on_source_signal(static_cast<const char *>(signal), src);
}

void Events::on_source_signal(const char *signal, obs_source_t *src)
{
	const bool destroy = std::strcmp(signal, kDestroy) == 0;
	const bool remove = std::strcmp(signal, kRemove) == 0;

	if (destroy) {
		// Posts the pass itself.
		controller_.source_gone(src);
	} else {
		if (remove)
			controller_.yield_now(src);
		if (const char *uuid = obs_source_get_uuid(src))
			ui_.post([this, id = std::string(uuid)] { controller_.reconcile(id); });
	}

	// The set of audio captures may have changed.
	if ((destroy || remove || std::strcmp(signal, "source_create") == 0 ||
	     std::strcmp(signal, "source_load") == 0) &&
	    (obs_source_get_output_flags(src) & OBS_SOURCE_DO_NOT_SELF_MONITOR))
		ui_.post_reconcile_all();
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
	{
		Slot &s = slot();
		std::lock_guard<std::mutex> lock(s.mutex);
		s.self = this;
	}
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
	// A handler that was already running holds the mutex; once it is ours, none is inside and none will enter.
	Slot &s = slot();
	std::lock_guard<std::mutex> lock(s.mutex);
	s.self = nullptr;
}
