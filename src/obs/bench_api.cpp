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

#include "obs/bench_api.hpp"

#include "obs-websocket-api.h"
#include <obs-frontend-api.h>
#include <obs.hpp>

#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/gain.hpp"
#include "obs/bench_hooks.hpp"
#include "shared/log.hpp"

// Test code called by our own tests: no input hardening. The refusals come from plan_action.

namespace {

// Requests run on obs-websocket's threads and unregister runs on T-UI at unload, so a request takes the mutex to
// use the pointers. It holds it only for a post or a snapshot copy, never while it waits for T-UI. Calls posted
// to T-UI read them without it: unregister runs on T-UI too.
std::mutex g_mutex;
Controller *g_controller = nullptr;
Router *g_router = nullptr;
ReconcileDispatcher *g_ui = nullptr;
obs_websocket_vendor g_vendor = nullptr;

const char *const kRequests[] = {"monitor_get_state", "monitor_set_source", "test_set_monitoring_device",
				 "monitor_resync",    "test_pause",         "test_set_tick",
				 "monitor_check",     "monitor_route",      "monitor_route_undo",
				 "monitor_recheck",   "test_answer"};

struct Outcome {
	bool ok = false;
	std::string error;
};

// Runs fn on T-UI and waits for it. The websocket thread holds no libobs lock and T-UI never waits for it.
Outcome run_on_ui(std::function<Outcome()> fn)
{
	auto promise = std::make_shared<std::promise<Outcome>>();
	std::future<Outcome> result = promise->get_future();
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		if (!g_ui)
			return {false, "unloaded"};
		g_ui->post([promise, fn = std::move(fn)] { promise->set_value(fn()); });
	}
	if (result.wait_for(std::chrono::seconds(10)) != std::future_status::ready)
		return {false, "timeout"};
	try {
		return result.get();
	} catch (const std::future_error &) { // the dispatcher dropped the call at unload
		return {false, "timeout"};
	}
}

void answer(obs_data_t *response, const Outcome &o)
{
	obs_data_set_bool(response, "ok", o.ok);
	if (!o.ok)
		obs_data_set_string(response, "error", o.error.c_str());
}

const char *state_name(jbm::RowState s)
{
	switch (s) {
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
	case jbm::RowState::NeedsSetup:
		return "needs_setup";
	case jbm::RowState::Hidden:
		break;
	}
	return "hidden";
}

// The names the buttons answer with when an output is in the way.
const char *output_name(jbm::OutputKind k)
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

void get_state(obs_data_t *, obs_data_t *response, void *)
{
	std::shared_ptr<const Snapshot> snap;
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		if (g_controller)
			snap = g_controller->snapshot();
	}
	if (!snap) {
		answer(response, {false, "unloaded"});
		return;
	}

	OBSDataAutoRelease device = obs_data_create();
	obs_data_set_string(device, "name", snap->device_name.c_str());
	obs_data_set_string(device, "id", snap->device_id.c_str());
	obs_data_set_obj(response, "device", device);

	OBSDataAutoRelease conflict = obs_data_create();
	obs_data_set_bool(conflict, "active", snap->conflict);
	obs_data_set_string(conflict, "source", snap->conflict_source.c_str());
	obs_data_set_obj(response, "conflict", conflict);

	obs_data_set_bool(response, "unrouted_unheard", snap->unrouted_unheard);

	// The routing line, as the dock shows it.
	const RoutingView &rv = snap->routing;
	obs_data_set_string(response, "routing", jbm::routing_line_name(rv.line));
	obs_data_set_string(response, "blocked_by", output_name(rv.blocked_by));
	obs_data_set_bool(response, "can_route", rv.can_route);
	obs_data_set_string(response, "ask",
			    rv.line != jbm::RoutingLine::Asking ? ""
			    : rv.ask_answer                     ? "answer"
								: "play");
	obs_data_set_bool(response, "ask_playing", rv.ask_playing);
	obs_data_set_bool(response, "routed", rv.routed);
	obs_data_set_string(response, "route_device", rv.route_device.c_str());
	obs_data_set_string(response, "noisy_input", rv.noisy_input.c_str());
	obs_data_set_string(response, "untested_input", rv.untested_input.c_str());
	obs_data_set_bool(response, "untested_filter", rv.untested_filter);
	obs_data_set_bool(response, "stock_note", rv.stock_note);

	OBSDataArrayAutoRelease sources = obs_data_array_create();
	for (const RowView &r : snap->rows) {
		OBSDataAutoRelease item = obs_data_create();
		obs_data_set_string(item, "uuid", r.uuid.c_str());
		obs_data_set_string(item, "name", r.name.c_str());
		obs_data_set_string(item, "state", state_name(r.row));
		if (r.shown_db > jbm::kMinDb) // at or below it the key is absent: null, what the dock shows as -inf
			obs_data_set_double(item, "db", r.shown_db);
		obs_data_set_bool(item, "muted", r.muted);
		obs_data_set_bool(item, "can_enter_own", r.can_enter_own);
		obs_data_set_bool(item, "am_filter", r.am_filter);
		obs_data_array_push_back(sources, item);
	}
	obs_data_set_array(response, "sources", sources);
}

