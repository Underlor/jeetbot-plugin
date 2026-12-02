#pragma once

#include <QObject>
#include <QTimer>

#include <atomic>
#include <functional>

#include "obs/controller.hpp"

// Runs the controller's work on the Qt UI thread: posted calls, the reconcile tick, the one-shot hold behind
// post_after, the coalesced trigger and the save timer. Created and destroyed on the UI thread. Queued calls
// that are still pending when it is destroyed are dropped.
class QtDispatcher final : public QObject, public Dispatcher {
public:
	// reconcile_all runs on every tick and on every coalesced trigger; save writes the scene collection.
	QtDispatcher(std::function<void()> reconcile_all, std::function<void()> save);
	~QtDispatcher() override;

	void post(std::function<void()> fn) override;
	void set_tick_ms(int ms) override;
	void post_after(int ms, std::function<void()> fn) override;

	// Any thread. Any number of calls between two runs post one pass; the capture's volume signal
	// fires continuously during a fader drag.
	void post_reconcile_all() override;

	// T-UI. Starts the save timer unless it is running; a call while it runs does not restart it, so a
	// steady stream of changes still saves every 2 s.
	void request_save();

private:
	std::function<void()> reconcile_all_;
	std::function<void()> save_;
	std::function<void()> after_fn_;
	std::atomic<bool> reconcile_pending_{false};
	QTimer tick_;
	QTimer after_;
	QTimer save_timer_;
};
