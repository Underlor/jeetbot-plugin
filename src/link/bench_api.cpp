#include "link/bench_api.hpp"

#include "obs-websocket-api.h"
#include <obs-frontend-api.h>
#include <obs.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <string>

#include "link/session.hpp"
#include "link/ui/dock.hpp"
#include "shared/log.hpp"

// Test code called by our own tests: no input hardening.

namespace jbl {

namespace {

// A service output of its own, as a multistream plugin makes one.
struct SecondOutput {
	OBSServiceAutoRelease service;
	OBSEncoderAutoRelease video;
	OBSEncoderAutoRelease audio;
	OBSEncoderAutoRelease vod_audio;
	OBSOutputAutoRelease output;

	~SecondOutput()
	{
		if (output)
			obs_output_force_stop(output);
	}
};

std::map<std::string, std::unique_ptr<SecondOutput>> g_outputs;

Session *g_session = nullptr;
obs_websocket_vendor g_vendor = nullptr;

using Command = void (*)(Session &, obs_data_t *request, obs_data_t *answer);

void state_of_outputs(obs_data_t *answer)
{
	OBSDataArrayAutoRelease array = obs_data_array_create();
	obs_enum_outputs(
		[](void *param, obs_output_t *output) {
			if (!(obs_output_get_flags(output) & OBS_OUTPUT_SERVICE))
				return true;
			OBSDataAutoRelease item = obs_data_create();
			obs_data_set_string(item, "name", obs_output_get_name(output));
			obs_data_set_bool(item, "active", obs_output_active(output));
			const char *keys[] = {"track", "second_track"};
			for (size_t i = 0; i < 2; i++)
				if (obs_encoder_t *e = obs_output_get_audio_encoder(output, i))
					obs_data_set_int(item, keys[i],
							 static_cast<long long>(obs_encoder_get_mixer_index(e)) + 1);
			obs_data_array_push_back(static_cast<obs_data_array_t *>(param), item);
			return true;
		},
		array.Get());
	obs_data_set_array(answer, "outputs", array);
}

const char *const kStatuses[] = {"not_linked", "no_microphone", "choose_microphone", "refused", "no_connection",
				 "off",        "checking",      "listening",         "muted",   "waiting"};
const char *const kWhys[] = {"denied", "expired", "no_channel", "no_answer"};

const char *status_name(Status status)
{
	return kStatuses[static_cast<int>(status)];
}

const char *why_name(AccountEvent::Why why)
{
	return kWhys[static_cast<int>(why)];
}

void sources_of(obs_data_t *answer)
{
	OBSDataArrayAutoRelease sources = obs_data_array_create();
	for (const SourceEntry &e : list_sources()) {
		OBSDataAutoRelease item = obs_data_create();
		obs_data_set_string(item, "name", e.name.c_str());
		obs_data_set_string(item, "kind", e.kind.c_str());
		obs_data_set_bool(item, "channel", e.channel);
		obs_data_array_push_back(sources, item);
	}
	obs_data_set_array(answer, "sources", sources);
}

void session_of(const SessionState &s, obs_data_t *answer)
{
	obs_data_set_bool(answer, "linked", s.linked);
	obs_data_set_bool(answer, "linking", s.linking);
	obs_data_set_string(answer, "user_code", s.user_code.c_str());
	obs_data_set_string(answer, "link_page", s.link_page.c_str());
	obs_data_set_string(answer, "link_failed", s.link_failed ? why_name(*s.link_failed) : "");
	obs_data_set_bool(answer, "disconnected", s.disconnected);
	obs_data_set_bool(answer, "saved_link", s.saved);
	obs_data_set_int(answer, "channel_id", s.channel_id);
	obs_data_set_string(answer, "channel", s.channel_name.c_str());
	obs_data_set_string(answer, "status", status_name(s.status));
	obs_data_set_string(answer, "refusal", s.refusal ? server_error_name(*s.refusal) : "");
	obs_data_set_bool(answer, "insecure", s.insecure);
	obs_data_set_bool(answer, "listen", s.listen);
	obs_data_set_int(answer, "check_left_ms", s.check_left_ms);
	obs_data_set_string(answer, "phrase", s.phrase.c_str());
	obs_data_set_string(answer, "newer_version", s.newer_version.c_str());
}

template<typename E> E named(const char *const *names, int count, const std::string &name, E otherwise)
{
	for (int i = 0; i < count; i++)
		if (name == names[i])
			return static_cast<E>(i);
	return otherwise;
}

// The state a screenshot shows: what `request` names, over an empty state of the same name of the service and the same
// microphone.
SessionState state_from(obs_data_t *request, const SessionState &now)
{
	const auto text = [request](const char *key) {
		return std::string(obs_data_get_string(request, key));
	};
	const auto flag = [request](const char *key, bool otherwise) {
		return obs_data_has_user_value(request, key) ? obs_data_get_bool(request, key) : otherwise;
	};
	SessionState s;
	s.site = now.site;
	s.mic = now.mic;
	s.linked = flag("linked", false);
	s.linking = flag("linking", false);
	s.user_code = text("user_code");
	s.link_page = text("link_page");
	if (!text("link_failed").empty())
		s.link_failed = named(kWhys, 4, text("link_failed"), AccountEvent::Why::NoAnswer);
	s.link_failure = flag("link_tls", false) ? WsClient::Open::Tls : WsClient::Open::Ok;
	s.disconnected = flag("disconnected", false);
	s.saved = flag("saved_link", true);
	s.channel_name = text("channel");
	s.status = named(kStatuses, 10, text("status"), Status::NotLinked);
	if (!text("refusal").empty())
		s.refusal = server_error(text("refusal"));
	s.insecure = flag("insecure", false);
	s.unreachable = flag("unreachable", false);
	s.listen = flag("listen", true);
	s.live = flag("live", false);
	s.check_left_ms = obs_data_get_int(request, "check_left_ms");
	s.phrase = text("phrase");
	s.newer_version = text("newer_version");
	s.mic.found = flag("mic_found", true);
	if (!text("mic_name").empty())
		s.mic.name = text("mic_name");
	s.mic.lost_at_ms = flag("mic_lost", false) ? std::optional<int64_t>(0) : std::nullopt;
	return s;
}

} // namespace

struct BenchAccess {
	static void post(Session &s, std::function<void()> fn) { s.ui_.post(std::move(fn)); }

