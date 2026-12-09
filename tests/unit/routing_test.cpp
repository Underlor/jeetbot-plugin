#include "doctest.h"

#include "core/conflict.hpp"
#include "core/routing.hpp"
#include "core/state.hpp"

#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace jbm;

namespace {
const MonKey kMon{"{headphones}", ""};
const InputKey kDesktop{"uuid-desktop", "wasapi_output_capture", "default", "{headphones}"};
const InputKey kMic{"uuid-mic", "wasapi_input_capture", "{sonar-stream}", ""};
const InputKey kGame{"uuid-game", "wasapi_process_output_capture", "game.exe", ""};

ResultStore store_with(std::vector<std::pair<InputKey, InputClass>> results, const MonKey &mon = kMon)
{
	ResultStore s;
	for (auto &[in, cls] : results)
		s.put({mon, in, cls});
	return s;
}

Capture live(DeviceMatch m, bool heard = false)
{
	Capture c{m, true, false, 1.0f};
	c.heard = heard;
	return c;
}

CheckFacts on(CheckEvent e)
{
	CheckFacts f;
	f.event = e;
	return f;
}

// A profile as the config file holds it: (section, key) -> value.
using Profile = std::map<std::pair<std::string, std::string>, std::string>;

void write_ops(Profile &p, const std::vector<ConfigOp> &ops)
{
	for (const ConfigOp &op : ops) {
		if (op.kind == ConfigOp::Set)
			p[{op.section, op.key}] = op.value;
		else
			p.erase({op.section, op.key});
	}
}

std::string get(const Profile &p, const char *section, const char *key)
{
	auto it = p.find({section, key});
	return it == p.end() ? "" : it->second;
}

// What the plugin reads back from the profile.
RouteRecord record_of(const Profile &p)
{
	RouteRecord r;
	r.from_name = get(p, kRecordSection, kFromNameKey);
	r.from_id = get(p, kRecordSection, kFromIdKey);
	r.had_name = get(p, kRecordSection, kFromHadNameKey) == "true";
	r.had_id = get(p, kRecordSection, kFromHadIdKey) == "true";
	r.to_id = get(p, kRecordSection, kToIdKey);
	return r;
}

// "Enable" from a profile whose monitoring device in libobs is (name, id), then "Undo".
Profile route_and_undo(const Profile &before, const std::string &name, const std::string &id, const Endpoint &to)
{
	AudioSnapshot snap{name, id, before.count({kAudioSection, kMonNameKey}) > 0,
			   before.count({kAudioSection, kMonIdKey}) > 0};
	Profile p = before;
	write_ops(p, plan_route_write(snap, to));
	CHECK(get(p, kAudioSection, kMonIdKey) == to.id);
	CHECK(record_valid(to.id, record_of(p)));
	write_ops(p, plan_undo(record_of(p), to.id));
	return p;
}

std::vector<std::string> ids(const std::vector<Candidate> &c)
{
	std::vector<std::string> out;
	for (const Candidate &x : c)
		out.push_back(x.id);
	return out;
}
} // namespace

// ── leak set ─────────────────────────────────────────────────────────────────────────────────────────────────────

TEST_CASE("R31 union_never_clears_id_match")
{
	// A clean measurement of Desktop Audio must not unblock a capture whose device id is the monitoring device.
	const ResultStore s = store_with({{kDesktop, InputClass::Clean}});
	const auto set = leak_set({kDesktop.uuid}, s, kMon, {kDesktop});
	CHECK(set.count(kDesktop.uuid) == 1);
	CHECK(conflict_active({live(DeviceMatch::Yes, false)}));
	CHECK(conflict_active({live(DeviceMatch::Unknown, false)}));
}

TEST_CASE("R14 R31 measured_input_blocks_and_hides")
{
	// Mic/Aux on a mixer's stream device: no id shows it, the check does. It blocks OWN and is not listed.
	const ResultStore s = store_with({{kMic, InputClass::Hears}, {kGame, InputClass::Clean}});
	const auto set = leak_set({}, s, kMon, {kMic, kGame});
	CHECK(set == std::set<std::string>{kMic.uuid});

	CHECK(conflict_active({live(DeviceMatch::No, true)}));
	CHECK_FALSE(conflict_active({live(DeviceMatch::No, false)}));

	SourceFacts mic;
	mic.is_audio_input = true;
	mic.audio_active = true;
	mic.feedback_capture = set.count(kMic.uuid) > 0;
	mic.s.mode = Mode::Own;
	const Decision hidden = decide(mic);
	CHECK(hidden.row == RowState::Hidden);
	CHECK_FALSE(hidden.attach);

	SourceFacts music;
	music.is_audio_input = true;
	music.audio_active = true;
	music.s.mode = Mode::Own;
	music.s.has_db = true;
	music.s.db = -12.0f;
	music.conflict = conflict_active({live(DeviceMatch::No, true)});
	const Decision d = decide(music);
	CHECK(d.row == RowState::OwnBlocked);
	CHECK_FALSE(d.forward);
}

