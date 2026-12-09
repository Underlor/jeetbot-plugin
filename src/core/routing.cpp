#include "core/routing.hpp"

#include <algorithm>
#include <cctype>

namespace jbm {

namespace {
constexpr std::string_view kDefault = "default";

std::string lower(std::string_view s)
{
	std::string out(s);
	for (char &c : out)
		c = char(std::tolower((unsigned char)c));
	return out;
}

bool contains(std::string_view haystack, std::string_view needle)
{
	return lower(haystack).find(needle) != std::string::npos;
}

// The text in the last parentheses of a device name, without Windows' duplicate prefix "N- ":
// "Speakers (2- High Definition Audio Device)" -> "High Definition Audio Device".
std::string_view product(std::string_view name)
{
	if (name.empty() || name.back() != ')')
		return {};
	int depth = 0;
	size_t open = std::string_view::npos;
	for (size_t i = name.size(); i-- > 0;) {
		if (name[i] == ')')
			depth++;
		else if (name[i] == '(' && --depth == 0) {
			open = i;
			break;
		}
	}
	if (open == std::string_view::npos)
		return {};
	std::string_view p = name.substr(open + 1, name.size() - open - 2);
	size_t digits = 0;
	while (digits < p.size() && std::isdigit((unsigned char)p[digits]))
		digits++;
	if (digits > 0 && p.substr(digits, 2) == "- ")
		p.remove_prefix(digits + 2);
	while (!p.empty() && p.front() == ' ')
		p.remove_prefix(1);
	while (!p.empty() && p.back() == ' ')
		p.remove_suffix(1);
	return p;
}

// "Arctis Nova 7" and "Arctis Nova 7 Chat" are one product: equal, or one continues the other after a space.
bool same_product(std::string_view a, std::string_view b)
{
	if (a.empty() || b.empty())
		return false;
	if (a.size() > b.size())
		std::swap(a, b);
	return b.substr(0, a.size()) == a && (b.size() == a.size() || b[a.size()] == ' ');
}

const char *flag(bool b)
{
	return b ? "true" : "false";
}

bool hands_free(const Endpoint &e)
{
	return e.is_bt_hf || contains(e.name, "hands-free");
}
} // namespace

bool operator==(const MonKey &a, const MonKey &b)
{
	return a.id == b.id && a.resolved_default == b.resolved_default;
}

bool operator==(const InputKey &a, const InputKey &b)
{
	return a.uuid == b.uuid && a.kind == b.kind && a.device_or_window == b.device_or_window &&
	       a.resolved_default == b.resolved_default;
}

void ResultStore::put(const StoredResult &r)
{
	erase(r.mon, r.input);
	items_.push_back(r);
	while (items_.size() > kMax) { // the oldest that does not hear, never the one just added; else the oldest
		const auto last = items_.end() - 1;
		auto victim = std::find_if(items_.begin(), last,
					   [](const StoredResult &x) { return x.cls != InputClass::Hears; });
		items_.erase(victim != last ? victim : items_.begin());
	}
}

void ResultStore::erase(const MonKey &mon, const InputKey &input)
{
	items_.erase(std::remove_if(items_.begin(), items_.end(),
				    [&](const StoredResult &x) { return x.mon == mon && x.input == input; }),
		     items_.end());
}

void ResultStore::prune(std::string_view collection, const std::vector<std::string> &uuids)
{
	if (collection.empty())
		return;
	items_.erase(std::remove_if(items_.begin(), items_.end(),
				    [&](const StoredResult &x) {
					    return x.collection == collection &&
						   std::find(uuids.begin(), uuids.end(), x.input.uuid) == uuids.end();
				    }),
		     items_.end());
}

const StoredResult *ResultStore::find(const MonKey &mon, const InputKey &input) const
{
	for (const StoredResult &r : items_)
		if (r.mon == mon && r.input == input)
			return &r;
	return nullptr;
}

ResultStore ResultStore::from_list(const std::vector<StoredResult> &list)
{
	ResultStore s;
	for (const StoredResult &r : list)
		s.put(r);
	return s;
}

std::set<std::string> leak_set(const std::vector<std::string> &id_matches, const ResultStore &store, const MonKey &mon,
			       const std::vector<InputKey> &inputs)
{
	std::set<std::string> out(id_matches.begin(), id_matches.end());
	for (const InputKey &in : inputs) {
		const StoredResult *r = store.find(mon, in);
		if (r && r->cls == InputClass::Hears)
			out.insert(in.uuid);
	}
	return out;
}

CheckRequest check_request(const CheckFacts &f)
{
	CheckRequest r;
	if (f.event != CheckEvent::CheckClicked && f.event != CheckEvent::EnableClicked)
		return r; // R56: no check starts by itself
	if (f.test_running)
		return r;
	// R57: one output at a time is named; the dock names the next once that one stops
	if (f.streaming)
		r.output = OutputKind::Stream;
	else if (f.recording)
		r.output = OutputKind::Recording;
	else if (f.replay_buffer)
		r.output = OutputKind::ReplayBuffer;
	else if (f.other_output)
		r.output = OutputKind::Other;
	r.kind = r.output == OutputKind::None ? CheckRequest::Run : CheckRequest::Blocked;
	return r;
}

bool hint_needed(const HintFacts &f)
{
	if (f.output_active || f.checked_since)
		return false;
	return f.result_dropped || (f.started_with_mixer && f.any_own_armed);
}

bool capture_set_changed(const MonKey &was_mon, const std::vector<InputKey> &was, const MonKey &mon,
			 const std::vector<InputKey> &now)
{
	if (!(was_mon == mon))
		return true;
	return std::any_of(now.begin(), now.end(),
			   [&](const InputKey &k) { return std::find(was.begin(), was.end(), k) == was.end(); });
}

std::vector<InputKey> covered_inputs(const ResultStore &store, const MonKey &mon, const std::vector<InputKey> &now)
{
	std::vector<InputKey> out;
	for (const InputKey &k : now)
		if (store.find(mon, k))
			out.push_back(k);
	return out;
}

RoutingLine routing_line(const LineFacts &f)
{
	if (f.asking)
		return RoutingLine::Asking;
	if (f.running)
		return RoutingLine::Checking;
	if (f.routed && f.missing)
		return RoutingLine::Missing;
	if (f.leak_live) // the buttons of this line wait for the outputs; the dock says which to stop
		return f.can_route ? RoutingLine::LeakFix : RoutingLine::LeakOnly;
	// R57: what only a check can answer waits for the outputs; a checked setup keeps its line
	if (f.output_active && (f.untested || f.noisy))
		return RoutingLine::Blocked;
	if (f.hint)
		return RoutingLine::Hint;
	if (f.noisy)
		return RoutingLine::Noisy;
	if (f.untested)
		return RoutingLine::Unchecked;
	if (f.routed && f.undo_failed)
		return RoutingLine::UndoFailed;
	if (f.routed) // "Check again" from the dock's menu works on a moved setup too
		return f.recheck ? RoutingLine::Recheck : RoutingLine::Routed;
	return f.recheck ? RoutingLine::Recheck : RoutingLine::Clean;
}

const char *routing_line_name(RoutingLine l)
{
	switch (l) {
	case RoutingLine::Unchecked:
		return "unchecked";
	case RoutingLine::Hint:
		return "hint";
	case RoutingLine::Checking:
		return "checking";
	case RoutingLine::Blocked:
		return "blocked";
	case RoutingLine::Clean:
		return "clean";
	case RoutingLine::Recheck:
		return "recheck";
	case RoutingLine::LeakFix:
		return "leak_fix";
	case RoutingLine::LeakOnly:
		return "leak_only";
	case RoutingLine::Asking:
		return "asking";
	case RoutingLine::Routed:
		return "routed";
	case RoutingLine::Missing:
		return "missing";
	case RoutingLine::Noisy:
		return "noisy";
	case RoutingLine::UndoFailed:
		return "undo_failed";
	}
	return "?";
}

bool is_virtual_endpoint(std::string_view name)
{
	for (std::string_view v : {"steelseries sonar", "wave link", "voicemeeter", "vb-audio"})
		if (contains(name, v))
			return true;
	return false;
}

bool probe_allowed(std::string_view endpoint_id, std::string_view mon_id, std::string_view resolved_default)
{
	if (endpoint_id.empty() || endpoint_id == kDefault || endpoint_id == mon_id)
		return false;
	if (mon_id == kDefault)
		return !resolved_default.empty() && endpoint_id != resolved_default;
	return true;
}

EarsPlan plan_ears(const std::vector<Endpoint> &endpoints, std::string_view mon_id, std::string_view resolved_default)
{
	std::vector<Endpoint> allowed;
	for (const Endpoint &e : endpoints)
		if (probe_allowed(e.id, mon_id, resolved_default) && !hands_free(e))
			allowed.push_back(e);
	std::stable_partition(allowed.begin(), allowed.end(),
			      [](const Endpoint &e) { return !is_virtual_endpoint(e.name); });
	EarsPlan plan;
	for (Endpoint &e : allowed)
		(plan.probe.size() < kMaxEarsProbes ? plan.probe : plan.skipped).push_back(std::move(e));
	return plan;
}

const char *excluded_reason(const RouteFacts &f, const Endpoint &e)
{
	if (e.id.empty() || e.id == kDefault)
		return "no-id";
	if (e.id == f.mon_id || e.id == (f.mon_id == kDefault ? f.default_id : f.mon_id))
		return "monitoring";
	for (const std::string &c : f.capture_ids)
		if (c == e.id || (c == kDefault && e.id == f.default_id))
			return "captured";
	if (hands_free(e))
		return "hands-free";
	return nullptr;
}

std::vector<Candidate> rank_candidates(const RouteFacts &f)
{
	const std::string mon_endpoint = f.mon_id == kDefault ? f.default_id : f.mon_id;
	auto listed = [&](const std::string &id) -> const Endpoint * {
		for (const Endpoint &e : f.endpoints)
			if (e.id == id)
				return &e;
		return nullptr;
	};

	std::vector<Candidate> out;
	size_t asks = 0;
	auto add = [&](const Endpoint &e, Candidate::Why why) {
		if (out.size() >= kMaxCandidates || excluded_reason(f, e))
			return;
		for (const Candidate &c : out)
			if (c.id == e.id)
				return;
		Candidate c{why, e.name, e.id};
		if (c.ask()) {
			if (asks >= kMaxAsks || is_virtual_endpoint(e.name))
				return;
			asks++;
		}
		out.push_back(c);
	};

	// 1. the ears probes saw the test sound there: the streamer hears it, strongest first
	std::vector<EarsHit> ears = f.ears;
	std::stable_sort(ears.begin(), ears.end(),
			 [](const EarsHit &a, const EarsHit &b) { return a.gain_db > b.gain_db; });
	for (const EarsHit &h : ears)
		if (const Endpoint *e = listed(h.id); e && h.gain_db >= kEarsMinGainDb)
			add(*e, Candidate::Ears);
	// 2. the communications default, when it is not the console default
	if (!f.comms_default_id.empty() && f.comms_default_id != f.default_id)
		if (const Endpoint *e = listed(f.comms_default_id))
			add(*e, Candidate::Communications);
	// 3. another endpoint of the same product as the monitoring device
	const Endpoint *mon = listed(mon_endpoint);
	const std::string_view mon_product = mon ? product(mon->name) : std::string_view();
	for (const Endpoint &e : f.endpoints)
		if (same_product(mon_product, product(e.name)))
			add(e, Candidate::SameProduct);
	return out;
}

std::vector<ConfigOp> plan_route_write(const AudioSnapshot &before, const Endpoint &to)
{
	return {
		{ConfigOp::Set, kAudioSection, kMonNameKey, to.name},
		{ConfigOp::Set, kAudioSection, kMonIdKey, to.id},
		{ConfigOp::Set, kRecordSection, kFromNameKey, before.name},
		{ConfigOp::Set, kRecordSection, kFromIdKey, before.id},
		{ConfigOp::Set, kRecordSection, kFromHadNameKey, flag(before.had_name)},
		{ConfigOp::Set, kRecordSection, kFromHadIdKey, flag(before.had_id)},
		{ConfigOp::Set, kRecordSection, kToIdKey, to.id},
	};
}

AudioSnapshot route_origin(const AudioSnapshot &now, const RouteRecord &record, std::string_view current_id)
{
	if (!record_valid(current_id, record))
		return now;
	return {record.from_name, record.from_id, record.had_name, record.had_id};
}

bool record_valid(std::string_view current_id, const RouteRecord &record)
{
	return !record.to_id.empty() && !record.from_name.empty() && !record.from_id.empty() &&
	       current_id == record.to_id;
}

std::vector<ConfigOp> plan_undo(const RouteRecord &record, std::string_view current_id)
{
	if (!record_valid(current_id, record))
		return {};
	auto restore = [](const char *key, bool had, const std::string &value) {
		return had ? ConfigOp{ConfigOp::Set, kAudioSection, key, value}
			   : ConfigOp{ConfigOp::Remove, kAudioSection, key, ""};
	};
	return {
		restore(kMonNameKey, record.had_name, record.from_name),
		restore(kMonIdKey, record.had_id, record.from_id),
		{ConfigOp::Remove, kRecordSection, kFromNameKey, ""},
		{ConfigOp::Remove, kRecordSection, kFromIdKey, ""},
		{ConfigOp::Remove, kRecordSection, kFromHadNameKey, ""},
		{ConfigOp::Remove, kRecordSection, kFromHadIdKey, ""},
		{ConfigOp::Remove, kRecordSection, kToIdKey, ""},
	};
}

std::vector<ConfigOp> plan_record_drop(const RouteRecord &record, std::string_view current_id)
{
	if (record.to_id.empty() || record_valid(current_id, record))
		return {};
	return {
		{ConfigOp::Remove, kRecordSection, kFromNameKey, ""},
		{ConfigOp::Remove, kRecordSection, kFromIdKey, ""},
		{ConfigOp::Remove, kRecordSection, kFromHadNameKey, ""},
		{ConfigOp::Remove, kRecordSection, kFromHadIdKey, ""},
		{ConfigOp::Remove, kRecordSection, kToIdKey, ""},
	};
}

} // namespace jbm