	static void state(Session &s, obs_data_t *, obs_data_t *answer)
	{
		session_of(s.state_, answer);
		obs_data_set_bool(answer, "live", s.state_.live);
		obs_data_set_int(answer, "tracks", s.bench_.tracks);
		obs_data_set_bool(answer, "send_open", s.flag_.open());
		obs_data_set_bool(answer, "want", s.bench_.may_send);
		obs_data_set_bool(answer, "check", s.check_since_.has_value());
		obs_data_set_bool(answer, "socket", s.socket_ != nullptr);
		const MicState &m = s.mic_.state();
		obs_data_set_string(answer, "uuid", m.uuid.c_str());
		obs_data_set_string(answer, "name", m.name.c_str());
		obs_data_set_bool(answer, "found", m.found);
		obs_data_set_bool(answer, "ambiguous", m.ambiguous);
		obs_data_set_bool(answer, "lost", m.lost_at_ms.has_value());
		obs_data_set_bool(answer, "attached", s.mic_.tap().attached());
		obs_data_set_bool(answer, "silent", s.mic_.tap().silent());

		OBSDataArrayAutoRelease saved = obs_data_array_create();
		for (const SavedMic &mic : s.mic_.saved()) {
			OBSDataAutoRelease item = obs_data_create();
			obs_data_set_string(item, "uuid", mic.uuid.c_str());
			obs_data_set_string(item, "name", mic.name.c_str());
			obs_data_array_push_back(saved, item);
		}
		obs_data_set_array(answer, "saved", saved);
		sources_of(answer);
		state_of_outputs(answer);
	}

	static void dock(Session &, obs_data_t *, obs_data_t *answer) { dock_bench_info(answer); }

	static void dock_show(Session &, obs_data_t *request, obs_data_t *)
	{
		dock_bench_show(obs_data_get_bool(request, "show"));
	}

	// Puts a state on the dock that the test names field by field: from now on the session looks at nothing, until
	// link_freeze takes that off.
	static void show(Session &s, obs_data_t *request, obs_data_t *)
	{
		s.bench_.frozen = true;
		s.state_ = state_from(request, s.state_);
		s.changed();
	}