TEST_CASE("R59 noisy_input_falls_back_to_id_rule")
{
	// A noisy or unchecked input is decided by its device id alone: neither a leak nor cleared by the check.
	const ResultStore s = store_with({{kMic, InputClass::Noisy}, {kDesktop, InputClass::Noisy}});
	CHECK(leak_set({}, s, kMon, {kMic, kGame}).empty());
	CHECK(leak_set({kDesktop.uuid}, s, kMon, {kDesktop, kMic}) == std::set<std::string>{kDesktop.uuid});
	CHECK(leak_set({}, ResultStore{}, kMon, {kMic}).empty());
	CHECK(leak_set({}, store_with({{kMic, InputClass::Silent}}), kMon, {kMic}).empty());
}

TEST_CASE("R32 R60 measured_member_leaves_when_its_key_changes_or_it_is_muted")
{
	const ResultStore s = store_with({{kMic, InputClass::Hears}});
	// its device changed: the stored result no longer counts
	InputKey moved = kMic;
	moved.device_or_window = "{usb-mic}";
	CHECK(leak_set({}, s, kMon, {moved}).empty());
	// monitoring moved, or the Windows default changed under a "default" monitoring id
	CHECK(leak_set({}, s, MonKey{"{headset}", ""}, {kMic}).empty());
	const ResultStore d = store_with({{kMic, InputClass::Hears}}, MonKey{"default", "{a}"});
	CHECK(leak_set({}, d, MonKey{"default", "{a}"}, {kMic}).size() == 1);
	CHECK(leak_set({}, d, MonKey{"default", "{b}"}, {kMic}).empty());
	// a muted or silenced member ends the conflict
	Capture muted = live(DeviceMatch::No, true);
	muted.muted = true;
	CHECK_FALSE(conflict_active({muted}));
	Capture zero = live(DeviceMatch::No, true);
	zero.mul = 0.0f;
	CHECK_FALSE(conflict_active({zero}));
}

TEST_CASE("R56 result_store_keeps_64_newest_and_round_trips")
{
	ResultStore s;
	for (int i = 0; i < 70; i++)
		s.put({kMon, InputKey{"uuid-" + std::to_string(i), "k", "d", ""}, InputClass::Clean, "Main"});
	REQUIRE(s.to_list().size() == ResultStore::kMax);
	CHECK(s.find(kMon, InputKey{"uuid-5", "k", "d", ""}) == nullptr);
	CHECK(s.find(kMon, InputKey{"uuid-6", "k", "d", ""}) != nullptr);
	// a new result for the same keys replaces the old one and becomes the newest
	s.put({kMon, InputKey{"uuid-6", "k", "d", ""}, InputClass::Hears, "Main"});
	CHECK(s.to_list().size() == ResultStore::kMax);
	CHECK(s.to_list().back().cls == InputClass::Hears);
	CHECK(s.find(kMon, InputKey{"uuid-6", "k", "d", ""})->cls == InputClass::Hears);

	const ResultStore back = ResultStore::from_list(s.to_list());
	REQUIRE(back.to_list().size() == s.to_list().size());
	for (size_t i = 0; i < s.to_list().size(); i++) {
		CHECK(back.to_list()[i].input == s.to_list()[i].input);
		CHECK(back.to_list()[i].cls == s.to_list()[i].cls);
		CHECK(back.to_list()[i].collection == s.to_list()[i].collection);
	}
	// a longer list than the store holds keeps its newest entries
	std::vector<StoredResult> long_list(s.to_list());
	long_list.insert(long_list.begin(), {kMon, InputKey{"uuid-old", "k", "d", ""}, InputClass::Clean, "Main"});
	CHECK(ResultStore::from_list(long_list).find(kMon, InputKey{"uuid-old", "k", "d", ""}) == nullptr);
}

TEST_CASE("R56 R58 result_store_drops_other_results_before_a_hears")
{
	// The oldest result is a Hears: newer clean ones go first, so the input that hears the device stays in the leak
	// set however many results come after it.
	ResultStore s;
	s.put({kMon, kMic, InputClass::Hears, "Main"});
	for (int i = 0; i < 100; i++)
		s.put({kMon, InputKey{"uuid-" + std::to_string(i), "k", "d", ""}, InputClass::Clean, "Main"});
	REQUIRE(s.to_list().size() == ResultStore::kMax);
	REQUIRE(s.find(kMon, kMic) != nullptr);
	CHECK(s.find(kMon, kMic)->cls == InputClass::Hears);
	CHECK(s.find(kMon, InputKey{"uuid-36", "k", "d", ""}) == nullptr);
	CHECK(s.find(kMon, InputKey{"uuid-37", "k", "d", ""}) != nullptr);
	CHECK(leak_set({}, s, kMon, {kMic}) == std::set<std::string>{"uuid-mic"});
	// only Hears left: the oldest of them goes
	ResultStore h;
	for (int i = 0; i <= int(ResultStore::kMax); i++)
		h.put({kMon, InputKey{"uuid-" + std::to_string(i), "k", "d", ""}, InputClass::Hears, "Main"});
	CHECK(h.to_list().size() == ResultStore::kMax);
	CHECK(h.find(kMon, InputKey{"uuid-0", "k", "d", ""}) == nullptr);
	// a clean result put into a store of Hears stays: the oldest Hears makes room, never what was just stored
	h.put({kMon, kMic, InputClass::Clean, "Main"});
	CHECK(h.to_list().size() == ResultStore::kMax);
	REQUIRE(h.find(kMon, kMic) != nullptr);
	CHECK(h.find(kMon, kMic)->cls == InputClass::Clean);
	CHECK(h.find(kMon, InputKey{"uuid-1", "k", "d", ""}) == nullptr);
}

