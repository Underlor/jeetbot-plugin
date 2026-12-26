#include "obs/controller.hpp"

#include <obs.h>
#include <util/platform.h>

#include <algorithm>
#include <cstring>
#include <set>

#include "core/gain.hpp"
#include "obs/bench_hooks.hpp"
#include "obs/handler_gate.hpp"
#include "obs/settings_io.hpp"
#include "shared/log.hpp"
#include "shared/mon_api.hpp"

namespace {

constexpr int kResyncHoldMs = 500;
constexpr uint64_t kStatsPeriodNs = 60ull * 1000000000ull;

// The controller the "audio_monitoring" handlers run against.
HandlerGate<Controller> &handler_gate()
{
	static HandlerGate<Controller> g;
	return g;
}

// One strong reference for the length of a scope, and no longer.
class SourceRef {
public:
	explicit SourceRef(const std::string &uuid) : src_(obs_get_source_by_uuid(uuid.c_str())) {}
	~SourceRef() { obs_source_release(src_); }
	SourceRef(const SourceRef &) = delete;
	SourceRef &operator=(const SourceRef &) = delete;
	obs_source_t *get() const { return src_; }

private:
	obs_source_t *src_;
};

const char *row_name(jbm::RowState r)
{
	switch (r) {
	case jbm::RowState::Hidden:
		return "hidden";
	case jbm::RowState::NeedsSetup:
		return "needs_setup";
	case jbm::RowState::Off:
		return "off";
	case jbm::RowState::Stock:
		return "stock";
	case jbm::RowState::StockOnly:
		return "stock_only";
	case jbm::RowState::Own:
		return "own";
	case jbm::RowState::OwnMuted:
		return "own_muted";
	case jbm::RowState::OwnBlocked:
		return "own_blocked";
	}
	return "?";
}

// A public input source with audio, which is all the plugin ever looks at.
bool is_input_with_audio(const obs_source_t *src)
{
	return obs_source_get_type(src) == OBS_SOURCE_TYPE_INPUT &&
	       (obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO);
}

bool has_audio_monitor_filter(obs_source_t *src)
{
	bool found = false;
	obs_source_enum_filters(
		src,
		[](obs_source_t *, obs_source_t *filter, void *param) {
			const char *id = obs_source_get_id(filter);
			if (id && std::strcmp(id, "audio_monitor") == 0)
				*static_cast<bool *>(param) = true;
		},
		&found);
	return found;
}

bool mixer_hidden(obs_source_t *src)
{
	obs_data_t *priv = obs_source_get_private_settings(src);
	const bool hidden = priv && obs_data_get_bool(priv, "mixer_hidden");
	obs_data_release(priv);
	return hidden;
}

void log_state(const std::string &name, const std::string &type_id, jbm::RowState from, jbm::RowState to, float db,
	       const char *reason)
{
	jb_log(LOG_INFO, "source \"%s\" (%s): %s → %s db=%s reason=%s", name.c_str(), type_id.c_str(), row_name(from),
	       row_name(to), jbm::format_db(db).c_str(), reason);
}

bool same_rows(const std::vector<RowView> &a, const std::vector<RowView> &b)
{
	if (a.size() != b.size())
		return false;
	for (size_t i = 0; i < a.size(); i++) {
		const RowView &x = a[i], &y = b[i];
		if (x.uuid != y.uuid || x.name != y.name || x.row != y.row || x.shown_db != y.shown_db ||
		    x.muted != y.muted || x.can_enter_own != y.can_enter_own || x.am_filter != y.am_filter)
			return false;
	}
	return true;
}

bool same_content(const Snapshot &a, const Snapshot &b)
{
	return a.routing == b.routing && a.conflict == b.conflict && a.conflict_source == b.conflict_source &&
	       a.unrouted_unheard == b.unrouted_unheard && a.device_name == b.device_name &&
	       a.device_id == b.device_id && same_rows(a.rows, b.rows);
}

} // namespace

