#include "link/obs/bench_api.hpp"

#include "obs-websocket-api.h"
#include <obs.hpp>
#include <util/platform.h>

#include <QtCore/QTimer>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <string>

#include "link/core/decide.hpp"
#include "link/core/ring.hpp"
#include "link/core/send_flag.hpp"
#include "link/obs/events.hpp"
#include "link/obs/live_gate.hpp"
#include "link/obs/sources.hpp"
#include "shared/dispatcher_qt.hpp"
#include "shared/log.hpp"

// Test code called by our own tests: no input hardening.

namespace jbl {

namespace {

constexpr int kTickMs = 1000;

int64_t now_ms()
{
	return static_cast<int64_t>(os_gettime_ns() / 1000000);
}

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

// One look: the outputs, the microphone, then the decision of link/core, applied. What it listens for is set by the
// bench in place of an account and a switch.
struct Harness {
	SpscRing ring;
	SendFlag flag;
	Mic mic{ring};
	QtDispatcher ui;
	Events events{ui,
		      {[this] { look(); }, [this] { mic.suspend(now_ms()); }, [this] { mic.resume(now_ms()); },
		       [this] { shutdown(); },
		       [this](obs_source_t *source) {
			       mic.source_destroyed(source);
		       }}};
	LiveGate gate{flag, [this] {
			      events.request_look();
		      }};
	QTimer tick;
	std::map<std::string, std::unique_ptr<SecondOutput>> outputs;
	LiveState live;
	Decision decision;
	bool listen = false;
	bool check = false;
	bool frozen = false; // no look at all: what still changes is done by the handlers alone
	bool closing = false;

	void start()
	{
		events.start();
		QObject::connect(&tick, &QTimer::timeout, &ui, [this] { look(); });
		tick.start(kTickMs);
	}

	void look()
	{
		if (frozen || closing)
			return;
		const uint64_t cuts = flag.cuts();
		live = gate.poll();
		const int64_t now = now_ms();
		mic.refresh(now);

		Facts f;
		f.linked = true;
		f.enabled = listen;
		f.source_found = mic.state().found;
		f.source_ambiguous = mic.state().ambiguous;
		f.live = live.live;
		f.muted = mic.tap().silent();
		f.source_lost_at_ms = mic.state().lost_at_ms;
		f.check_left_ms = check ? kCheckMs : 0;
		f.sock = Sock::Listening;
		f.now_ms = now;
		decision = decide(f);
		if (decision.end_check)
			check = false;

		mic.tap().set_tracks(live.live ? live.tracks : check ? kAnyTrack : 0);
		mic.listen(decision.want_socket);
		flag.set(decision.may_send, cuts);
	}

	void shutdown()
	{
		closing = true;
		tick.stop();
		flag.cut();
		mic.listen(false);
		gate.stop();
		outputs.clear();
	}