TEST_CASE("R56 R58 result_store_prunes_removed_inputs_of_the_open_collection_only")
{
	// A check drops the results of inputs its collection no longer has. Another collection's inputs do not exist
	// while it is closed: its results, a Hears among them, stay for when it opens again.
	ResultStore s;
	s.put({kMon, kMic, InputClass::Clean, "Main"});
	s.put({kMon, kDesktop, InputClass::Hears, "Main"});
	s.put({kMon, kGame, InputClass::Hears, "Second"});
	s.put({kMon, InputKey{"uuid-old", "k", "d", ""}, InputClass::Clean,
	       ""}); // from a version that kept no collection
	s.prune("Main", {"uuid-mic"});
	CHECK(s.find(kMon, kMic) != nullptr);
	CHECK(s.find(kMon, kDesktop) == nullptr);
	CHECK(s.find(kMon, kGame) != nullptr);
	CHECK(s.find(kMon, InputKey{"uuid-old", "k", "d", ""}) != nullptr);
	s.prune("", {}); // no collection known: nothing goes
	CHECK(s.to_list().size() == 3);
	s.erase(kMon, kMic);
	CHECK(s.find(kMon, kMic) == nullptr);
	CHECK(s.to_list().size() == 2);
}

// ── when a check runs ────────────────────────────────────────────────────────────────────────────────────────────

TEST_CASE("R56 no_trigger_but_buttons")
{
	// No test sound without a click: every other event yields nothing, whatever else is true.
	for (CheckEvent e : {CheckEvent::ObsStarted, CheckEvent::EarClicked, CheckEvent::OutputStopped,
			     CheckEvent::CaptureSetChanged, CheckEvent::MonitoringDeviceChanged, CheckEvent::Tick}) {
		for (int bits = 0; bits < 32; bits++) {
			CheckFacts f = on(e);
			f.streaming = bits & 1;
			f.recording = bits & 2;
			f.replay_buffer = bits & 4;
			f.other_output = bits & 8;
			f.test_running = bits & 16;
			CHECK(check_request(f).kind == CheckRequest::Nothing);
		}
	}
}

TEST_CASE("R56 R57 check_request table")
{
	struct Row {
		CheckEvent event;
		bool stream, rec, replay, other, running;
		CheckRequest::Kind kind;
		OutputKind output;
	};
	const auto Check = CheckEvent::CheckClicked, Enable = CheckEvent::EnableClicked;
	const auto Run = CheckRequest::Run, Blocked = CheckRequest::Blocked, Nothing = CheckRequest::Nothing;
	const Row rows[] = {
		{Check, false, false, false, false, false, Run, OutputKind::None},
		{Enable, false, false, false, false, false, Run, OutputKind::None},
		{Check, true, false, false, false, false, Blocked, OutputKind::Stream},
		{Check, false, true, false, false, false, Blocked, OutputKind::Recording},
		{Check, false, false, true, false, false, Blocked, OutputKind::ReplayBuffer},
		{Check, false, false, false, true, false, Blocked, OutputKind::Other},
		{Enable, false, false, true, false, false, Blocked, OutputKind::ReplayBuffer},
		{Enable, true, true, true, true, false, Blocked, OutputKind::Stream},
		{Check, false, true, true, false, false, Blocked, OutputKind::Recording},
		{Check, false, false, true, true, false, Blocked, OutputKind::ReplayBuffer},
		{Check, false, false, false, false, true, Nothing, OutputKind::None},
		{Enable, false, false, false, false, true, Nothing, OutputKind::None},
		{Check, true, false, false, false, true, Nothing, OutputKind::None},
	};
	for (const Row &r : rows) {
		CheckFacts f = on(r.event);
		f.streaming = r.stream;
		f.recording = r.rec;
		f.replay_buffer = r.replay;
		f.other_output = r.other;
		f.test_running = r.running;
		INFO("stream " << r.stream << " rec " << r.rec << " replay " << r.replay << " other " << r.other
			       << " running " << r.running);
		const CheckRequest q = check_request(f);
		CHECK(q.kind == r.kind);
		CHECK(q.output == r.output);
	}
}