bool operator==(const RoutingView &a, const RoutingView &b)
{
	return a.line == b.line && a.blocked_by == b.blocked_by && a.can_route == b.can_route && a.routed == b.routed &&
	       a.ask_answer == b.ask_answer && a.ask_playing == b.ask_playing &&
	       a.ask_deadline_ns == b.ask_deadline_ns && a.ask_device == b.ask_device &&
	       a.route_device == b.route_device && a.noisy_input == b.noisy_input && a.stock_note == b.stock_note &&
	       a.undo_device == b.undo_device && a.untested_input == b.untested_input &&
	       a.untested_filter == b.untested_filter;
}

struct Controller::Gathered {
	jbm::SourceFacts facts;
	bool am_filter = false;
	std::string name, type_id;
};

Controller::Controller(Dispatcher &ui, std::function<void()> on_changed, std::function<void()> on_dirty)
	: ui_(ui),
	  on_changed_(std::move(on_changed)),
	  on_dirty_(std::move(on_dirty)),
	  snapshot_(std::make_shared<const Snapshot>())
{
	handler_gate().open(this);
}

Controller::~Controller()
{
	handler_gate().close();
}

void Controller::audio_monitoring_cb(void *, calldata_t *cd)
{
	obs_source_t *src = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!src)
		return;
	const jbm::CoreMon core = mon_api_signal_value(cd);
	handler_gate().run([src, core](Controller &c) { c.on_audio_monitoring(src, core); });
}

void Controller::on_audio_monitoring(obs_source_t *src, jbm::CoreMon core)
{
	// Stop forwarding inside the signal, before OBS's own monitor exists; the posted pass decides again.
	yield_now(src);
	const char *uuid_c = obs_source_get_uuid(src);
	if (!uuid_c)
		return;
	const std::string uuid = uuid_c;
	uint64_t seq = 0;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		auto it = entries_.find(uuid);
		if (it != entries_.end())
			seq = ++it->second.monitoring_signals;
	}
	// libobs stores the new value only after the signal, so the pass can run before it does: it takes the value
	// from the signal. Only the pass of the last signal runs: the values before it no longer hold, and on and
	// off again leaves the source as it was (R6).
	ui_.post([this, uuid, core, seq] {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			auto it = entries_.find(uuid);
			if (it != entries_.end() && it->second.monitoring_signals != seq)
				return; // a later signal has posted its own pass
		}
		reconcile_one(uuid, "obs", core);
		publish();
	});
}

std::shared_ptr<Tap> Controller::tap_of(const std::string &uuid) const
{
	std::lock_guard<std::mutex> lock(mutex_);
	auto it = entries_.find(uuid);
	return it == entries_.end() ? nullptr : it->second.tap;
}

float Controller::take_peak(const std::string &uuid) const
{
	const std::shared_ptr<Tap> tap = tap_of(uuid);
	return tap ? tap->take_peak() : 0.0f;
}

std::vector<std::pair<std::string, std::shared_ptr<Tap>>> Controller::taps_with_uuid() const
{
	std::vector<std::pair<std::string, std::shared_ptr<Tap>>> out;
	std::lock_guard<std::mutex> lock(mutex_);
	for (const auto &kv : entries_)
		if (kv.second.tap)
			out.emplace_back(kv.first, kv.second.tap);
	return out;
}

// Takes the tap out of the entry, but only the one the caller looked at.
std::shared_ptr<Tap> Controller::take_tap(const std::string &uuid, const std::shared_ptr<Tap> &only_if)
{
	std::lock_guard<std::mutex> lock(mutex_);
	auto it = entries_.find(uuid);
	if (it == entries_.end() || it->second.tap != only_if)
		return nullptr;
	return std::move(it->second.tap);
}

