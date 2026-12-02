#pragma once

#include <obs-frontend-api.h>

#include "obs/controller.hpp"
#include "ui/dispatcher_qt.hpp"

// Connects libobs to the controller: the global source signals and the frontend events.
// start() and stop() run on T-UI. After stop() returns no handler of ours is running or will run.
class Events {
public:
	Events(Controller &controller, QtDispatcher &ui) : controller_(controller), ui_(ui) {}
	~Events() { stop(); }

	Events(const Events &) = delete;
	Events &operator=(const Events &) = delete;

	void start();
	void stop();

private:
	static void source_signal_cb(void *signal, calldata_t *);
	static void frontend_cb(enum obs_frontend_event, void *self);

	void on_source_signal(const char *signal, obs_source_t *src);
	void on_frontend_event(enum obs_frontend_event);

	Controller &controller_;
	QtDispatcher &ui_;
	bool started_ = false;
};