TEST_CASE("R60 hint_needed table")
{
	// One row per combination. The hint appears after a change, or at OBS start with a mixer while a source is
	// armed; never while an audio output is active, and not after a check.
	for (int bits = 0; bits < 32; bits++) {
		HintFacts f;
		f.result_dropped = bits & 1;
		f.started_with_mixer = bits & 2;
		f.any_own_armed = bits & 4;
		f.output_active = bits & 8;
		f.checked_since = bits & 16;
		const bool expected = !f.output_active && !f.checked_since &&
				      (f.result_dropped || (f.started_with_mixer && f.any_own_armed));
		INFO("dropped " << f.result_dropped << " mixer " << f.started_with_mixer << " own " << f.any_own_armed
				<< " output " << f.output_active << " checked " << f.checked_since);
		CHECK(hint_needed(f) == expected);
	}
	// spelled out: a mixer alone, with nothing armed, is no reason
	CHECK_FALSE(hint_needed({false, true, false, false, false}));
	CHECK(hint_needed({true, false, false, false, false}));
	CHECK_FALSE(hint_needed({true, false, false, true, false}));
}

TEST_CASE("R60 capture_set_changed_by_added_or_changed_input_or_moved_monitoring")
{
	const std::vector<InputKey> was{kDesktop, kMic};
	CHECK_FALSE(capture_set_changed(kMon, was, kMon, was));
	CHECK_FALSE(capture_set_changed(kMon, was, kMon, {kMic, kDesktop})); // order is no change
	CHECK_FALSE(capture_set_changed(kMon, was, kMon, {kMic}));           // an input removed is no change
	CHECK(capture_set_changed(kMon, was, kMon, {kDesktop, kMic, kGame}));
	InputKey moved = kMic;
	moved.device_or_window = "{other-mic}";
	CHECK(capture_set_changed(kMon, was, kMon, {kDesktop, moved}));
	CHECK(capture_set_changed(kMon, was, MonKey{"{speakers}", ""}, was));
	CHECK(capture_set_changed(MonKey{"default", "{a}"}, was, MonKey{"default", "{b}"}, was));
}

TEST_CASE("R60 R64 baseline_from_stored_results_after_undo_or_enable")
{
	// "Undo" moves monitoring back to a device the first check of "Enable" measured: its results are the baseline,
	// so the move alone is no change
	const MonKey routed{"{headset}", ""};
	const ResultStore s = store_with({{kDesktop, InputClass::Silent}, {kMic, InputClass::Hears}});
	const std::vector<InputKey> now{kDesktop, kMic};
	const std::vector<InputKey> base = covered_inputs(s, kMon, now);
	CHECK(base == now);
	CHECK(capture_set_changed(routed, now, kMon, now)); // the old baseline: monitoring moved
	CHECK_FALSE(capture_set_changed(kMon, base, kMon, now));
	// an input those results do not cover is still a change
	const std::vector<InputKey> more{kDesktop, kMic, kGame};
	CHECK(covered_inputs(s, kMon, more) == now);
	CHECK(capture_set_changed(kMon, covered_inputs(s, kMon, more), kMon, more));
	// a result keyed to another device, or an input whose key changed, covers nothing
	CHECK(covered_inputs(s, routed, now).empty());
	InputKey moved = kMic;
	moved.device_or_window = "{other-mic}";
	CHECK(covered_inputs(s, kMon, {kDesktop, moved}) == std::vector<InputKey>{kDesktop});
}

TEST_CASE("R56 R57 R59 R60 R61 R63 R66 routing_line")
{
	LineFacts f;
	CHECK(routing_line(f) == RoutingLine::Clean);
	f.untested = true;
	CHECK(routing_line(f) ==
	      RoutingLine::Unchecked); // R56: an untested input plays nothing, the line asks for Check
	f.noisy = true;
	CHECK(routing_line(f) == RoutingLine::Noisy); // R59
	f.hint = true;
	CHECK(routing_line(f) == RoutingLine::Hint); // R60: a change is newer than a noisy result
	f.hint = false;
	f.output_active = true;
	CHECK(routing_line(f) == RoutingLine::Blocked); // R57
	f = {};
	f.output_active = true;
	CHECK(routing_line(f) == RoutingLine::Clean); // a checked setup does not ask to stop the stream
	f.leak_live = true;
	CHECK(routing_line(f) == RoutingLine::LeakOnly); // R61, buttons disabled by the dock while live
	f.can_route = true;
	CHECK(routing_line(f) == RoutingLine::LeakFix);
	f.routed = true;
	CHECK(routing_line(f) == RoutingLine::LeakFix); // routed, and still something hears the new device
	f.leak_live = false;
	CHECK(routing_line(f) == RoutingLine::Routed);
	f.missing = true;
	CHECK(routing_line(f) == RoutingLine::Missing); // R66
	f.missing = false;
	f.output_active = false;
	f.untested = true;
	CHECK(routing_line(f) == RoutingLine::Unchecked); // a moved setup with a new input asks for a check too
	f.noisy = true;
	CHECK(routing_line(f) == RoutingLine::Noisy);
	f.hint = true;
	CHECK(routing_line(f) == RoutingLine::Hint);
	f.output_active = true;
	CHECK(routing_line(f) == RoutingLine::Blocked);
	f.output_active = f.hint = f.noisy = f.untested = false;
	CHECK(routing_line(f) == RoutingLine::Routed);
	f.missing = true;
	f.running = true;
	CHECK(routing_line(f) == RoutingLine::Checking);
	f.asking = true;
	CHECK(routing_line(f) == RoutingLine::Asking); // R63
	CHECK(std::string(routing_line_name(RoutingLine::LeakFix)) == "leak_fix");
}