Controller::Gathered Controller::gather(obs_source_t *src, const std::string &uuid) const
{
	Gathered g;
	const char *name = obs_source_get_name(src);
	const char *id = obs_source_get_id(src);
	g.name = name ? name : "";
	g.type_id = id ? id : "";

	jbm::SourceFacts &f = g.facts;
	f.is_audio_input = is_input_with_audio(src) && !obs_source_removed(src);
	f.audio_active = obs_source_audio_active(src);
	f.feedback_capture = conflict_.is_feedback_capture(uuid);
	f.browser_unrouted = g.type_id == "browser_source" && !f.audio_active;
	f.mixer_hidden = mixer_hidden(src);
	f.conflict = conflict_.active();
	f.core = mon_api_get(src);
	f.s = settings_read(src);
	f.fader_db = jbm::mul_to_db(obs_source_get_volume(src));
	g.am_filter = has_audio_monitor_filter(src);
	return g;
}

// Moves the tap out of the registry, drops the entry and detaches outside the mutex.
void Controller::retire(const std::string &uuid, obs_source_t *src, const char *reason)
{
	std::shared_ptr<Tap> tap;
	Entry old;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		auto it = entries_.find(uuid);
		if (it == entries_.end())
			return;
		old = it->second;
		tap = std::move(it->second.tap);
		entries_.erase(it);
	}
	if (tap)
		tap->detach(src);
	if (old.row != jbm::RowState::Hidden)
		log_state(old.name, old.type_id, old.row, jbm::RowState::Hidden, old.shown_db, reason);
}

// Makes the tap match the decision: attach or detach by difference, then the level.
void Controller::apply_decision(const std::string &uuid, obs_source_t *src, std::shared_ptr<Tap> &tap,
				const jbm::Decision &d)
{
	bool failed_before;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		failed_before = entries_[uuid].attach_failed;
	}
	bool failed = failed_before;

	if (d.attach && !tap) {
		tap = Tap::attach(src, d.twin_mul);
		if (tap) {
			failed = false;
			std::lock_guard<std::mutex> lock(mutex_);
			entries_[uuid].tap = tap;
		} else if (!failed) {
			const char *name = obs_source_get_name(src);
			jb_log(LOG_ERROR, "no twin for \"%s\"; trying again on later passes", name ? name : "");
			failed = true;
		}
	} else if (!d.attach) {
		failed = false;
		if (tap) {
			take_tap(uuid, tap);
			tap->detach(src);
			tap.reset();
		}
	}
	if (failed != failed_before) {
		std::lock_guard<std::mutex> lock(mutex_);
		entries_[uuid].attach_failed = failed;
	}
	if (tap)
		tap->set_gain(d.twin_mul); // the tap skips a level it already has
}

void Controller::reconcile_one(const std::string &uuid, const char *reason, std::optional<jbm::CoreMon> core)
{
	if (suspended_)
		return;

	SourceRef ref(uuid);
	obs_source_t *src = ref.get();
	if (!src) {
		// Nothing to look at. A tap stays for the destroy signal that is on its way.
		std::lock_guard<std::mutex> lock(mutex_);
		auto it = entries_.find(uuid);
		if (it != entries_.end() && !it->second.tap)
			entries_.erase(it);
		return;
	}

	// A tap made for another object than the one answering to this uuid now (R54).
	std::shared_ptr<Tap> tap = tap_of(uuid);
	if (tap && !tap->is_for(src)) {
		take_tap(uuid, tap);
		tap->detach(nullptr);
		tap.reset();
	}

	const bool trackable = is_input_with_audio(src) && !obs_source_removed(src); // no libobs call under mutex_
	bool exists, fresh = false;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		exists = entries_.count(uuid) != 0;
		if (!exists && trackable) {
			entries_[uuid];
			exists = fresh = true;
		}
	}
	if (!exists)
		return;
	// Before anything below can attach: an entry can outlive its object, and a new object can come back under
	// the same uuid (undo, a renamed collection).
	hook_monitoring(uuid, src);

	if (obs_source_removed(src)) {
		retire(uuid, src, reason);
		return;
	}

	Gathered g = gather(src, uuid);
	if (core)
		g.facts.core = *core;
	jbm::Decision d = jbm::decide(g.facts);
	if (d.write_mode_off) { // R22
		g.facts.s.mode = jbm::Mode::Off;
		settings_write(src, g.facts.s);
		on_dirty_();
	}
	bench_pause("reconcile_apply");

	apply_decision(uuid, src, tap, d);
	// Stored on every pass, whatever the row did and whatever was stored before.
	if (tap)
		tap->set_forward(d.forward && !held());

	jbm::RowState old_row;
	bool old_conflict;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		Entry &e = entries_[uuid];
		old_row = e.row;
		old_conflict = e.conflict;
		e.settings = g.facts.s;
		e.row = d.row;
		e.name = g.name;
		e.type_id = g.type_id;
		e.shown_db = d.shown_db;
		e.can_enter_own = d.can_enter_own;
		e.am_filter = g.am_filter;
		e.conflict = g.facts.conflict;
	}
	if (old_row != d.row) {
		const char *why = reason;
		if (fresh)
			why = "load";
		else if (std::strcmp(reason, "obs") == 0 && old_conflict != g.facts.conflict)
			why = "conflict";
		log_state(g.name, g.type_id, old_row, d.row, d.shown_db, why);
	}
}