	// The tap leaves its source while the source_destroy handler is still there.
	~Harness()
	{
		shutdown();
		events.stop();
	}
};

std::unique_ptr<Harness> g_harness;
obs_websocket_vendor g_vendor = nullptr;

using Command = void (*)(Harness &, obs_data_t *request, obs_data_t *answer);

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

void state(Harness &h, obs_data_t *, obs_data_t *answer)
{
	obs_data_set_bool(answer, "live", h.live.live);
	obs_data_set_int(answer, "tracks", h.live.tracks);
	obs_data_set_bool(answer, "send_open", h.flag.open());
	obs_data_set_bool(answer, "want", h.decision.want_socket);
	obs_data_set_bool(answer, "check", h.check);
	const MicState &m = h.mic.state();
	obs_data_set_string(answer, "uuid", m.uuid.c_str());
	obs_data_set_string(answer, "name", m.name.c_str());
	obs_data_set_bool(answer, "found", m.found);
	obs_data_set_bool(answer, "ambiguous", m.ambiguous);
	obs_data_set_bool(answer, "lost", m.lost_at_ms.has_value());
	obs_data_set_bool(answer, "attached", h.mic.tap().attached());
	obs_data_set_bool(answer, "silent", h.mic.tap().silent());

	OBSDataArrayAutoRelease saved = obs_data_array_create();
	for (const SavedMic &s : h.mic.saved()) {
		OBSDataAutoRelease item = obs_data_create();
		obs_data_set_string(item, "uuid", s.uuid.c_str());
		obs_data_set_string(item, "name", s.name.c_str());
		obs_data_array_push_back(saved, item);
	}
	obs_data_set_array(answer, "saved", saved);

	OBSDataArrayAutoRelease sources = obs_data_array_create();
	for (const SourceEntry &e : list_sources()) {
		OBSDataAutoRelease item = obs_data_create();
		obs_data_set_string(item, "name", e.name.c_str());
		obs_data_set_string(item, "kind", e.kind.c_str());
		obs_data_set_bool(item, "channel", e.channel);
		obs_data_array_push_back(sources, item);
	}
	obs_data_set_array(answer, "sources", sources);
	state_of_outputs(answer);
}

// Takes everything out of the ring and says what was in it.
void ring(Harness &h, obs_data_t *, obs_data_t *answer)
{
	long long samples = 0, silent = 0, sound = 0;
	double peak = 0;
	Frame frame;
	while (h.ring.pop(frame)) {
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
	obs_data_set_int(answer, "dropped", static_cast<long long>(h.ring.dropped()));
	obs_data_set_int(answer, "rate", MicTap::sample_rate());
}

void mode(Harness &h, obs_data_t *request, obs_data_t *)
{
	h.listen = obs_data_get_bool(request, "listen");
	h.check = obs_data_get_bool(request, "check");
	h.look();
}

// With `on`, one more look and then none until it is taken off.
void freeze(Harness &h, obs_data_t *request, obs_data_t *)
{
	h.frozen = false;
	h.look();
	h.frozen = obs_data_get_bool(request, "on");
}

void choose(Harness &h, obs_data_t *request, obs_data_t *answer)
{
	OBSSourceAutoRelease source = obs_get_source_by_name(obs_data_get_string(request, "source"));
	obs_data_set_bool(answer, "chosen", source && h.mic.choose(obs_source_get_uuid(source)));
	h.look();
}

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

// action: "start" (made first when there is none), "stop", "remove".
void output(Harness &h, obs_data_t *request, obs_data_t *answer)
{
	const std::string name = obs_data_get_string(request, "name");
	const std::string action = obs_data_get_string(request, "action");
	if (action == "start") {
		auto &out = h.outputs[name];
		if (!out)
			out = make_output(name, request);
		obs_data_set_bool(answer, "started", obs_output_start(out->output));
	} else if (action == "stop") {
		obs_output_stop(h.outputs.at(name)->output);
	} else {
		h.outputs.erase(name);
	}
}

void push_to_talk(Harness &, obs_data_t *request, obs_data_t *)
{
	OBSSourceAutoRelease source = obs_get_source_by_name(obs_data_get_string(request, "source"));
	if (source)
		obs_source_enable_push_to_talk(source, obs_data_get_bool(request, "on"));
}

// Puts a source on a global output channel, as Settings -> Audio does with a device; no source clears it.
void channel(Harness &h, obs_data_t *request, obs_data_t *)
{
	OBSSourceAutoRelease source = obs_get_source_by_name(obs_data_get_string(request, "source"));
	obs_set_output_source(static_cast<uint32_t>(obs_data_get_int(request, "channel")), source);
	h.look();
}

struct Request {
	const char *name;
	Command command;
};

Request g_requests[] = {{"link_state", state},
			{"link_ring", ring},
			{"link_mode", mode},
			{"link_freeze", freeze},
			{"link_choose", choose},
			{"link_output", output},
			{"link_push_to_talk", push_to_talk},
			{"link_channel", channel}};

// Requests run on obs-websocket's threads: the command runs on T-UI and this thread waits for it.
void on_request(obs_data_t *request, obs_data_t *response, void *param)
{
	const Command command = static_cast<Request *>(param)->command;
	auto promise = std::make_shared<std::promise<OBSData>>();
	std::future<OBSData> result = promise->get_future();
	obs_data_addref(request);
	OBSDataAutoRelease held = request;
	g_harness->ui.post([command, promise, data = OBSData(held.Get())] {
		OBSDataAutoRelease answer = obs_data_create();
		command(*g_harness, data, answer);
		promise->set_value(OBSData(answer.Get()));
	});
	if (result.wait_for(std::chrono::seconds(10)) != std::future_status::ready)
		return;
	obs_data_apply(response, result.get());
}

} // namespace

void bench_load()
{
	g_harness = std::make_unique<Harness>();
	g_harness->start();
}

void bench_register()
{
	if (!g_harness)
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
	if (g_vendor)
		for (const Request &r : g_requests)
			obs_websocket_vendor_unregister_request(g_vendor, r.name);
	g_vendor = nullptr;
	g_harness.reset();
}

} // namespace jbl
