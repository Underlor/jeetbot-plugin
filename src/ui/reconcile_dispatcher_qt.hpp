#pragma once

#include <QTimer>

#include <atomic>
#include <functional>

#include "obs/controller.hpp"
#include "shared/dispatcher_qt.hpp"

// Runs the controller's work on the Qt UI thread: posted calls and the hold behind post_after through QtDispatcher, and
// on top of them the reconcile tick, the coalesced trigger and the save timer. Created and destroyed on the UI thread.
class QtReconcileDispatcher final : public ReconcileDispatcher {
public:
	// reconcile_all runs on every tick and on every coalesced trigger; save writes the scene collection.
	QtReconcileDispatcher(std::function<void()> reconcile_all, std::function<void()> save);
	~QtReconcileDispatcher() override;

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
	std::atomic<bool> reconcile_pending_{false};
	QtDispatcher qt_; // before the timers: it is their context and has to outlive them
	QTimer tick_;
	QTimer save_timer_;
};
