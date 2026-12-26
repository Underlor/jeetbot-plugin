#pragma once

#include <obs.h>
#include <obs-frontend-api.h>

#include <atomic>
#include <functional>

#include "shared/dispatcher.hpp"

namespace jbl {

// What the module does about what libobs and the frontend tell.
struct EventActions {
	std::function<void()> look;                    // T-UI: look at the outputs and the sources again
	std::function<void()> suspend;                 // T-UI, at once: the scene collection goes away (R87)
	std::function<void()> resume;                  // T-UI: a scene collection is loaded
	std::function<void()> shutdown;                // T-UI: OBS is closing
	std::function<void(obs_source_t *)> destroyed; // at once, on the thread that destroys the source
};

// Connects the global source signals and the frontend events. start() and stop() run on T-UI. After stop() returns no
// handler of ours is running or will run.
class Events {
public:
	Events(Dispatcher &ui, EventActions actions) : ui_(ui), actions_(std::move(actions)) {}
	~Events() { stop(); }

	Events(const Events &) = delete;
	Events &operator=(const Events &) = delete;

	void start();
	void stop();
	// Any thread, never blocks: one call of `look` on T-UI for all the requests that come before it runs.
	void request_look();

private:
	static void source_cb(void *self, calldata_t *);
	static void destroy_cb(void *self, calldata_t *);
	static void frontend_cb(enum obs_frontend_event, void *self);

	Dispatcher &ui_;
	EventActions actions_;
	std::atomic<bool> pending_{false};
	bool started_ = false;
};

} // namespace jbl
