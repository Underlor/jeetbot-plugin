#pragma once

#include <obs.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "core/settings.hpp"
#include "core/state.hpp"
#include "obs/conflict_watch.hpp"
#include "obs/twin.hpp"

// Where the Qt side (or a test) lets the controller run things on the UI thread.
struct Dispatcher {
	virtual void post(std::function<void()>) = 0;               // any thread
	virtual void set_tick_ms(int ms) = 0;                       // T-UI; period of the reconcile tick
	virtual void post_after(int ms, std::function<void()>) = 0; // T-UI; one pending call, a new one replaces it
	virtual void post_reconcile_all() = 0;                      // any thread; calls until it runs post one pass
	virtual ~Dispatcher() = default;
};

struct RowView {
	std::string uuid, name;
	jbm::RowState row = jbm::RowState::Hidden;
	float shown_db = 0;
	bool muted = false;
	bool can_enter_own = false;
	bool am_filter = false; // R50, display only
};

// Immutable once published.
struct Snapshot {
	uint64_t rev = 0;
	std::vector<RowView> rows;
	std::string device_name, device_id;
	bool conflict = false;
	std::string conflict_source;
	bool unrouted_unheard = false; // R53
};

// What the registry knows about one source. It never holds the source itself,
// only the tap (which owns its twin) and what the last pass found.
struct Entry {
	std::shared_ptr<Tap> tap;
	jbm::SourceSettings settings;
	jbm::RowState row = jbm::RowState::Hidden;
	bool attach_failed = false; // the failed attach was logged; cleared by a success
	std::string name, type_id;
	float shown_db = 0;
	bool can_enter_own = false;
	bool am_filter = false;
	bool conflict = false;           // the conflict as the last pass saw it
	uint64_t monitoring_signals = 0; // audio_monitoring signals so far; a pass posted by an earlier one is skipped
	uintptr_t hooked = 0;            // the object the audio_monitoring handler is on, until its destroy
};

class Controller {
public:
	// on_changed: the snapshot changed (T-UI). on_dirty: a setting was written and the collection needs saving (T-UI).
	// Starts suspended; resume() comes with the end of loading.
	Controller(Dispatcher &ui, std::function<void()> on_changed, std::function<void()> on_dirty);
	~Controller();

	Controller(const Controller &) = delete;
	Controller &operator=(const Controller &) = delete;

	// T-UI.
	void resume();
	void suspend();
	void shutdown();
	void reconcile_all();
	void reconcile(const std::string &uuid);
	// reason is what the state-change log says caused it ("ui", or "bench" from the test interface).
	jbm::ActionPlan user_action(const std::string &uuid, const jbm::UserAction &, const char *reason = "ui");
	void resync();
	// T-UI. Hold every tap's forwarding off while a self-test plays or the monitoring device moves; holds nest, and
	// the last release brings forwarding back with a pass.
	void hold_taps();
	void release_taps();

	// Any thread, from "audio_monitoring" and "source_remove": stops forwarding for the tap that is for this
	// source. Takes only the registry mutex and calls no libobs function.
	void yield_now(obs_source_t *);
	// Libobs's destruction thread, from "source_destroy" only: takes the tap out of the registry when it is for
	// this source and detaches it there.
	void source_gone(obs_source_t *);

	// Any thread.
	std::shared_ptr<const Snapshot> snapshot() const;
	// Any thread. How many entries still hold a tap; unload expects 0 after shutdown().
	size_t tap_count() const;

	// T-UI. For the code that starts and stops it and feeds its trigger.
	ConflictWatch &conflict_watch() { return conflict_; }

private:
	struct Gathered;

	static void audio_monitoring_cb(void *, calldata_t *);
	void on_audio_monitoring(obs_source_t *, jbm::CoreMon core);

	// core: OBS's monitoring of the source as a signal reported it, in place of what the source says now.
	void reconcile_one(const std::string &uuid, const char *reason,
			   std::optional<jbm::CoreMon> core = std::nullopt);
	void hook_monitoring(const std::string &uuid, obs_source_t *src);
	Gathered gather(obs_source_t *src, const std::string &uuid) const;
	void apply_decision(const std::string &uuid, obs_source_t *src, std::shared_ptr<Tap> &tap,
			    const jbm::Decision &d);
	void retire(const std::string &uuid, obs_source_t *src, const char *reason);
	void publish();
	void log_stats();

	std::shared_ptr<Tap> tap_of(const std::string &uuid) const;
	std::vector<std::pair<std::string, std::shared_ptr<Tap>>> taps_with_uuid() const;
	std::shared_ptr<Tap> take_tap(const std::string &uuid, const std::shared_ptr<Tap> &only_if);

	Dispatcher &ui_;
	std::function<void()> on_changed_;
	std::function<void()> on_dirty_;
	ConflictWatch conflict_;

	mutable std::mutex mutex_; // registry: the map and the tap pointers in it; no libobs call under it
	std::map<std::string, Entry> entries_;

	mutable std::mutex snap_mutex_; // guards only snapshot_
	std::shared_ptr<const Snapshot> snapshot_;

	// T-UI only.
	bool suspended_ = true;
	bool resync_hold_ = false;
	int hold_count_ = 0;
	uint64_t last_stats_ns_ = 0;
};