TEST_CASE("R64 undo_refused_says_so_in_place_of_the_moved_line")
{
	// "Undo" that OBS refused: the notice takes the place of the moved line, "Check again" included, and of no
	// other: a live leak, the outputs, the hint, a missing device and a setup that asks for a check keep their
	// lines and buttons; without a record there is nothing to undo.
	LineFacts f;
	f.routed = true;
	f.undo_failed = true;
	CHECK(routing_line(f) == RoutingLine::UndoFailed);
	f.recheck = true;
	CHECK(routing_line(f) == RoutingLine::UndoFailed);
	f.recheck = false;
	f.leak_live = f.can_route = true;
	CHECK(routing_line(f) == RoutingLine::LeakFix);
	f.leak_live = false;
	f.untested = true;
	CHECK(routing_line(f) == RoutingLine::Unchecked);
	f.output_active = true;
	CHECK(routing_line(f) == RoutingLine::Blocked);
	f.untested = f.output_active = false;
	f.noisy = true;
	CHECK(routing_line(f) == RoutingLine::Noisy);
	f.noisy = false;
	f.hint = true;
	CHECK(routing_line(f) == RoutingLine::Hint);
	f.hint = false;
	f.missing = true;
	CHECK(routing_line(f) == RoutingLine::Missing);
	f.missing = false;
	f.running = true;
	CHECK(routing_line(f) == RoutingLine::Checking);
	f = {};
	f.undo_failed = true;
	CHECK(routing_line(f) == RoutingLine::Clean);
	CHECK(std::string(routing_line_name(RoutingLine::UndoFailed)) == "undo_failed");
}

TEST_CASE("R56 R57 R60 recheck_only_from_a_clean_or_moved_line")
{
	LineFacts f;
	f.recheck = true;
	CHECK(routing_line(f) == RoutingLine::Recheck);
	f.output_active = true;
	CHECK(routing_line(f) == RoutingLine::Recheck); // the dock disables "Check" and says what to stop
	f.untested = true;
	CHECK(routing_line(f) == RoutingLine::Blocked);
	f = {};
	f.recheck = true;
	f.hint = true;
	CHECK(routing_line(f) == RoutingLine::Hint);
	f.hint = false;
	f.noisy = true;
	CHECK(routing_line(f) == RoutingLine::Noisy);
	f = {};
	f.recheck = true;
	f.running = true;
	CHECK(routing_line(f) == RoutingLine::Checking);
	f = {};
	f.recheck = true;
	f.routed = true;
	CHECK(routing_line(f) == RoutingLine::Recheck); // the menu's "Check again" after "Enable"
	f.hint = true;
	CHECK(routing_line(f) == RoutingLine::Hint);
	f.hint = false;
	f.missing = true;
	CHECK(routing_line(f) == RoutingLine::Missing);
	CHECK(std::string(routing_line_name(RoutingLine::Recheck)) == "recheck");
}

// ── ears probes ──────────────────────────────────────────────────────────────────────────────────────────────────

TEST_CASE("R69 probe_never_on_monitoring_device")
{
	// A probe on the monitoring device would take OBS's deduplication slot from Desktop Audio.
	CHECK_FALSE(probe_allowed("default", "{m}", ""));
	CHECK_FALSE(probe_allowed("default", "default", "{m}"));
	CHECK_FALSE(probe_allowed("", "{m}", ""));
	CHECK_FALSE(probe_allowed("{m}", "{m}", ""));
	CHECK_FALSE(probe_allowed("{m}", "{m}", "{m}"));
	CHECK_FALSE(probe_allowed("{m}", "default", "{m}"));
	CHECK_FALSE(probe_allowed("{x}", "default", "")); // the default endpoint is not known: no probe at all
	CHECK(probe_allowed("{x}", "default", "{m}"));
	CHECK(probe_allowed("{x}", "{m}", ""));
	CHECK(probe_allowed("{x}", "{m}", "{x}")); // the default endpoint, while monitoring is an explicit other one
}