	// Takes everything out of the ring and says what was in it. Only without a socket, which reads the ring itself.
	static void ring(Session &s, obs_data_t *, obs_data_t *answer)
	{
		long long samples = 0, silent = 0, sound = 0;
		double peak = 0;
		Frame frame;
		while (!s.socket_ && s.retired_.empty() && s.ring_.pop(frame)) {
			samples += frame.n;
			if (frame.silent)
				silent += frame.n;
			for (uint16_t i = 0; i < frame.n; i++) {
				const double v = std::fabs(static_cast<double>(frame.s[i]));
				peak = std::max(peak, v);
				if (v > 0)
					sound++;
			}
		}
		obs_data_set_int(answer, "samples", samples);
		obs_data_set_int(answer, "silent_samples", silent);
		obs_data_set_int(answer, "sound_samples", sound);
		obs_data_set_double(answer, "peak", peak);
		obs_data_set_int(answer, "dropped", static_cast<long long>(s.ring_.dropped()));
		obs_data_set_int(answer, "rate", MicTap::sample_rate());
	}

	// The tap and the gate alone: from now on no account and no server, and this says what to listen for.
	static void mode(Session &s, obs_data_t *request, obs_data_t *)
	{
		s.bench_.offline = true;
		s.config_.listen = obs_data_get_bool(request, "listen");
		s.check_since_.reset();
		if (obs_data_get_bool(request, "check"))
			s.check_since_ = s.now_ms();
		s.look();
	}

	// With `on`, one more look and then none until it is taken off.
	static void freeze(Session &s, obs_data_t *request, obs_data_t *)
	{
		s.bench_.frozen = false;
		s.look();
		s.bench_.frozen = obs_data_get_bool(request, "on");
	}

	static void choose(Session &s, obs_data_t *request, obs_data_t *answer)
	{
		OBSSourceAutoRelease source = obs_get_source_by_name(obs_data_get_string(request, "source"));
		obs_data_set_bool(answer, "chosen", source && s.choose_mic(obs_source_get_uuid(source)));
	}

	// What the user does: "link", "cancel", "unlink", "switch" (with `on`), "check", "relink".
	static void action(Session &s, obs_data_t *request, obs_data_t *)
	{
		const std::string name = obs_data_get_string(request, "action");
		if (name == "link")
			s.link();
		else if (name == "cancel")
			s.cancel_link();
		else if (name == "unlink")
			s.unlink();
		else if (name == "switch")
			s.set_listen(obs_data_get_bool(request, "on"));
		else if (name == "check")
			s.check();
		else if (name == "relink") { // faster than the account thread can answer the first one
			s.unlink();
			s.link();
		}
	}

	// Moves the session's clock forward.
	static void advance(Session &s, obs_data_t *request, obs_data_t *)
	{
		s.bench_.skew_ms += obs_data_get_int(request, "ms");
		s.look();
	}

	// action: "start" (made first when there is none), "stop", "remove".
	static void output(Session &, obs_data_t *request, obs_data_t *answer);
	static void push_to_talk(Session &, obs_data_t *request, obs_data_t *)
	{
		OBSSourceAutoRelease source = obs_get_source_by_name(obs_data_get_string(request, "source"));
		if (source)
			obs_source_enable_push_to_talk(source, obs_data_get_bool(request, "on"));
	}

