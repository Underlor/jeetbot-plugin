/*
Jeetbot plugin for OBS Studio
Copyright (C) 2026 Underlor

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#include "obs/router.hpp"

#include <util/config-file.h>
#include <util/platform.h>

#include "obs/config.hpp"
#include "obs/conflict_watch.hpp"
#include "obs/default_device.hpp"
#include "obs/log.hpp"
#include "obs/outputs.hpp"

namespace {

constexpr uint64_t kTickNs = 2000000000ull;
constexpr uint64_t kSettleNs =
	3000000000ull; // after loading, before the inputs count as the setup the hint compares to

const char *output_text(jbm::OutputKind k)
{
	switch (k) {
	case jbm::OutputKind::Stream:
		return "stream";
	case jbm::OutputKind::Recording:
		return "recording";
	case jbm::OutputKind::ReplayBuffer:
		return "replay_buffer";
	case jbm::OutputKind::Other:
		return "output";
	case jbm::OutputKind::None:
		break;
	}
	return "";
}

const char *why_text(jbm::Candidate::Why w)
{
	switch (w) {
	case jbm::Candidate::Ears:
		return "ears";
	case jbm::Candidate::Communications:
		return "comms";
	case jbm::Candidate::SameProduct:
		return "same-product";
	}
	return "?";
}

struct Monitoring {
	std::string name, id;
};

Monitoring monitoring()
{
	const char *name = nullptr;
	const char *id = nullptr;
	obs_get_audio_monitoring_device(&name, &id);
	return {name ? name : "", id ? id : ""};
}

std::string profile_string(config_t *profile, const char *section, const char *key)
{
	const char *v = profile ? config_get_string(profile, section, key) : nullptr;
	return v ? v : "";
}

void apply_ops(config_t *profile, const std::vector<jbm::ConfigOp> &ops)
{
	for (const jbm::ConfigOp &op : ops) {
		if (op.kind == jbm::ConfigOp::Set)
			config_set_string(profile, op.section.c_str(), op.key.c_str(), op.value.c_str());
		else
			config_remove_value(profile, op.section.c_str(), op.key.c_str());
	}
}

bool save(config_t *profile)
{
	const bool ok = config_save_safe(profile, "tmp", nullptr) == CONFIG_SUCCESS;
	if (!ok)
		jb_log(LOG_WARNING, "route: could not save the profile");
	return ok;
}

} // namespace

Router::Router(Dispatcher &ui, Controller &controller)
	: ui_(ui),
	  controller_(controller),
	  test_(ui, [this](bool on) {
		  if (on)
			  controller_.hold_taps();
		  else
			  controller_.release_taps();
	  })
{
}

Router::~Router()
{
	stop();
}

void Router::start()
{
	if (started_)
		return;
	started_ = true;
	results_ = jbm::ResultStore::from_list(config_load().results);
	controller_.conflict_watch().set_results(results_);
	controller_.set_routing([this](const RoutingInputs &in) { return view(in); });
	obs_frontend_add_event_callback(frontend_cb, this);
}

void Router::stop()
{
	if (!started_)
		return;
	started_ = false;
	obs_frontend_remove_event_callback(frontend_cb, this);
	abort("unload");
	controller_.set_routing(nullptr);
}

void Router::frontend_cb(enum obs_frontend_event event, void *self)
{
	static_cast<Router *>(self)->on_frontend_event(event);
}

void Router::on_frontend_event(enum obs_frontend_event event)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		read_record();
		loaded_ns_ = os_gettime_ns();
		baseline_taken_ = false;
		// R60: a mixer's own routing can change while OBS is closed, unseen by any key
		for (const jbm::Endpoint &e : monitoring_endpoints())
			started_with_mixer_ = started_with_mixer_ || jbm::is_virtual_endpoint(e.name);
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		read_record();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		loaded_ns_ = os_gettime_ns();
		baseline_taken_ = false;
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
	case OBS_FRONTEND_EVENT_RECORDING_STARTED:
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED:
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
		controller_.refresh(); // R57, R60: the buttons wait for the outputs, the hint waits for them to stop
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGING:
		abort("profile change");
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		abort("collection change");
		break;
	case OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN:
	case OBS_FRONTEND_EVENT_EXIT:
		abort("exit");
		break;
	default:
		break;
	}
}

// R56, R57: only the two buttons start a test, and only while no audio output is active.
std::string Router::refusal(jbm::CheckEvent event, const char *what)
{
	const AudioOutputs o = active_audio_outputs();
	jbm::CheckFacts f;
	f.event = event;
	f.streaming = o.streaming;
	f.recording = o.recording;
	f.replay_buffer = o.replay_buffer;
	f.other_output = o.other;
	f.test_running = test_.running() || step_ != Step::Idle;
	const jbm::CheckRequest r = jbm::check_request(f);
	if (r.kind == jbm::CheckRequest::Run)
		return "";
	if (r.kind == jbm::CheckRequest::Nothing)
		return "running";
	jb_log(LOG_INFO, "%s: blocked by %s", what, output_text(r.output));
	return output_text(r.output);
}

std::string Router::check()
{
	std::string why = refusal(jbm::CheckEvent::CheckClicked, "check");
	if (!why.empty())
		return why;
	recheck_ = false;
	set_step(Step::Checking);
	if (!test_.start({"button", {}}, [this](const CheckOutcome &o) {
		    store(o);
		    if (o.verdict != CheckVerdict::Aborted && o.verdict != CheckVerdict::Untestable)
			    take_baseline();
		    set_step(Step::Idle);
	    })) {
		set_step(Step::Idle);
		return "running";
	}
	return "";
}

// A valid run's results replace the stored ones of the same keys (R60).
void Router::store(const CheckOutcome &o)
{
	if (o.verdict == CheckVerdict::Aborted || o.verdict == CheckVerdict::Untestable)
		return;
	checked_since_start_ = true;
	if (o.inputs.empty())
		return;
	for (const TestedInput &in : o.inputs)
		results_.put({o.mon, in.key, in.r.cls});
	ModuleConfig cfg = config_load();
	cfg.results = results_.to_list();
	config_save(cfg);
	// R14, R31, R58: the leak set follows the results at the next pass
	controller_.conflict_watch().set_results(results_);
	ui_.post_reconcile_all();
}

std::string Router::route()
{
	std::string why = refusal(jbm::CheckEvent::EnableClicked, "route");
	if (!why.empty())
		return why;
	recheck_ = false;

	const Monitoring mon = monitoring();
	const std::string def = mon.id == "default" ? default_render_device_id() : "";
	jbm::EarsPlan ears = jbm::plan_ears(monitoring_endpoints(), mon.id, def); // R69
	SelfTest::Request req;
	req.reason = "route";
	req.ears = std::move(ears.probe);

	jb_log(LOG_INFO, "route: start at \"%s\" id=%s, %zu ears probes", mon.name.c_str(), mon.id.c_str(),
	       req.ears.size());
	for (const jbm::Endpoint &e : ears.skipped)
		jb_log(LOG_INFO, "route: no ears probe for \"%s\" id=%s (over %zu)", e.name.c_str(), e.id.c_str(),
		       jbm::kMaxEarsProbes);
	// Held from here to the end: the first test's own hold ends before the first move.
	controller_.hold_taps();
	holding_ = true;
	route_checked_ = false;
	set_step(Step::Testing);
	if (!test_.start(req, [this](const CheckOutcome &o) { on_first(o); })) {
		end("refused");
		return "running";
	}
	return "";
}

void Router::on_first(const CheckOutcome &o)
{
	if (o.verdict == CheckVerdict::Aborted || o.verdict == CheckVerdict::Untestable) {
		end(verdict_name(o.verdict));
		return;
	}
	store(o);
	route_checked_ = true;
	if (o.verdict != CheckVerdict::Leak) { // nothing hears the device now: nothing to move
		end(verdict_name(o.verdict));
		return;
	}

	const Monitoring mon = monitoring();
	config_t *profile = obs_frontend_get_profile_config();
	snapshot_.name = mon.name;
	snapshot_.id = mon.id;
	snapshot_.had_name = profile && config_has_user_value(profile, jbm::kAudioSection, jbm::kMonNameKey);
	snapshot_.had_id = profile && config_has_user_value(profile, jbm::kAudioSection, jbm::kMonIdKey);

	jbm::RouteFacts f;
	f.endpoints = monitoring_endpoints();
	f.mon_id = mon.id;
	f.default_id = default_render_device_id();
	f.comms_default_id = default_comms_device_id();
	for (const TestedInput &in : o.inputs)
		if (!in.key.device_or_window.empty())
			f.capture_ids.push_back(endpoint_of_capture_id(in.key.device_or_window));
	for (const EarsResult &e : o.ears)
		if (e.r.cls == jbm::InputClass::Hears)
			f.ears.push_back({e.endpoint.id, e.r.gain_db});
	candidates_ = jbm::rank_candidates(f);
	next_ = 0;
	jb_log(LOG_INFO, "route: %zu candidates", candidates_.size());
	if (candidates_.empty()) {
		log_not_candidates(f, o.ears);
		end("no_candidate");
		return;
	}
	if (!profile) {
		end("no_profile");
		return;
	}
	next_candidate();
}

// So that a field log says why "Enable" found nothing to try: one line per listed endpoint.
void Router::log_not_candidates(const jbm::RouteFacts &f, const std::vector<EarsResult> &ears)
{
	for (const jbm::Endpoint &e : f.endpoints) {
		const char *why = jbm::excluded_reason(f, e);
		const EarsResult *heard = nullptr;
		for (const EarsResult &r : ears)
			if (r.endpoint.id == e.id)
				heard = &r;
		if (why)
			jb_log(LOG_INFO, "route: not \"%s\" id=%s -> %s", e.name.c_str(), e.id.c_str(), why);
		else if (heard)
			jb_log(LOG_INFO, "route: not \"%s\" id=%s -> ears-%s gain=%.1f virtual=%d", e.name.c_str(),
			       e.id.c_str(), heard->r.cls == jbm::InputClass::Hears ? "weak" : "no",
			       double(heard->r.gain_db), jbm::is_virtual_endpoint(e.name) ? 1 : 0);
		else
			jb_log(LOG_INFO, "route: not \"%s\" id=%s -> not-probed virtual=%d", e.name.c_str(),
			       e.id.c_str(), jbm::is_virtual_endpoint(e.name) ? 1 : 0);
	}
}

void Router::next_candidate()
{
	if (next_ >= candidates_.size()) {
		restore();
		end("no_pass");
		return;
	}
	if (any_audio_output_active()) { // no move while an output is active
		restore();
		end("aborted");
		return;
	}
	const jbm::Candidate &c = candidates_[next_];
	obs_set_audio_monitoring_device(c.name.c_str(), c.id.c_str());
	if (c.ask()) {
		set_step(Step::AskPlay);
		pending_answer_ = -1;
		ask_deadline_ns_ = os_gettime_ns() + uint64_t(kAskSeconds) * 1000000000ull;
		jb_log(LOG_INFO, "route: ask \"%s\" id=%s why=%s", c.name.c_str(), c.id.c_str(), why_text(c.why));
		return;
	}
	test_candidate();
}

void Router::test_candidate()
{
	set_step(Step::Testing);
	if (!test_.start({"route", {}}, [this](const CheckOutcome &o) { on_candidate(o); })) {
		restore();
		end("aborted");
	}
}

void Router::on_candidate(const CheckOutcome &o)
{
	if (o.verdict == CheckVerdict::Aborted) {
		restore();
		end("aborted");
		return;
	}
	store(o);
	const jbm::Candidate &c = candidates_[next_];
	const bool pass = o.verdict == CheckVerdict::Clean; // every input clean or silent on a valid run
	jb_log(LOG_INFO, "route: try \"%s\" id=%s why=%s -> %s", c.name.c_str(), c.id.c_str(), why_text(c.why),
	       pass ? "pass" : "fail");
	if (!pass) {
		next_++;
		next_candidate();
		return;
	}
	write_profile(c);
	end("routed");
}

void Router::reject_candidate(const char *how)
{
	const jbm::Candidate &c = candidates_[next_];
	jb_log(LOG_INFO, "route: try \"%s\" id=%s why=%s -> %s", c.name.c_str(), c.id.c_str(), why_text(c.why), how);
	next_++;
	next_candidate();
}

bool Router::play()
{
	if (step_ != Step::AskPlay && step_ != Step::AskAnswer) // from the answer step: "Play again"
		return false;
	const Step was = step_;
	set_step(Step::Chiming);
	const bool started = test_.chime([this](bool played) {
		if (step_ != Step::Chiming)
			return;
		if (!played) { // an output started, or the move was called off
			restore();
			end("aborted");
			return;
		}
		set_step(Step::AskAnswer);
		ask_deadline_ns_ = os_gettime_ns() + uint64_t(kAskSeconds) * 1000000000ull;
		if (pending_answer_ >= 0)
			answer(pending_answer_ == 1);
	});
	if (!started) {
		set_step(was);
		return false;
	}
	return true;
}

bool Router::answer(bool heard)
{
	if (step_ == Step::Chiming) {
		pending_answer_ = heard ? 1 : 0;
		return true;
	}
	if (step_ != Step::AskAnswer)
		return false;
	pending_answer_ = -1;
	if (heard)
		test_candidate(); // the measurement still decides
	else
		reject_candidate("asked-no");
	return true;
}

void Router::write_profile(const jbm::Candidate &c)
{
	config_t *profile = obs_frontend_get_profile_config();
	apply_ops(profile, jbm::plan_route_write(snapshot_, {c.name, c.id, false}));
	save(profile);
	jb_log(LOG_INFO, "route: set \"%s\" id=%s from \"%s\" id=%s had_keys=%d", c.name.c_str(), c.id.c_str(),
	       snapshot_.name.c_str(), snapshot_.id.c_str(), snapshot_.had_name || snapshot_.had_id ? 1 : 0);
	read_record();
}

// No candidate passed or the move was called off: the exact device it started from; the profile was not written.
void Router::restore()
{
	obs_set_audio_monitoring_device(snapshot_.name.c_str(), snapshot_.id.c_str());
	jb_log(LOG_INFO, "route: back to \"%s\" id=%s", snapshot_.name.c_str(), snapshot_.id.c_str());
}

void Router::end(const char *result)
{
	candidates_.clear();
	next_ = 0;
	pending_answer_ = -1;
	jb_log(LOG_INFO, "route: end -> %s", result);
	const std::string r = result;
	if (r == "no_candidate" || r == "no_pass") { // R61: no "Enable" again for the same device and endpoints
		failed_mon_ = monitoring().id;
		failed_endpoints_.clear();
		for (const jbm::Endpoint &e : monitoring_endpoints())
			failed_endpoints_.push_back(e.id);
		can_route_ns_ = 0;
	}
	if (holding_) {
		holding_ = false;
		controller_.release_taps(); // its pass reads the inputs on the device monitoring ended on
	}
	if (route_checked_) {
		route_checked_ = false;
		take_stored_baseline(); // the device it ended on was measured by this "Enable"
	}
	set_step(Step::Idle);
}

void Router::set_step(Step s)
{
	step_ = s;
	controller_.refresh();
}

// R60: the inputs and device of now are what a later change is compared with.
void Router::take_baseline()
{
	const ConflictWatch &w = controller_.conflict_watch();
	baseline_mon_ = w.mon();
	baseline_.clear();
	for (const CaptureInput &in : w.inputs())
		baseline_.push_back(in.key);
	baseline_taken_ = true;
}

// R60: the device monitoring is on now, with the inputs its stored results cover, is the baseline; nothing changes
// when no stored result covers any input there, so the hint shows.
void Router::take_stored_baseline()
{
	const jbm::MonKey mon = monitoring_key();
	std::vector<jbm::InputKey> now;
	for (const CaptureInput &in : controller_.conflict_watch().inputs())
		now.push_back(in.key);
	std::vector<jbm::InputKey> covered = jbm::covered_inputs(results_, mon, now);
	jb_log(LOG_INFO, "route: baseline %s from results: %zu of %zu inputs", mon.id.c_str(), covered.size(),
	       now.size());
	if (covered.empty() && !now.empty())
		return;
	baseline_mon_ = mon;
	baseline_ = std::move(covered);
	baseline_taken_ = true;
}

void Router::recheck(bool on)
{
	recheck_ = on;
	controller_.refresh();
}

// R61: some device is left that "Enable" would try: every listed endpoint is ranked as if an ears probe had heard it,
// so the ranking leaves out exactly what it never tries (the monitoring device, captured and Hands-Free endpoints).
bool Router::can_route()
{
	const Monitoring mon = monitoring();
	const uint64_t now = os_gettime_ns();
	if (mon.id == can_route_mon_ && can_route_ns_ && now - can_route_ns_ < kTickNs)
		return can_route_;
	jbm::RouteFacts f;
	f.endpoints = monitoring_endpoints();
	f.mon_id = mon.id;
	f.default_id = default_render_device_id();
	f.comms_default_id = default_comms_device_id();
	for (const CaptureInput &in : controller_.conflict_watch().inputs())
		if (!in.key.device_or_window.empty())
			f.capture_ids.push_back(endpoint_of_capture_id(in.key.device_or_window));
	std::vector<std::string> ids;
	for (const jbm::Endpoint &e : f.endpoints) {
		f.ears.push_back({e.id, 0.0f});
		ids.push_back(e.id);
	}
	can_route_ = !jbm::rank_candidates(f).empty() && !(mon.id == failed_mon_ && ids == failed_endpoints_);
	can_route_mon_ = mon.id;
	can_route_ns_ = now;
	return can_route_;
}

RoutingView Router::view(const RoutingInputs &in)
{
	RoutingView v;
	const AudioOutputs o = active_audio_outputs();
	v.blocked_by = o.streaming       ? jbm::OutputKind::Stream
		       : o.recording     ? jbm::OutputKind::Recording
		       : o.replay_buffer ? jbm::OutputKind::ReplayBuffer
		       : o.other         ? jbm::OutputKind::Other
					 : jbm::OutputKind::None;

	const ConflictWatch &w = controller_.conflict_watch();
	const std::vector<CaptureInput> inputs = w.inputs();
	jbm::LineFacts f;
	f.asking = step_ == Step::AskPlay || step_ == Step::Chiming || step_ == Step::AskAnswer;
	f.running = !f.asking && (step_ != Step::Idle || test_.running());
	const Monitoring mon = monitoring();
	f.routed = jbm::record_valid(mon.id, record_);
	f.missing = missing_;
	f.leak_live = in.leak_live;
	f.can_route = in.leak_live && can_route();
	f.output_active = o.any();
	std::vector<jbm::InputKey> keys;
	for (const CaptureInput &c : inputs) {
		keys.push_back(c.key);
		const jbm::StoredResult *r = results_.find(w.mon(), c.key);
		if (!r) {
			f.untested = true;
		} else if (r->cls == jbm::InputClass::Noisy && !f.noisy) {
			f.noisy = true;
			v.noisy_input = c.name;
		}
	}
	jbm::HintFacts h;
	h.result_dropped = baseline_taken_ && jbm::capture_set_changed(baseline_mon_, baseline_, w.mon(), keys);
	h.started_with_mixer = started_with_mixer_ && !checked_since_start_;
	h.any_own_armed = in.any_own;
	h.output_active = f.output_active;
	f.hint = jbm::hint_needed(h);
	f.recheck = recheck_;

	v.line = jbm::routing_line(f);
	if (v.line != jbm::RoutingLine::Recheck && v.line != jbm::RoutingLine::Clean)
		recheck_ = false;
	v.can_route = f.can_route;
	v.routed = f.routed;
	v.ask_answer = step_ == Step::Chiming || step_ == Step::AskAnswer;
	if (v.line == jbm::RoutingLine::Asking) {
		v.ask_playing = step_ == Step::Chiming;
		v.ask_deadline_ns = step_ == Step::Chiming ? 0 : ask_deadline_ns_;
		v.ask_device = mon.name.empty() ? mon.id : mon.name; // monitoring is on the candidate meanwhile
	}
	if (v.line == jbm::RoutingLine::Routed || v.line == jbm::RoutingLine::Missing ||
	    (f.routed && v.line == jbm::RoutingLine::Recheck))
		v.route_device = mon.name.empty() ? mon.id : mon.name;
	return v;
}

// R64: allowed while live. The taps are held over the switch, so no twin plays into the old device meanwhile.
std::string Router::undo()
{
	if (step_ != Step::Idle || test_.running())
		return "running";
	read_record();
	const Monitoring mon = monitoring();
	const std::vector<jbm::ConfigOp> ops = jbm::plan_undo(record_, mon.id);
	config_t *profile = obs_frontend_get_profile_config();
	if (ops.empty() || !profile)
		return "no_record";

	controller_.hold_taps();
	obs_set_audio_monitoring_device(record_.from_name.c_str(), record_.from_id.c_str());
	apply_ops(profile, ops);
	save(profile);
	jb_log(LOG_INFO, "route: undo -> \"%s\" id=%s", record_.from_name.c_str(), record_.from_id.c_str());
	read_record();
	take_stored_baseline(); // before the pass that ends the hold publishes the line
	controller_.release_taps();
	return "";
}

// R67, R68: the record of the current profile, which counts only while monitoring is where it says.
void Router::read_record()
{
	config_t *profile = obs_frontend_get_profile_config();
	jbm::RouteRecord r;
	r.from_name = profile_string(profile, jbm::kRecordSection, jbm::kFromNameKey);
	r.from_id = profile_string(profile, jbm::kRecordSection, jbm::kFromIdKey);
	r.had_name = profile_string(profile, jbm::kRecordSection, jbm::kFromHadNameKey) == "true";
	r.had_id = profile_string(profile, jbm::kRecordSection, jbm::kFromHadIdKey) == "true";
	r.to_id = profile_string(profile, jbm::kRecordSection, jbm::kToIdKey);
	record_ = r;
	missing_ = false;
	if (!r.to_id.empty()) {
		const Monitoring mon = monitoring();
		jb_log(LOG_INFO, "route: record to=%s current=%s valid=%d", r.to_id.c_str(), mon.id.c_str(),
		       jbm::record_valid(mon.id, r) ? 1 : 0);
	}
	controller_.refresh();
}

void Router::tick()
{
	if (!baseline_taken_ && loaded_ns_ && os_gettime_ns() >= loaded_ns_ + kSettleNs)
		take_baseline();
	if ((step_ == Step::AskPlay || step_ == Step::AskAnswer) && os_gettime_ns() >= ask_deadline_ns_) {
		reject_candidate("asked-no"); // R63: no answer counts as no
		return;
	}
	const uint64_t now = os_gettime_ns();
	if (now - last_tick_ns_ < kTickNs)
		return;
	last_tick_ns_ = now;

	// R66: reported, never reverted
	const Monitoring mon = monitoring();
	if (step_ != Step::Idle || !jbm::record_valid(mon.id, record_))
		return;
	const bool missing = !monitoring_listed(mon.id);
	if (missing != missing_)
		jb_log(LOG_INFO, "route: device \"%s\" id=%s %s", mon.name.c_str(), mon.id.c_str(),
		       missing ? "missing" : "back");
	missing_ = missing;
	controller_.refresh();
}

void Router::abort(const char *why)
{
	if (step_ == Step::AskPlay || step_ == Step::AskAnswer) {
		jb_log(LOG_INFO, "route: stopped: %s", why);
		restore();
		end("aborted");
		return;
	}
	test_.abort(why); // its callback ends a move under way
}