// Connects the "audio_monitoring" handler once per object, not on every pass: the connect takes the signal's lock,
// which another handler of that signal can hold while it waits for this thread. The object is known by its
// address, which source_gone forgets before libobs frees the object.
void Controller::hook_monitoring(const std::string &uuid, obs_source_t *src)
{
	const uintptr_t object = reinterpret_cast<uintptr_t>(src);
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (entries_[uuid].hooked == object)
			return;
	}
	signal_handler_connect(obs_source_get_signal_handler(src), "audio_monitoring", &Controller::audio_monitoring_cb,
			       nullptr);
	std::lock_guard<std::mutex> lock(mutex_);
	entries_[uuid].hooked = object;
}

void Controller::reconcile(const std::string &uuid)
{
	reconcile_one(uuid, "obs");
	publish();
}

void Controller::reconcile_all()
{
	if (suspended_)
		return;

	std::vector<std::string> uuids;
	obs_enum_sources(
		[](void *param, obs_source_t *src) {
			if (is_input_with_audio(src))
				if (const char *uuid = obs_source_get_uuid(src))
					static_cast<std::vector<std::string> *>(param)->push_back(uuid);
			return true;
		},
		&uuids);
	conflict_.rescan();

	for (const std::string &uuid : uuids)
		reconcile_one(uuid, "obs");

	// Entries the enumeration did not show: a removed source that someone keeps alive keeps its tap
	// until the pass that finds it removed; the others go.
	const std::set<std::string> seen(uuids.begin(), uuids.end());
	std::vector<std::string> unseen_with_tap;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		for (auto it = entries_.begin(); it != entries_.end();) {
			if (seen.count(it->first)) {
				++it;
			} else if (it->second.tap) {
				unseen_with_tap.push_back(it->first);
				++it;
			} else {
				it = entries_.erase(it);
			}
		}
	}
	for (const std::string &uuid : unseen_with_tap)
		reconcile_one(uuid, "obs");

	publish();

	const uint64_t now = os_gettime_ns();
	if (now - last_stats_ns_ >= kStatsPeriodNs) {
		last_stats_ns_ = now;
		log_stats();
	}
}

