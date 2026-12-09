#pragma once

#include "core/correlate.hpp"

#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace jbm {

// Monitoring device a result belongs to. resolved_default: on Windows, the id of the default render endpoint when
// id is "default"; empty otherwise.
struct MonKey {
	std::string id;
	std::string resolved_default;
};
bool operator==(const MonKey &a, const MonKey &b);

// Input a result belongs to: a change of any part makes the stored result stop counting (R60).
struct InputKey {
	std::string uuid;
	std::string kind;             // source type id
	std::string device_or_window; // "device_id", or "window" of an application capture
	std::string resolved_default; // the default render endpoint when an output capture's device is "default"
};
bool operator==(const InputKey &a, const InputKey &b);

struct StoredResult {
	MonKey mon;
	InputKey input;
	InputClass cls = InputClass::Silent;
	std::string collection; // the scene collection the input is in; "" when not known
};

// The last valid result per (monitoring device, input); at most kMax. Over that, the oldest result that is not Hears
// goes first, and only when every one is Hears the oldest of all: a dropped Hears would let an input that hears the
// monitoring device count as clean (R58). to_list and from_list are what the plugin's config file keeps, oldest
// first.
class ResultStore {
public:
	static constexpr size_t kMax = 64;
	void put(const StoredResult &r); // replaces a result with the same keys, which becomes the newest
	const StoredResult *find(const MonKey &mon, const InputKey &input) const;
	void erase(const MonKey &mon, const InputKey &input);
	// Drops the results of inputs of this collection that are not among `uuids`, the inputs it has now. Results of
	// other collections, and those with no collection, stay: their inputs exist only while their collection is open.
	void prune(std::string_view collection, const std::vector<std::string> &uuids);
	const std::vector<StoredResult> &to_list() const { return items_; }
	static ResultStore from_list(const std::vector<StoredResult> &list);

private:
	std::vector<StoredResult> items_; // oldest first
};

// The leak set (R14, R31): uuids of inputs that match the monitoring device by id, plus the inputs whose stored
// result for this device says they hear it. A measurement never removes an id match; noisy and unchecked inputs
// count only through the id rule.
std::set<std::string> leak_set(const std::vector<std::string> &id_matches, const ResultStore &store, const MonKey &mon,
			       const std::vector<InputKey> &inputs);

// When a click on "Check" or "Enable" starts a check (R56, R57). Nothing else ever starts one.
enum class CheckEvent {
	CheckClicked,
	EnableClicked,
	ObsStarted,
	EarClicked,
	OutputStopped,
	CaptureSetChanged,
	MonitoringDeviceChanged,
	Tick
};
enum class OutputKind { None, Stream, Recording, ReplayBuffer, Other };
struct CheckFacts {
	CheckEvent event = CheckEvent::Tick;
	bool streaming = false; // the outputs that carry audio and are active
	bool recording = false;
	bool replay_buffer = false;
	bool other_output = false; // another plugin's output
	bool test_running = false;
};
struct CheckRequest {
	enum Kind { Nothing, Run, Blocked } kind = Nothing;
	OutputKind output = OutputKind::None; // with Blocked: the output the dock asks to stop
};
CheckRequest check_request(const CheckFacts &f);

// Whether the dock shows "the sound in OBS changed, press Check" (R60). Never while an audio output is active.
struct HintFacts {
	bool result_dropped = false;     // a capture-set or monitoring-device change made a result stop counting
	bool started_with_mixer = false; // OBS started with a mixer recognised by its device names
	bool any_own_armed = false;
	bool output_active = false;
	bool checked_since = false; // a check ran after the change or the start
};
bool hint_needed(const HintFacts &f);

// Whether the inputs that are checked or the monitoring device changed since `was` (R60): monitoring moved, or an input
// is there whose key was not (added, its device or window changed). An input that went is no change.
bool capture_set_changed(const MonKey &was_mon, const std::vector<InputKey> &was, const MonKey &mon,
			 const std::vector<InputKey> &now);
// The inputs of `now` that have a stored result for `mon`: after "Undo" or "Enable" they are the baseline the hint
// compares with (R60), so a device measured before shows no hint and an input those results miss still does.
std::vector<InputKey> covered_inputs(const ResultStore &store, const MonKey &mon, const std::vector<InputKey> &now);

// The one routing line the dock shows (R56, R57, R59-R63, R66).
enum class RoutingLine {
	Unchecked,
	Hint,
	Checking,
	Blocked,
	Clean,
	Recheck,
	LeakFix,
	LeakOnly,
	Asking,
	Routed,
	Missing,
	Noisy,
	UndoFailed
};
struct LineFacts {
	bool running = false;   // a check or "Enable" runs
	bool asking = false;    // "Enable" waits for [Play] or for the answer (R63)
	bool routed = false;    // the undo record counts
	bool missing = false;   // the routed device is not listed (R66)
	bool leak_live = false; // a live member of the leak set (R61)
	bool can_route = false; // there is a device "Enable" could move monitoring to
	bool output_active = false;
	bool hint = false;        // hint_needed
	bool noisy = false;       // an input's result is noisy (R59)
	bool untested = false;    // an input has no result for the monitoring device
	bool recheck = false;     // the user asked to check a clean or moved setup again: "Check" under its warning
	bool undo_failed = false; // OBS did not take the device of the last "Undo": a notice in place of the moved line
};
// A moved setup shows the lines that ask for a check, like any other; "Heard in" names the device it was moved to.
// "Undo" that OBS refused says so where the moved line would be; the caller ends the notice with that line (R64).
RoutingLine routing_line(const LineFacts &f);
const char *routing_line_name(RoutingLine l);

