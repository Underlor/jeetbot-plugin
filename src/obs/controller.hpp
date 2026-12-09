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

#include "core/routing.hpp"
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

// The routing line of the dock (R56-R66) and what its buttons need.
struct RoutingView {
	jbm::RoutingLine line = jbm::RoutingLine::Clean;
	jbm::OutputKind blocked_by =
		jbm::OutputKind::None; // an active audio output: Check and Enable wait for it (R57)
	bool can_route = false;        // "Enable" has a device to try (R61)
	bool routed = false;           // the undo record counts: the dock's menu offers "Undo" (R64)
	bool ask_answer = false;       // asking: [Yes] [No] rather than [Play] (R63)
	bool ask_playing = false;      // asking: the chime plays now; [Yes] and [No] wait for its end
	uint64_t ask_deadline_ns = 0;  // asking: when no answer counts as no (os_gettime_ns)
	std::string ask_device;        // asking: the device the question is about
	std::string route_device;      // routed or missing: the device monitoring was moved to
	std::string noisy_input;       // noisy: the input too loud to check (R59)
	std::string untested_input;    // unchecked: an input the last check could not hear, with why (R59)
	bool untested_filter = false;  // its filters stood in the way; otherwise its sound came at the wrong time
	std::string undo_device;       // undo_failed: the device OBS did not take (R64)
	bool stock_note = false;       // routed while sources use OBS's own monitoring (R65)
};
bool operator==(const RoutingView &a, const RoutingView &b);

// What the routing line is built from, besides the controller's own pass.
struct RoutingInputs {
	bool leak_live = false;
	bool any_own = false; // a source is armed in OWN
};

// Immutable once published.
struct Snapshot {
	uint64_t rev = 0;
	std::vector<RowView> rows;
	std::string device_name, device_id;
	bool conflict = false;
	std::string conflict_source;
	bool unrouted_unheard = false; // R53
	RoutingView routing;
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
	// T-UI. Where the routing line comes from; called on every publish, so it must be cheap.
	void set_routing(std::function<RoutingView(const RoutingInputs &)> fn) { routing_ = std::move(fn); }
	// T-UI. Publishes a new snapshot when something the routing line shows changed.
	void refresh() { publish(); }
	// Any thread. The loudest sample the source's tap passed on since the last call, before the level for me; 0 when
	// it has no tap or forwarded nothing. Takes the registry mutex only.
	float take_peak(const std::string &uuid) const;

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
	// The one hold for resync, a check and a move of monitoring: passes store forwarding off meanwhile.
	bool held() const { return resync_hold_ || hold_count_ > 0; }

	std::shared_ptr<Tap> tap_of(const std::string &uuid) const;
	std::vector<std::pair<std::string, std::shared_ptr<Tap>>> taps_with_uuid() const;
	std::shared_ptr<Tap> take_tap(const std::string &uuid, const std::shared_ptr<Tap> &only_if);

	Dispatcher &ui_;
	std::function<void()> on_changed_;
	std::function<void()> on_dirty_;
	std::function<RoutingView(const RoutingInputs &)> routing_;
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