TEST_CASE("R69 ears_hardware_first_and_never_capped_for_a_virtual_one")
{
	// Sonar's virtual endpoints listed before the DAC it renders into: the DAC is probed, and the cap leaves out
	// only virtual endpoints.
	std::vector<Endpoint> list = {
		{"SteelSeries Sonar - Gaming (SteelSeries Sonar Virtual Audio Device)", "{gaming}"},
		{"SteelSeries Sonar - Microphone (SteelSeries Sonar Virtual Audio Device)", "{mic}"}};
	for (int i = 0; i < int(kMaxEarsProbes); i++)
		list.push_back({"SteelSeries Sonar - Aux " + std::to_string(i), "{aux" + std::to_string(i) + "}"});
	list.push_back({"Headphones (FiiO K11)", "{fiio}"});
	list.push_back({"C27F390 (NVIDIA High Definition Audio)", "{hdmi}"});
	list.push_back({"Default", "default"});

	const EarsPlan p = plan_ears(list, "default", "{gaming}");
	REQUIRE(p.probe.size() == kMaxEarsProbes);
	CHECK(p.probe[0].id == "{fiio}");
	CHECK(p.probe[1].id == "{hdmi}");
	CHECK(p.probe[2].id == "{mic}"); // virtual ones keep the listed order
	CHECK(p.probe[3].id == "{aux0}");
	REQUIRE(p.skipped.size() == 3); // 2 hardware + 17 virtual allowed, 16 probed
	CHECK(p.skipped[0].id == "{aux13}");
	CHECK(p.skipped[2].id == "{aux15}");
	for (const Endpoint &e : p.probe)
		CHECK(probe_allowed(e.id, "default", "{gaming}"));

	// a small list: everything allowed is probed, nothing skipped
	const EarsPlan small = plan_ears({list[0], list[1], list.back(), {"Speakers (Realtek(R) Audio)", "{rt}"}},
					 "default", "{gaming}");
	CHECK(small.skipped.empty());
	REQUIRE(small.probe.size() == 2);
	CHECK(small.probe[0].id == "{rt}");
	CHECK(small.probe[1].id == "{mic}");
}

TEST_CASE("R62 R69 ears_never_on_hands_free")
{
	// A Hands-Free endpoint is never a candidate (excluded_reason), so no probe is spent on it.
	const std::vector<Endpoint> list = {{"Headset (WH-1000XM4 Hands-Free AG Audio)", "{hf-name}"},
					    {"Headset (Jabra Link 380)", "{hf-flag}", true},
					    {"Headphones (FiiO K11)", "{fiio}"}};
	const EarsPlan p = plan_ears(list, "{speakers}", "");
	REQUIRE(p.probe.size() == 1);
	CHECK(p.probe[0].id == "{fiio}");
	CHECK(p.skipped.empty());
	RouteFacts f;
	f.mon_id = "{speakers}";
	for (const Endpoint &e : list)
		CHECK((std::string(excluded_reason(f, e) ? excluded_reason(f, e) : "") == "hands-free") ==
		      (e.id != "{fiio}"));
}

// ── candidates ───────────────────────────────────────────────────────────────────────────────────────────────────

TEST_CASE("R61 R62 rank_sonar_like")
{
	// Monitoring on the mixer's virtual Gaming device; the mixer renders it into the headset, which the ears probe
	// saw. Mic/Aux records the mixer's stream device.
	RouteFacts f;
	f.endpoints = {{"SteelSeries Sonar - Gaming (SteelSeries Sonar Virtual Audio Device)", "{gaming}"},
		       {"SteelSeries Sonar - Chat (SteelSeries Sonar Virtual Audio Device)", "{chat}"},
		       {"Headphones (Arctis 7)", "{arctis}"},
		       {"Speakers (Realtek(R) Audio)", "{realtek}"}};
	f.mon_id = "{gaming}";
	f.default_id = "{gaming}";
	f.ears = {{"{realtek}", -45.0f}, {"{arctis}", -2.0f}};
	const auto c = rank_candidates(f);
	REQUIRE(c.size() == 1);
	CHECK(c[0].id == "{arctis}");
	CHECK(c[0].why == Candidate::Ears);
	CHECK_FALSE(c[0].ask());
	// the other Sonar device is the same product but virtual: never asked about
	for (const Candidate &x : c)
		CHECK(x.id != "{chat}");
}

TEST_CASE("R62 rank_ears_strongest_first")
{
	RouteFacts f;
	f.endpoints = {{"A", "{a}"}, {"B", "{b}"}, {"C", "{c}"}, {"D", "{d}"}, {"M", "{m}"}};
	f.mon_id = "{m}";
	f.ears = {{"{a}", -15.0f}, {"{b}", -3.0f}, {"{c}", -20.0f}, {"{d}", -21.0f}, {"{gone}", 0.0f}};
	CHECK(ids(rank_candidates(f)) == std::vector<std::string>{"{b}", "{a}", "{c}"});
}

TEST_CASE("R63 rank_game_chat_like")
{
	// A USB headset with Game and Chat endpoints: the loopback cannot prove the streamer hears Chat, so it is asked.
	RouteFacts f;
	f.endpoints = {{"Speakers (Arctis Nova 7)", "{game}"},
		       {"Headset Earphone (Arctis Nova 7 Chat)", "{chat}"},
		       {"Speakers (Realtek(R) Audio)", "{realtek}"}};
	f.mon_id = "default";
	f.default_id = "{game}";
	f.comms_default_id = "{chat}";
	f.capture_ids = {"default"};
	const auto c = rank_candidates(f);
	REQUIRE(c.size() == 1);
	CHECK(c[0].id == "{chat}");
	CHECK(c[0].why == Candidate::Communications);
	CHECK(c[0].ask());

	// the same product without a communications default
	f.comms_default_id = "{game}";
	const auto same = rank_candidates(f);
	REQUIRE(same.size() == 1);
	CHECK(same[0].why == Candidate::SameProduct);
}