// Device names of virtual mixers and cables. Names only label and order; they never decide anything.
bool is_virtual_endpoint(std::string_view name);

// Whether an ears probe may capture this endpoint: never "default", never the monitoring device, and when
// monitoring is "default" never the default render endpoint, also when that one is not known (R69).
bool probe_allowed(std::string_view endpoint_id, std::string_view mon_id, std::string_view resolved_default);

// "Enable": the endpoints to try moving monitoring to, best first (R62, R63).
struct Endpoint {
	std::string name, id;
	bool is_bt_hf = false; // a Bluetooth Hands-Free endpoint, as far as the system tells
};
struct EarsHit {
	std::string id; // endpoint whose loopback carried the test sound sent to the monitoring device
	float gain_db = -INFINITY;
};
struct RouteFacts {
	std::vector<Endpoint> endpoints;      // what OBS lists as monitoring devices
	std::string mon_id;                   // the monitoring device, possibly "default"
	std::string default_id;               // default render endpoint, "" if unknown
	std::string comms_default_id;         // default communications endpoint
	std::vector<std::string> capture_ids; // device ids recorded by the tested inputs
	std::vector<EarsHit> ears;
};
struct Candidate {
	enum Why { Ears, Communications, SameProduct } why = Ears;
	std::string name, id;
	bool ask() const { return why != Ears; } // no measured proof the streamer hears it: the user is asked
};
inline constexpr float kEarsMinGainDb = -20.0f;
inline constexpr size_t kMaxCandidates = 3, kMaxAsks = 2;
std::vector<Candidate> rank_candidates(const RouteFacts &f);
// Why "Enable" never tries this endpoint, for the log: "no-id", "monitoring", "captured" or "hands-free"; nullptr
// when it may try it.
const char *excluded_reason(const RouteFacts &f, const Endpoint &e);

// The ears probes of "Enable" (R69): the endpoints probe_allowed lets through, except Hands-Free ones, which are never
// a candidate (excluded_reason); every one not named as a mixer or cable before every one that is (a mixer re-renders
// into a hardware endpoint, which is where the streamer hears it), each group in the listed order, at most
// kMaxEarsProbes. A probe is one loopback capture with a 4.5 s mono ring for the
// length of one check. skipped: what the cap left out.
inline constexpr size_t kMaxEarsProbes = 16;
struct EarsPlan {
	std::vector<Endpoint> probe, skipped;
};
EarsPlan plan_ears(const std::vector<Endpoint> &endpoints, std::string_view mon_id, std::string_view resolved_default);

// The profile keys "Enable" writes and "Undo" restores (R62, R64, R67).
inline constexpr const char *kAudioSection = "Audio", *kMonNameKey = "MonitoringDeviceName",
			    *kMonIdKey = "MonitoringDeviceId";
inline constexpr const char *kRecordSection = "Jeetbot", *kFromNameKey = "RoutedFromName", *kFromIdKey = "RoutedFromId",
			    *kFromHadNameKey = "RoutedFromHadName", *kFromHadIdKey = "RoutedFromHadId",
			    *kToIdKey = "RoutedToId";
struct ConfigOp {
	enum Kind { Set, Remove } kind = Set;
	std::string section, key, value;
};
// The monitoring device before the move, and whether each [Audio] key had a value of the user's.
struct AudioSnapshot {
	std::string name, id;
	bool had_name = false, had_id = false;
};
// The undo record as read from the profile's [Jeetbot] section.
struct RouteRecord {
	std::string from_name, from_id;
	bool had_name = false, had_id = false;
	std::string to_id;
};
std::vector<ConfigOp> plan_route_write(const AudioSnapshot &before, const Endpoint &to);
// What a route write records as its origin: while a record counts (a second "Enable" from a moved setup), the device
// the first one started from, so that "Undo" still goes back there; otherwise the device monitoring is on now.
AudioSnapshot route_origin(const AudioSnapshot &now, const RouteRecord &record, std::string_view current_id);
// The record counts only while monitoring is still where "Enable" put it, and only when it names the device it came
// from: "Undo" goes back there.
bool record_valid(std::string_view current_id, const RouteRecord &record);
// Nothing when the record does not count.
std::vector<ConfigOp> plan_undo(const RouteRecord &record, std::string_view current_id);
// R67: monitoring is not where "Enable" put it, so the streamer moved it: the record goes, so that it never counts
// again should monitoring come back to that device. So does a record without the device it came from. Nothing when
// there is no record or it counts.
std::vector<ConfigOp> plan_record_drop(const RouteRecord &record, std::string_view current_id);

} // namespace jbm