void Controller::publish()
{
	const char *dev_name = nullptr;
	const char *dev_id = nullptr;
	obs_get_audio_monitoring_device(&dev_name, &dev_id);

	auto next = std::make_shared<Snapshot>();
	next->device_name = dev_name ? dev_name : "";
	next->device_id = dev_id ? dev_id : "";
	next->conflict = !suspended_ && conflict_.active();
	next->conflict_source = next->conflict ? conflict_.source_name() : "";
	bool needs_setup = false;
	if (!suspended_) {
		std::lock_guard<std::mutex> lock(mutex_);
		for (const auto &kv : entries_) {
			const Entry &e = kv.second;
			if (e.row == jbm::RowState::Hidden)
				continue;
			needs_setup = needs_setup || e.row == jbm::RowState::NeedsSetup;
			RowView v;
			v.uuid = kv.first;
			v.name = e.name;
			v.row = e.row;
			v.shown_db = e.shown_db;
			v.muted = e.settings.muted;
			v.can_enter_own = e.can_enter_own;
			v.am_filter = e.am_filter;
			next->rows.push_back(std::move(v));
		}
	}
	std::sort(next->rows.begin(), next->rows.end(), [](const RowView &a, const RowView &b) {
		return a.name != b.name ? a.name < b.name : a.uuid < b.uuid;
	});
	next->unrouted_unheard = needs_setup && !conflict_.any_capture_live(); // R53
	// The routing line reads the frontend's outputs, which exist only once OBS has loaded; while suspended (before
	// that, and over a collection change) the band keeps the line it had.
	if (routing_ && suspended_) {
		std::lock_guard<std::mutex> lock(snap_mutex_);
		next->routing = snapshot_->routing;
	} else if (routing_) {
		RoutingInputs in;
		in.leak_live = next->conflict;
		bool any_stock = false;
		for (const RowView &r : next->rows) {
			in.any_own = in.any_own || r.row == jbm::RowState::Own || r.row == jbm::RowState::OwnMuted ||
				     r.row == jbm::RowState::OwnBlocked;
			any_stock = any_stock || r.row == jbm::RowState::Stock || r.row == jbm::RowState::StockOnly;
		}
		next->routing = routing_(in);
		next->routing.stock_note = next->routing.line == jbm::RoutingLine::Routed && any_stock; // R65
	}

	{
		std::lock_guard<std::mutex> lock(snap_mutex_);
		if (same_content(*snapshot_, *next))
			return;
		next->rev = snapshot_->rev + 1;
		snapshot_ = std::move(next);
	}
	if (on_changed_)
		on_changed_();
}

std::shared_ptr<const Snapshot> Controller::snapshot() const
{
	std::lock_guard<std::mutex> lock(snap_mutex_);
	return snapshot_;
}

size_t Controller::tap_count() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	size_t n = 0;
	for (const auto &kv : entries_)
		if (kv.second.tap)
			n++;
	return n;
}

jbm::ActionPlan Controller::user_action(const std::string &uuid, const jbm::UserAction &action, const char *reason)
{
	jbm::ActionPlan refused;
	if (suspended_) {
		refused.error = "suspended";
		return refused;
	}

	SourceRef ref(uuid);
	obs_source_t *src = ref.get();
	if (!src) {
		refused.error = "not_listed";
		return refused;
	}

	const jbm::ActionPlan plan = jbm::plan_action(gather(src, uuid).facts, action);
	if (!plan.ok)
		return plan;

	if (plan.write_settings) {
		settings_write(src, plan.s);
		on_dirty_();
	}
	if (plan.detach_first)
		reconcile_one(uuid, reason);
	if (plan.set_core_monitoring) {
		mon_api_set_user(src, *plan.set_core_monitoring); // no mutex held; its signal handler takes one
		on_dirty_(); // OBS does not save a monitoring change by itself (R24)
	}
	reconcile_one(uuid, reason);
	publish();
	return plan;
}

void Controller::resume()
{
	suspended_ = false;
}

void Controller::suspend()
{
	suspended_ = true;
	resync_hold_ = false;

	// Every tap whose source can still be reached. One that cannot is already being destroyed and its
	// destroy signal takes the tap.
	for (auto &kv : taps_with_uuid()) {
		SourceRef ref(kv.first);
		if (!ref.get())
			continue;
		const std::shared_ptr<Tap> &tap = kv.second;
		take_tap(kv.first, tap);
		tap->detach(tap->is_for(ref.get()) ? ref.get() : nullptr);
	}
	{
		std::lock_guard<std::mutex> lock(mutex_);
		for (auto it = entries_.begin(); it != entries_.end();)
			it = it->second.tap ? std::next(it) : entries_.erase(it);
	}
	publish();
}