TEST_CASE("R63 rank_same_product_strips_duplicate_prefix_and_asks_at_most_twice")
{
	RouteFacts f;
	f.endpoints = {{"Speakers (High Definition Audio Device)", "{1}"},
		       {"Speakers (2- High Definition Audio Device)", "{2}"},
		       {"Speakers (3- High Definition Audio Device)", "{3}"},
		       {"Speakers (4- High Definition Audio Device)", "{4}"},
		       {"Speakers (Definition Audio Device)", "{5}"}};
	f.mon_id = "{1}";
	const auto c = rank_candidates(f);
	CHECK(ids(c) == std::vector<std::string>{"{2}", "{3}"});
	for (const Candidate &x : c)
		CHECK(x.ask());

	// with a measured candidate first, three are tried and two of them asked
	f.ears = {{"{4}", -6.0f}};
	CHECK(ids(rank_candidates(f)) == std::vector<std::string>{"{4}", "{2}", "{3}"});
}

TEST_CASE("R62 rank_single_endpoint")
{
	// The default setup with one headphone endpoint: nothing to move to, the dock says so.
	RouteFacts f;
	f.endpoints = {{"Headphones (USB Audio)", "{h}"}};
	f.mon_id = "default";
	f.default_id = "{h}";
	f.comms_default_id = "{h}";
	f.capture_ids = {"default"};
	CHECK(rank_candidates(f).empty());
}

TEST_CASE("R62 rank_bt_hands_free_excluded")
{
	// Playing to Hands-Free drops the headset into call quality.
	RouteFacts f;
	f.endpoints = {{"Headphones (WH-1000XM5 Stereo)", "{a2dp}"},
		       {"Headset (WH-1000XM5 Hands-Free AG Audio)", "{hf}"},
		       {"Headset (WH-1000XM5)", "{hf2}", true},
		       {"Speakers (Realtek(R) Audio)", "{m}"}};
	f.mon_id = "{m}";
	f.default_id = "{m}";
	f.comms_default_id = "{hf}";
	f.ears = {{"{hf}", 0.0f}, {"{hf2}", 0.0f}, {"{a2dp}", -1.0f}};
	CHECK(ids(rank_candidates(f)) == std::vector<std::string>{"{a2dp}"});
}

TEST_CASE("R62 rank_captured_endpoint_excluded")
{
	// An endpoint an input records would leak the same way.
	RouteFacts f;
	f.endpoints = {{"Headphones (A)", "{a}"}, {"Speakers (B)", "{b}"}, {"Speakers (C)", "{c}"}};
	f.mon_id = "{c}";
	f.default_id = "{b}";
	f.capture_ids = {"{a}", "default"};
	f.ears = {{"{a}", 0.0f}, {"{b}", 0.0f}};
	CHECK(rank_candidates(f).empty());
	// the reasons the log gives for each
	CHECK(std::string(excluded_reason(f, f.endpoints[0])) == "captured");
	CHECK(std::string(excluded_reason(f, f.endpoints[1])) == "captured"); // the default, recorded as "default"
	CHECK(std::string(excluded_reason(f, f.endpoints[2])) == "monitoring");
	CHECK(std::string(excluded_reason(f, {"Default", "default"})) == "no-id");
	CHECK(std::string(excluded_reason(f, {"Headset (X Hands-Free)", "{x}"})) == "hands-free");
	CHECK(excluded_reason(f, {"Speakers (D)", "{d}"}) == nullptr);
}

TEST_CASE("R63 rank_virtual_never_asked")
{
	RouteFacts f;
	f.endpoints = {{"VoiceMeeter Input (VB-Audio VoiceMeeter VAIO)", "{vm}"},
		       {"Wave Link Stream (Elgato Wave Link)", "{wl}"},
		       {"Speakers (Elgato Wave Link)", "{m}"}};
	f.mon_id = "{m}";
	f.comms_default_id = "{vm}";
	f.default_id = "{m}";
	CHECK(rank_candidates(f).empty());
	CHECK(is_virtual_endpoint("CABLE Input (VB-Audio Virtual Cable)"));
	CHECK(is_virtual_endpoint("SteelSeries Sonar - Media (SteelSeries Sonar Virtual Audio Device)"));
	CHECK_FALSE(is_virtual_endpoint("Headphones (Arctis Nova 7)"));
}

// ── profile write and undo ───────────────────────────────────────────────────────────────────────────────────────

TEST_CASE("R62 route_write_sets_device_and_record")
{
	Profile p;
	write_ops(p, plan_route_write({"Default", "default", false, false}, {"Headphones (Arctis 7)", "{arctis}"}));
	CHECK(get(p, kAudioSection, kMonNameKey) == "Headphones (Arctis 7)");
	CHECK(get(p, kAudioSection, kMonIdKey) == "{arctis}");
	const RouteRecord r = record_of(p);
	CHECK(r.from_name == "Default");
	CHECK(r.from_id == "default");
	CHECK_FALSE(r.had_name);
	CHECK_FALSE(r.had_id);
	CHECK(r.to_id == "{arctis}");
}