struct SetRequest {
	std::string source;
	std::string state; // empty: not given
	bool has_db = false, has_muted = false;
	float db = 0;
	bool muted = false;
};

const RowView *find_row(const Snapshot &snap, const std::string &key)
{
	for (const RowView &r : snap.rows)
		if (r.uuid == key)
			return &r;
	for (const RowView &r : snap.rows)
		if (r.name == key)
			return &r;
	return nullptr;
}

bool owns(jbm::RowState s)
{
	return s == jbm::RowState::Own || s == jbm::RowState::OwnMuted || s == jbm::RowState::OwnBlocked;
}

std::vector<jbm::UserAction> actions_for(const SetRequest &req, const RowView &row)
{
	std::vector<jbm::UserAction> out;
	auto add = [&out](jbm::UserAction::Kind kind, float db = 0, bool muted = false) {
		jbm::UserAction a;
		a.kind = kind;
		a.db = db;
		a.muted = muted;
		out.push_back(a);
	};
	if (req.state == "own") {
		if (row.row == jbm::RowState::Stock)
			add(jbm::UserAction::SetLevel, req.has_db ? req.db : row.shown_db);
		else if (!owns(row.row))
			add(jbm::UserAction::ToggleEar);
	} else if (req.state == "off") {
		if (row.row != jbm::RowState::Off)
			add(jbm::UserAction::ToggleEar);
	} else if (req.state == "stock") {
		add(jbm::UserAction::UseStock);
	}
	if (req.has_db)
		add(jbm::UserAction::SetLevel, req.db);
	if (req.has_muted)
		add(jbm::UserAction::SetMuted, 0, req.muted);
	return out;
}

// On T-UI. Stops at the first action plan_action does not accept and answers with its error.
Outcome set_source_on_ui(const SetRequest &req)
{
	if (!g_controller)
		return {false, "unloaded"};
	const auto snap = g_controller->snapshot();
	const RowView *row = find_row(*snap, req.source);
	if (!row)
		return {false, "not_listed"};
	const std::string uuid = row->uuid;
	for (const jbm::UserAction &a : actions_for(req, *row)) {
		const jbm::ActionPlan plan = g_controller->user_action(uuid, a, "bench");
		if (!plan.ok)
			return {false, plan.error ? plan.error : "refused"};
	}
	return {true, ""};
}

void set_source(obs_data_t *request, obs_data_t *response, void *)
{
	SetRequest req;
	req.source = obs_data_get_string(request, "source");
	if (obs_data_has_user_value(request, "state"))
		req.state = obs_data_get_string(request, "state");
	if (obs_data_has_user_value(request, "db")) {
		req.has_db = true;
		req.db = static_cast<float>(obs_data_get_double(request, "db"));
	}
	if (obs_data_has_user_value(request, "muted")) {
		req.has_muted = true;
		req.muted = obs_data_get_bool(request, "muted");
	}
	answer(response, run_on_ui([req] { return set_source_on_ui(req); }));
}

void resync(obs_data_t *, obs_data_t *response, void *)
{
	answer(response, run_on_ui([] {
		       if (!g_controller)
			       return Outcome{false, "unloaded"};
		       g_controller->resync();
		       return Outcome{true, ""};
	       }));
}

void set_monitoring_device(obs_data_t *request, obs_data_t *response, void *)
{
	// R25: no obs-websocket request changes the monitoring device
	const std::string name = obs_data_get_string(request, "name");
	const std::string id = obs_data_get_string(request, "id");
	answer(response, run_on_ui([name, id] {
		       if (!g_controller)
			       return Outcome{false, "unloaded"};
		       obs_set_audio_monitoring_device(name.c_str(), id.c_str());
		       g_controller->reconcile_all();
		       return Outcome{true, ""};
	       }));
}

void test_pause(obs_data_t *request, obs_data_t *response, void *)
{
	const bool known = bench_set_pause(obs_data_get_string(request, "point"),
					   static_cast<int>(obs_data_get_int(request, "ms")));
	answer(response, {known, "unknown_point"});
}