	// Puts a source on a global output channel, as Settings -> Audio does with a device; no source clears it.
	static void channel(Session &s, obs_data_t *request, obs_data_t *)
	{
		OBSSourceAutoRelease source = obs_get_source_by_name(obs_data_get_string(request, "source"));
		obs_set_output_source(static_cast<uint32_t>(obs_data_get_int(request, "channel")), source);
		s.look();
	}
};

namespace {

std::unique_ptr<SecondOutput> make_output(const std::string &name, obs_data_t *request)
{
	auto out = std::make_unique<SecondOutput>();
	OBSDataAutoRelease service = obs_data_create();
	obs_data_set_string(service, "server", obs_data_get_string(request, "server"));
	obs_data_set_string(service, "key", obs_data_get_string(request, "key"));
	out->service = obs_service_create("rtmp_custom", name.c_str(), service, nullptr);
	out->output = obs_output_create("rtmp_output", name.c_str(), nullptr, nullptr);
	obs_output_set_service(out->output, out->service);

	OBSDataAutoRelease video = obs_data_create();
	obs_data_set_string(video, "preset", "ultrafast");
	obs_data_set_int(video, "bitrate", 500);
	out->video = obs_video_encoder_create("obs_x264", name.c_str(), video, nullptr);
	obs_encoder_set_video(out->video, obs_get_video());
	obs_output_set_video_encoder(out->output, out->video);

	const auto add_audio = [&](OBSEncoderAutoRelease &encoder, size_t index, long long track) {
		encoder = obs_audio_encoder_create("ffmpeg_aac", name.c_str(), nullptr, static_cast<size_t>(track - 1),
						   nullptr);
		obs_encoder_set_audio(encoder, obs_get_audio());
		obs_output_set_audio_encoder(out->output, encoder, index);
	};
	add_audio(out->audio, 0, obs_data_get_int(request, "track"));
	if (obs_data_get_int(request, "vod_track"))
		add_audio(out->vod_audio, 1, obs_data_get_int(request, "vod_track"));
	obs_output_set_delay(out->output, static_cast<uint32_t>(obs_data_get_int(request, "delay")),
			     OBS_OUTPUT_DELAY_PRESERVE);
	return out;
}

} // namespace

void BenchAccess::output(Session &, obs_data_t *request, obs_data_t *answer)
{
	const std::string name = obs_data_get_string(request, "name");
	const std::string action = obs_data_get_string(request, "action");
	if (action == "start") {
		auto &out = g_outputs[name];
		if (!out)
			out = make_output(name, request);
		obs_data_set_bool(answer, "started", obs_output_start(out->output));
	} else if (action == "stop") {
		obs_output_stop(g_outputs.at(name)->output);
	} else {
		g_outputs.erase(name);
	}
}

namespace {

struct Request {
	const char *name;
	Command command;
};

Request g_requests[] = {{"link_state", BenchAccess::state},         {"link_dock", BenchAccess::dock},
			{"link_dock_show", BenchAccess::dock_show}, {"link_show", BenchAccess::show},
			{"link_ring", BenchAccess::ring},           {"link_mode", BenchAccess::mode},
			{"link_freeze", BenchAccess::freeze},       {"link_choose", BenchAccess::choose},
			{"link_action", BenchAccess::action},       {"link_advance", BenchAccess::advance},
			{"link_output", BenchAccess::output},       {"link_push_to_talk", BenchAccess::push_to_talk},
			{"link_channel", BenchAccess::channel}};

// Requests run on obs-websocket's threads: the command runs on T-UI and this thread waits for it.
void on_request(obs_data_t *request, obs_data_t *response, void *param)
{
	const Command command = static_cast<Request *>(param)->command;
	auto promise = std::make_shared<std::promise<OBSData>>();
	std::future<OBSData> result = promise->get_future();
	obs_data_addref(request);
	OBSDataAutoRelease held = request;
	BenchAccess::post(*g_session, [command, promise, data = OBSData(held.Get())] {
		OBSDataAutoRelease answer = obs_data_create();
		command(*g_session, data, answer);
		promise->set_value(OBSData(answer.Get()));
	});
	if (result.wait_for(std::chrono::seconds(10)) != std::future_status::ready)
		return;
	obs_data_apply(response, result.get());
}

// No output of ours may be left running when OBS closes, and at our unload obs-websocket may already be gone.
void on_frontend(enum obs_frontend_event event, void *)
{
	if (event == OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN || event == OBS_FRONTEND_EVENT_EXIT)
		g_outputs.clear();
	if (event != OBS_FRONTEND_EVENT_EXIT || !g_vendor)
		return;
	for (const Request &r : g_requests)
		obs_websocket_vendor_unregister_request(g_vendor, r.name);
	g_vendor = nullptr;
}

} // namespace

void bench_load(Session &session)
{
	g_session = &session;
	obs_frontend_add_event_callback(on_frontend, nullptr);
}

void bench_register()
{
	if (!g_session)
		return;
	g_vendor = obs_websocket_register_vendor("jeetbot_link_bench");
	if (!g_vendor) {
		jb_log(LOG_WARNING, "bench interface not registered: obs-websocket is not available");
		return;
	}
	for (Request &r : g_requests)
		obs_websocket_vendor_register_request(g_vendor, r.name, on_request, &r);
	jb_log(LOG_INFO, "bench interface registered");
}

void bench_unload()
{
	obs_frontend_remove_event_callback(on_frontend, nullptr);
	g_outputs.clear();
	g_session = nullptr;
}

} // namespace jbl