TEST_CASE("R64 undo_restores_absent_keys")
{
	// A profile that never had a monitoring device of the user's goes back to having none.
	Profile before{{{"Audio", "SampleRate"}, "48000"}, {{"Output", "Mode"}, "Simple"}};
	CHECK(route_and_undo(before, "Default", "default", {"Headphones (A)", "{a}"}) == before);
}

TEST_CASE("R64 undo_restores_exact_strings")
{
	const std::string name = "Динамики (2- High Definition Audio Device)  ";
	const std::string id = "{0.0.0.00000000}.{6b0f3a4c-1e9d-4c1f-9b3e-7d2f9a1c0e55}";
	Profile both{{{"Audio", "MonitoringDeviceName"}, name}, {{"Audio", "MonitoringDeviceId"}, id}};
	CHECK(route_and_undo(both, name, id, {"Headphones (A)", "{a}"}) == both);
	// only one of the two keys was the user's
	Profile only_id{{{"Audio", "MonitoringDeviceId"}, id}};
	CHECK(route_and_undo(only_id, name, id, {"Headphones (A)", "{a}"}) == only_id);
}

TEST_CASE("R67 record_ignored_after_user_change")
{
	Profile p;
	write_ops(p, plan_route_write({"Default", "default", false, false}, {"Headphones (A)", "{a}"}));
	const RouteRecord r = record_of(p);
	CHECK(record_valid("{a}", r));
	// the user picked another device in Settings: no undo
	CHECK_FALSE(record_valid("{b}", r));
	CHECK(plan_undo(r, "{b}").empty());
	CHECK_FALSE(record_valid("{a}", RouteRecord{}));
	// a write of ours from there records the device it found
	CHECK(route_origin({"Headphones (B)", "{b}", true, true}, record_of(p), "{b}").id == "{b}");
	write_ops(p, plan_route_write(route_origin({"Headphones (B)", "{b}", true, true}, record_of(p), "{b}"),
				      {"Headphones (C)", "{c}"}));
	CHECK(record_of(p).from_id == "{b}");
	CHECK(record_of(p).to_id == "{c}");
}

TEST_CASE("R67 record_dropped_after_user_change")
{
	// Monitoring found away from where "Enable" put it: the record goes, so monitoring brought back to that device
	// by hand later never revives an "Undo" to a device of long ago.
	Profile p{{{"Audio", "MonitoringDeviceId"}, "{x}"}};
	write_ops(p, plan_route_write({"X", "{x}", false, true}, {"Headphones (A)", "{a}"}));
	CHECK(plan_record_drop(record_of(p), "{a}").empty());  // it counts
	CHECK(plan_record_drop(RouteRecord{}, "{b}").empty()); // there is none
	write_ops(p, plan_record_drop(record_of(p), "{b}"));
	CHECK(record_of(p).to_id.empty());
	CHECK(record_of(p).from_id.empty());
	CHECK_FALSE(record_valid("{a}", record_of(p)));
	CHECK(plan_undo(record_of(p), "{a}").empty());
	CHECK(get(p, kAudioSection, kMonIdKey) == "{a}"); // only the record goes, [Audio] is the streamer's
}

TEST_CASE("R67 record_without_its_origin_is_dropped")
{
	// A record that does not name the device it came from, by name or by id, could never be undone: it does not
	// count and goes, even with monitoring where it says.
	for (int missing = 0; missing < 2; missing++) {
		Profile p;
		write_ops(p, plan_route_write({"Default", "default", false, false}, {"Headphones (A)", "{a}"}));
		p[{kRecordSection, missing == 0 ? kFromNameKey : kFromIdKey}] = "";
		INFO((missing == 0 ? "no name" : "no id"));
		CHECK_FALSE(record_valid("{a}", record_of(p)));
		CHECK(plan_undo(record_of(p), "{a}").empty());
		write_ops(p, plan_record_drop(record_of(p), "{a}"));
		CHECK(record_of(p).to_id.empty());
		CHECK(get(p, kAudioSection, kMonIdKey) == "{a}");
	}
}

TEST_CASE("R64 R67 second_enable_keeps_the_first_origin")
{
	// "Fix" again on a moved setup (a new input hears the new device): the record still leads back to where the
	// first "Fix" started, not to the device in between, and one "Undo" restores the profile as it was.
	const std::string name = "Speakers (Realtek(R) Audio)";
	const std::string id = "{realtek}";
	const Profile before{{{"Audio", "MonitoringDeviceName"}, name}, {{"Audio", "MonitoringDeviceId"}, id}};
	Profile p = before;
	write_ops(p, plan_route_write({name, id, true, true}, {"Headphones (A)", "{a}"}));
	const AudioSnapshot at_a{"Headphones (A)", "{a}", true, true};
	const AudioSnapshot origin = route_origin(at_a, record_of(p), "{a}");
	CHECK(origin.id == id);
	CHECK(origin.name == name);
	write_ops(p, plan_route_write(origin, {"Headphones (B)", "{b}"}));
	CHECK(record_of(p).from_id == id);
	CHECK(record_of(p).to_id == "{b}");
	write_ops(p, plan_undo(record_of(p), "{b}"));
	CHECK(p == before);
}