void test_set_tick(obs_data_t *request, obs_data_t *response, void *)
{
	const int ms = static_cast<int>(obs_data_get_int(request, "ms"));
	answer(response, run_on_ui([ms] {
		       if (!g_ui)
			       return Outcome{false, "unloaded"};
		       g_ui->set_tick_ms(ms);
		       return Outcome{true, ""};
	       }));
}

// The routing buttons: the answer is "" (ok) or why the button did nothing.
void router_button(obs_data_t *response, std::string (*press)(Router &))
{
	answer(response, run_on_ui([press] {
		       if (!g_router)
			       return Outcome{false, "unloaded"};
		       const std::string why = press(*g_router);
		       return Outcome{why.empty(), why};
	       }));
}

void check(obs_data_t *, obs_data_t *response, void *)
{
	router_button(response, [](Router &r) { return r.check(); });
}

void route(obs_data_t *, obs_data_t *response, void *)
{
	router_button(response, [](Router &r) { return r.route(); });
}

void route_undo(obs_data_t *, obs_data_t *response, void *)
{
	router_button(response, [](Router &r) { return r.undo(); });
}

// "Check again" of the dock's "⋯" menu: on brings back the band with "Check", off takes it away.
void recheck(obs_data_t *request, obs_data_t *response, void *)
{
	const bool on = obs_data_get_bool(request, "on");
	answer(response, run_on_ui([on] {
		       if (!g_router)
			       return Outcome{false, "unloaded"};
		       g_router->recheck(on);
		       return Outcome{true, ""};
	       }));
}

// The ask step: presses [Play] when it waits for that, then [Yes] or [No].
void test_answer(obs_data_t *request, obs_data_t *response, void *)
{
	const bool heard = obs_data_get_bool(request, "heard");
	answer(response, run_on_ui([heard] {
		       if (!g_router)
			       return Outcome{false, "unloaded"};
		       if (g_router->step() == Router::Step::AskPlay && !g_router->play())
			       return Outcome{false, "not_played"};
		       return g_router->answer(heard) ? Outcome{true, ""} : Outcome{false, "not_asking"};
	       }));
}

// At our unload obs-websocket may already be gone.
void on_frontend(enum obs_frontend_event event, void *)
{
	if (event != OBS_FRONTEND_EVENT_EXIT || !g_vendor)
		return;
	for (const char *request : kRequests)
		obs_websocket_vendor_unregister_request(g_vendor, request);
	g_vendor = nullptr;
}

} // namespace

void bench_api_register(Controller &controller, Router &router, ReconcileDispatcher &ui)
{
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		g_controller = &controller;
		g_router = &router;
		g_ui = &ui;
	}
	obs_websocket_vendor vendor = g_vendor = obs_websocket_register_vendor("jeetbot_bench");
	if (!vendor) {
		jb_log(LOG_WARNING, "bench interface not registered: obs-websocket is not available");
		return;
	}
	obs_websocket_vendor_register_request(vendor, "monitor_get_state", get_state, nullptr);
	obs_websocket_vendor_register_request(vendor, "monitor_set_source", set_source, nullptr);
	obs_websocket_vendor_register_request(vendor, "monitor_resync", resync, nullptr);
	obs_websocket_vendor_register_request(vendor, "test_set_monitoring_device", set_monitoring_device, nullptr);
	obs_websocket_vendor_register_request(vendor, "test_pause", test_pause, nullptr);
	obs_websocket_vendor_register_request(vendor, "test_set_tick", test_set_tick, nullptr);
	obs_websocket_vendor_register_request(vendor, "monitor_check", check, nullptr);
	obs_websocket_vendor_register_request(vendor, "monitor_route", route, nullptr);
	obs_websocket_vendor_register_request(vendor, "monitor_route_undo", route_undo, nullptr);
	obs_websocket_vendor_register_request(vendor, "monitor_recheck", recheck, nullptr);
	obs_websocket_vendor_register_request(vendor, "test_answer", test_answer, nullptr);
	obs_frontend_add_event_callback(on_frontend, nullptr);
	jb_log(LOG_INFO, "bench interface registered");
}

void bench_api_unregister()
{
	obs_frontend_remove_event_callback(on_frontend, nullptr);
	// A request that comes after this finds nothing to use, whatever obs-websocket still runs.
	std::lock_guard<std::mutex> lock(g_mutex);
	g_controller = nullptr;
	g_router = nullptr;
	g_ui = nullptr;
}