void Controller::shutdown()
{
	suspend();
	// Nothing resumes after this. From here on an audio_monitoring handler does nothing, so none posts to the
	// dispatcher, which unload destroys before the controller.
	handler_gate().close();
}

void Controller::resync()
{
	if (suspended_)
		return;

	std::vector<std::shared_ptr<Tap>> taps;
	for (auto &kv : taps_with_uuid())
		taps.push_back(std::move(kv.second));
	bench_pause("resync");

	// A tap torn down meanwhile makes both calls no-ops.
	const uint64_t t0 = os_gettime_ns();
	for (const std::shared_ptr<Tap> &tap : taps) {
		tap->set_forward(false);
		tap->restart_monitor();
	}
	jb_log(LOG_INFO, "resync: %zu twins in %llu ms", taps.size(),
	       static_cast<unsigned long long>((os_gettime_ns() - t0) / 1000000ull));

#ifdef _WIN32
	// WASAPI opens the device synchronously: nothing to wait for.
	reconcile_all();
#else
	// PulseAudio starts the new stream asynchronously. Passes that run inside the hold store false; the
	// pass that ends it, from the timer's own handler, brings forwarding back.
	resync_hold_ = true;
	ui_.post_after(kResyncHoldMs, [this] {
		resync_hold_ = false;
		reconcile_all();
	});
#endif
}

void Controller::hold_taps()
{
	if (hold_count_++ > 0)
		return;
	for (auto &kv : taps_with_uuid())
		kv.second->set_forward(false);
}

void Controller::release_taps()
{
	if (hold_count_ == 0 || --hold_count_ > 0)
		return;
	reconcile_all();
}

void Controller::yield_now(obs_source_t *src)
{
	// Matches by address over the few entries there are: no uuid lookup, so no libobs call at all.
	std::lock_guard<std::mutex> lock(mutex_);
	for (auto &kv : entries_)
		if (kv.second.tap && kv.second.tap->is_for(src))
			kv.second.tap->set_forward(false); // one atomic store
}

void Controller::source_gone(obs_source_t *src)
{
	const char *uuid_c = obs_source_get_uuid(src);
	if (!uuid_c)
		return;
	const std::string uuid = uuid_c;

	std::shared_ptr<Tap> tap;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		auto it = entries_.find(uuid);
		if (it != entries_.end()) {
			// libobs frees the object after this signal, and a new one can get its address.
			if (it->second.hooked == reinterpret_cast<uintptr_t>(src))
				it->second.hooked = 0;
			if (it->second.tap && it->second.tap->is_for(src))
				tap = std::move(it->second.tap);
		}
	}
	if (tap) {
		bench_pause("destroy_detach");
		tap->detach(src);
	}
	ui_.post([this, uuid] { reconcile(uuid); });
}

void Controller::log_stats()
{
	std::vector<std::pair<std::string, std::shared_ptr<Tap>>> taps;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		for (const auto &kv : entries_)
			if (kv.second.tap)
				taps.emplace_back(kv.second.name, kv.second.tap);
	}
	for (const auto &kv : taps) {
		const TapStats s = kv.second->take_stats();
		if (!s.forwarded) // a line per playing source: one muted for me or blocked writes none
			continue;
		jb_log(LOG_INFO, "stats \"%s\": fwd=%llu skip=%llu trim=%llu max_cb_ms=%.2f max_gap_ms=%.1f",
		       kv.first.c_str(), static_cast<unsigned long long>(s.forwarded),
		       static_cast<unsigned long long>(s.skipped), static_cast<unsigned long long>(s.trimmed),
		       double(s.max_cb_ns) / 1e6, double(s.max_gap_ns) / 1e6);
	}
}
