#include "link/obs/events.hpp"

namespace jbl {

namespace {

// After any of these the microphone may be another, or there may be one now.
constexpr const char *kSourceSignals[] = {"source_create", "source_load", "source_rename", "source_remove"};
constexpr const char *kDestroy = "source_destroy";

} // namespace

// Source signals fire on any thread, also inside libobs's enumerations: the handler only asks for a look.
void Events::source_cb(void *self, calldata_t *)
{
	static_cast<Events *>(self)->request_look();
}

// The only signal a source deleted in the OBS window gets: the callback leaves it here and now.
void Events::destroy_cb(void *self, calldata_t *cd)
{
	Events &events = *static_cast<Events *>(self);
	obs_source_t *source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!source)
		return;
	events.actions_.destroyed(source);
	events.request_look();
}

void Events::frontend_cb(enum obs_frontend_event event, void *self)
{
	Events &events = *static_cast<Events *>(self);
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		events.actions_.resume();
		events.request_look();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
		events.actions_.suspend();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTING:
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
	case OBS_FRONTEND_EVENT_STREAMING_STOPPING:
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		events.request_look();
		break;
	case OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN:
	case OBS_FRONTEND_EVENT_EXIT:
		events.actions_.shutdown();
		break;
	default:
		break;
	}
}

void Events::request_look()
{
	if (pending_.exchange(true))
		return;
	ui_.post([this] {
		pending_.store(false);
		actions_.look();
	});
}

void Events::start()
{
	if (started_)
		return;
	started_ = true;
	signal_handler_t *sh = obs_get_signal_handler();
	for (const char *signal : kSourceSignals)
		signal_handler_connect(sh, signal, source_cb, this);
	signal_handler_connect(sh, kDestroy, destroy_cb, this);
	obs_frontend_add_event_callback(frontend_cb, this);
}

void Events::stop()
{
	if (!started_)
		return;
	started_ = false;
	obs_frontend_remove_event_callback(frontend_cb, this);
	// disconnect takes the signal's mutex, which is held while its handlers run: they are done when it returns
	signal_handler_t *sh = obs_get_signal_handler();
	for (const char *signal : kSourceSignals)
		signal_handler_disconnect(sh, signal, source_cb, this);
	signal_handler_disconnect(sh, kDestroy, destroy_cb, this);
}

} // namespace jbl
