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

#include "obs/selftest.hpp"

#include <util/platform.h>

#include <algorithm>
#include <cmath>

#include "core/marker.hpp"
#include "obs/bench_hooks.hpp"
#include "obs/conflict_watch.hpp"
#include "obs/default_device.hpp"
#include "obs/outputs.hpp"
#include "obs/twin.hpp"
#include "shared/log.hpp"

namespace {

constexpr float kPreRollSeconds = 0.5f;  // the backgrounds are measured over this before the marker
constexpr float kCopyWaitSeconds = 1.5f; // the longest the marker waits for the copies' sound
constexpr float kRingSeconds = 6.0f;     // pre-roll, the wait for copies, marker and tail, with room for late callbacks
constexpr float kSlackSeconds = 0.25f;   // waited after the tail: a source delivers its audio a little after its stamp
// The least of a copy's sound its background is measured over; the marker waits for it within kCopyWaitSeconds.
constexpr float kCopyBackgroundSeconds = 0.25f;
constexpr size_t kChunkFrames = 1024;
constexpr float kFadeSeconds = 0.01f;       // the fade-out written when the test stops early
constexpr uint64_t kAheadNs = 100000000;    // stamped ahead like the twin's chunks (tap_cb.cpp)
constexpr uint64_t kSleepStepNs = 20000000; // a wait looks at the stop flag this often
#ifdef _WIN32
constexpr float kLeadSeconds = jbm::kMarkerLeadSeconds;
#else
constexpr float kLeadSeconds = 0.0f;
#endif

const char *class_name(jbm::InputClass c)
{
	switch (c) {
	case jbm::InputClass::Hears:
		return "hears";
	case jbm::InputClass::Clean:
		return "clean";
	case jbm::InputClass::Silent:
		return "silent";
	case jbm::InputClass::Noisy:
		return "noisy";
	}
	return "?";
}

std::vector<jbm::Endpoint> listed_endpoints()
{
	std::vector<jbm::Endpoint> out;
	obs_enum_audio_monitoring_devices(
		[](void *param, const char *name, const char *id) {
			if (name && id)
				static_cast<std::vector<jbm::Endpoint> *>(param)->push_back({name, id, false});
			return true;
		},
		&out);
	return out;
}

// An enabled audio filter on the source: its capture callback gets the sound after that filter. A noise gate or a
// noise suppression that hears a mixer's stream bus stays closed for the quiet test sound and lets real content
// through (R58), so such an input is measured before its filters.
bool has_audio_filter(obs_source_t *src)
{
	bool any = false;
	obs_source_enum_filters(
		src,
		[](obs_source_t *, obs_source_t *filter, void *param) {
			if (obs_source_enabled(filter) && (obs_source_get_output_flags(filter) & OBS_SOURCE_AUDIO))
				*static_cast<bool *>(param) = true;
		},
		&any);
	return any;
}

// A private copy of an input, of the same kind and with the same settings, without its filters: it hears what the
// input hears before them. nullptr where no copy of that kind is made (capture_copy_allowed), and for an output
// capture whose copy would capture the monitoring device: like an ears probe, such a copy would take OBS's
// deduplication slot (R69). An output capture of "default" is copied on the endpoint "default" is now.
obs_source_t *filterless_copy(obs_source_t *src, bool output_device, const jbm::MonKey &mon)
{
	const char *kind = obs_source_get_id(src);
	if (!kind || !capture_copy_allowed(kind))
		return nullptr;
	obs_data_t *settings = obs_data_create();
	obs_data_t *orig = obs_source_get_settings(src);
	obs_data_apply(settings, orig);
	obs_data_release(orig);
	if (output_device) {
		std::string endpoint = endpoint_of_capture_id(obs_data_get_string(settings, "device_id"));
		if (endpoint == "default")
			endpoint = default_render_device_id();
		if (!jbm::probe_allowed(endpoint, mon.id, mon.resolved_default)) {
			obs_data_release(settings);
			return nullptr;
		}
		obs_data_set_string(settings, "device_id", capture_id_of_endpoint(endpoint).c_str());
	}
	obs_source_t *copy = obs_source_create_private(kind, "Jeetbot check copy", settings);
	obs_data_release(settings);
	return copy;
}

float rms_db(const float *p, size_t n)
{
	if (n == 0)
		return -INFINITY;
	double sum = 0;
	for (size_t i = 0; i < n; i++)
		sum += double(p[i]) * p[i];
	return float(10.0 * std::log10(sum / double(n) + 1e-30));
}

} // namespace

std::vector<jbm::Endpoint> monitoring_endpoints()
{
	std::vector<jbm::Endpoint> out = listed_endpoints();
	for (jbm::Endpoint &e : out)
		e.is_bt_hf = endpoint_is_bt_hf(e.id);
	return out;
}

bool monitoring_listed(const std::string &id)
{
	if (id == "default")
		return true;
	for (const jbm::Endpoint &e : listed_endpoints())
		if (e.id == id)
			return true;
	return false;
}

const char *verdict_name(CheckVerdict v)
{
	switch (v) {
	case CheckVerdict::Clean:
		return "clean";
	case CheckVerdict::Leak:
		return "leak";
	case CheckVerdict::Noisy:
		return "noisy";
	case CheckVerdict::Aborted:
		return "aborted";
	case CheckVerdict::Untestable:
		return "untestable";
	}
	return "?";
}

SelfTest::SelfTest(Dispatcher &ui, std::function<void(bool)> hold) : ui_(ui), hold_(std::move(hold)) {}

SelfTest::~SelfTest()
{
	done_ = nullptr;
	chime_done_ = nullptr;
	abort("unload");
}

// The capture set: public inputs that record a device (capture_input_key). A device capture with an audio filter is
// listened to after its filters, as always, and also before them through a copy, when one can be made
// (filterless_copy): a gate or a suppressor can keep the quiet test sound out that real sound gets through, and a
// gain can lift a route the copy finds too weak. The worse of the two answers.
void SelfTest::gather_inputs()
{
	std::vector<std::string> uuids;
	obs_enum_sources(
		[](void *param, obs_source_t *src) {
			if (obs_source_get_type(src) != OBS_SOURCE_TYPE_INPUT ||
			    !(obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO))
				return true;
			if (const char *uuid = obs_source_get_uuid(src))
				static_cast<std::vector<std::string> *>(param)->push_back(uuid);
			return true;
		},
		&uuids);

	for (const std::string &uuid : uuids) {
		obs_source_t *src = obs_get_source_by_uuid(uuid.c_str());
		if (!src)
			continue;
		Target t;
		bool output_device = false;
		if (capture_input_key(src, t.key, &output_device)) {
			t.uuid = uuid;
			t.name = obs_source_get_name(src) ? obs_source_get_name(src) : "";
			t.output_device = output_device;
			t.device_timed = device_timed_capture(src);
			// an application capture hears its application, never a device: silent is its answer, filters or not
			const bool app_capture = (obs_source_get_output_flags(src) & OBS_SOURCE_DO_NOT_SELF_MONITOR) &&
						 !output_device;
			if (!app_capture && has_audio_filter(src)) {
				t.filtered = true;
				t.address = reinterpret_cast<uintptr_t>(src);
				t.probe = filterless_copy(src, output_device, mon_);
				t.copied = t.probe != nullptr;
				jb_log(LOG_INFO,
				       t.copied
					       ? "check: \"%s\" has audio filters: measured after them and, through a copy, "
						 "before them"
					       : "check: \"%s\" has audio filters and no copy: a silent result does not count",
				       t.name.c_str());
			}
			targets_.push_back(std::move(t));
		}
		obs_source_release(src);
	}
}

// R69: the caller passes only endpoints that are not the monitoring device. A probe is our own private source.
void SelfTest::add_probes(const std::vector<jbm::Endpoint> &ears)
{
	const char *kind = output_capture_kind();
	if (!*kind)
		return;
	for (const jbm::Endpoint &e : ears) {
		obs_data_t *settings = obs_data_create();
		obs_data_set_string(settings, "device_id", capture_id_of_endpoint(e.id).c_str());
		obs_source_t *probe = obs_source_create_private(kind, "Jeetbot ears probe", settings);
		obs_data_release(settings);
		if (!probe) {
			jb_log(LOG_WARNING, "check: no ears probe for \"%s\"", e.name.c_str());
			continue;
		}
		Target t;
		t.probe = probe;
		t.address = reinterpret_cast<uintptr_t>(probe);
		t.device_timed = device_timed_capture(probe);
		t.name = e.name;
		t.endpoint = e;
		targets_.push_back(std::move(t));
	}
}

bool SelfTest::start(const Request &req, Done done)
{
	if (phase_ != Phase::Idle || any_audio_output_active())
		return false;
	chime_ = false;
	done_ = std::move(done);
	reason_ = req.reason;
	targets_.clear();
	mon_ = monitoring_key();
	marker_db_ = -INFINITY;
	played_ = 0;

	if (!monitoring_listed(mon_.id)) {
		CheckOutcome out;
		out.verdict = CheckVerdict::Untestable;
		out.mon = mon_;
		finish_now(std::move(out));
		return true;
	}
	gather_inputs();
	if (targets_.empty()) { // nothing can hear the device: nothing to play
		CheckOutcome out;
		out.verdict = CheckVerdict::Clean;
		out.mon = mon_;
		finish_now(std::move(out));
		return true;
	}
	add_probes(req.ears);
	return begin("check");
}

bool SelfTest::chime(std::function<void(bool)> done)
{
	if (phase_ != Phase::Idle || any_audio_output_active())
		return false;
	chime_ = true;
	chime_done_ = std::move(done);
	reason_ = "chime";
	targets_.clear();
	mon_ = monitoring_key();
	marker_db_ = -INFINITY;
	played_ = 0;
	return begin("chime");
}

// In this order: probe twin, its level, active, monitored, and only then the callbacks.
bool SelfTest::begin(const char *what)
{
	obs_audio_info oai;
	if (!obs_get_audio_info(&oai)) {
		teardown(); // the ears probes
		targets_.clear();
		done_ = nullptr;
		chime_done_ = nullptr;
		return false;
	}
	rate_ = oai.samples_per_sec;
	speakers_ = oai.speakers;
	channels_ = get_audio_channels(oai.speakers);
	seed_ = uint32_t(os_gettime_ns() ^ (os_gettime_ns() >> 32)) | 1u;

	hold_(true);
	held_ = true;
	probe_twin_ = twin_create("Jeetbot check", 1.0f);
	if (!probe_twin_) {
		jb_log(LOG_ERROR, "check: no probe twin");
		teardown();
		CheckOutcome out;
		out.mon = mon_;
		phase_ = Phase::Playing; // so that finish_now reports and calls back
		finish_now(std::move(out));
		return true;
	}
	jb_log(LOG_INFO, "probe twin created (%s)", what);

	const size_t capacity = size_t(kRingSeconds * float(rate_));
	base_ns_ = os_gettime_ns();
	const auto listener = [&](std::vector<float> &storage, bool device_timed) {
		storage.assign(capacity, 0.0f);
		auto l = std::make_unique<Listener>();
		l->buf = {storage.data(), capacity, rate_, base_ns_, device_timed};
		l->channels = channels_;
		return l;
	};
	for (Target &t : targets_) {
		t.l = listener(t.storage, t.device_timed);
		if (t.uuid.empty()) { // an ears probe
			obs_source_add_audio_capture_callback(t.probe, listen_cb, t.l.get());
			continue;
		}
		if (t.copied) {
			t.cl = listener(t.copy_storage, t.device_timed);
			if (!bench_flag("check_copy_unheard")) // a test interface switch: a copy that never sends
				obs_source_add_audio_capture_callback(t.probe, listen_cb, t.cl.get());
		}
		obs_source_t *src = obs_get_source_by_uuid(t.uuid.c_str());
		// a filtered input is the object its copy was made from, or it is not tested
		if (src && !obs_source_removed(src) && (!t.address || reinterpret_cast<uintptr_t>(src) == t.address)) {
			t.address = reinterpret_cast<uintptr_t>(src);
			obs_source_add_audio_capture_callback(src, listen_cb, t.l.get());
		} else {
			t.gone = true;
		}
		obs_source_release(src);
	}

	stop_ = false;
	output_started_ = false;
	played_ = 0;
	played_out_ = false;
	analyse_ = false;
	phase_ = Phase::Playing;
	const uint64_t gen = ++gen_;
	worker_ = std::thread([this, gen] { work(gen); });
	return true;
}

// A test that ends without playing: the outcome still comes through the dispatcher.
void SelfTest::finish_now(CheckOutcome outcome)
{
	const uint64_t gen = ++gen_;
	phase_ = Phase::Analysing;
	ui_.post([this, gen, outcome = std::move(outcome)]() mutable {
		if (gen != gen_)
			return;
		phase_ = Phase::Idle;
		if (chime_) {
			auto done = std::move(chime_done_);
			chime_done_ = nullptr;
			if (done)
				done(false);
			return;
		}
		report(outcome);
		auto done = std::move(done_);
		done_ = nullptr;
		if (done)
			done(outcome);
	});
}

// In this order: every listener, every ears probe and copy, the probe twin. Before any device change of the caller.
void SelfTest::teardown()
{
	for (Target &t : targets_) {
		if (t.uuid.empty() || !t.l || t.gone || !t.address)
			continue;
		obs_source_t *src = obs_get_source_by_uuid(t.uuid.c_str());
		const bool same = src && reinterpret_cast<uintptr_t>(src) == t.address;
		if (same)
			obs_source_remove_audio_capture_callback(src, listen_cb, t.l.get());
		// Not found, or another object under the uuid: the one we listened to is inside obs_source_destroy,
		// which has emptied its callback list already. Either way, or removed meanwhile, it is not tested.
		if (!same || obs_source_removed(src))
			t.gone = true;
		obs_source_release(src);
	}
	for (Target &t : targets_) {
		if (!t.probe)
			continue;
		if (Listener *l = t.uuid.empty() ? t.l.get() : t.cl.get())
			obs_source_remove_audio_capture_callback(t.probe, listen_cb, l);
		close_capture(t.probe);
		obs_source_release(t.probe);
		t.probe = nullptr;
	}
	if (probe_twin_) {
		twin_release(probe_twin_);
		probe_twin_ = nullptr;
		jb_log(LOG_INFO, "probe twin released");
	}
	if (held_) {
		held_ = false;
		hold_(false);
	}
}

void SelfTest::join()
{
	{
		std::lock_guard<std::mutex> lk(mutex_);
		stop_ = true;
	}
	cv_.notify_all();
	if (worker_.joinable())
		worker_.join();
}

void SelfTest::abort(const char *why)
{
	if (phase_ == Phase::Idle)
		return;
	join();
	teardown();
	++gen_; // a call the worker posted before it stopped finds nothing to do
	phase_ = Phase::Idle;
	jb_log(LOG_INFO, "check: %s stopped: %s", reason_, why);

	if (chime_) {
		auto done = std::move(chime_done_);
		chime_done_ = nullptr;
		if (done)
			done(false);
		return;
	}
	CheckOutcome out;
	out.mon = mon_;
	report(out);
	auto done = std::move(done_);
	done_ = nullptr;
	if (done)
		done(out);
}

bool SelfTest::sleep_until(uint64_t ns)
{
	for (;;) {
		if (stop_)
			return false;
		const uint64_t now = os_gettime_ns();
		if (now >= ns)
			return true;
		os_sleepto_ns(std::min(ns, now + kSleepStepNs));
	}
}

void SelfTest::send_chunk(const float *mono, size_t frames)
{
	obs_source_audio a = {};
	for (size_t c = 0; c < channels_ && c < MAX_AV_PLANES; c++)
		a.data[c] = reinterpret_cast<const uint8_t *>(mono);
	a.frames = uint32_t(frames);
	a.speakers = speakers_;
	a.format = AUDIO_FORMAT_FLOAT_PLANAR;
	a.samples_per_sec = rate_;
	a.timestamp = os_gettime_ns() + kAheadNs;
	obs_source_output_audio(probe_twin_, &a);
}

// Real-time pace, kLeadSeconds ahead, one chunk at a time. Before every chunk: an audio output that became
// active (R57) or a stop ends the sound with a short fade-out, or before the first chunk with nothing at all. true
// when everything was played; played_ counts what was sent, the fade-out included.
bool SelfTest::play(const std::vector<float> &samples)
{
	const uint64_t start = os_gettime_ns();
	size_t pos = 0;
	while (pos < samples.size()) {
		const bool output = any_audio_output_active();
		if (stop_ || output) {
			output_started_ = output;
			if (pos == 0) // nothing has played: nothing to fade out, and nothing goes out (R57)
				return false;
			const size_t n = std::min(samples.size() - pos, size_t(kFadeSeconds * float(rate_)));
			std::vector<float> fade(samples.begin() + long(pos), samples.begin() + long(pos + n));
			for (size_t i = 0; i < n; i++)
				fade[i] *= 1.0f - float(i + 1) / float(n);
			if (n)
				send_chunk(fade.data(), n);
			played_ = pos + n;
			return false;
		}
		const size_t n = std::min(kChunkFrames, samples.size() - pos);
		send_chunk(samples.data() + pos, n);
		pos += n;
		played_ = pos;
		os_sleepto_ns(start + uint64_t(jbm::marker_send_at(pos, int(rate_), kLeadSeconds) * 1e9));
	}
	return true;
}

void SelfTest::work(uint64_t gen)
{
	bool ok = true;
	if (chime_) {
		marker_db_ = jbm::kMarkerCapDb;
		marker_ = jbm::make_marker(seed_, int(rate_), jbm::kChimeSeconds);
	} else {
		ok = sleep_until(base_ns_ + uint64_t(kPreRollSeconds * 1e9f)) && wait_for_copies();
		const size_t pre = size_t(kPreRollSeconds * float(rate_));
		std::vector<float> backgrounds;
		for (const Target &t : targets_) {
			if (t.gone || !t.l)
				continue;
			const size_t n = std::min(t.l->written.load(std::memory_order_acquire), pre);
			backgrounds.push_back(rms_db(t.storage.data(), n));
			// The copy hears what a gate or a suppressor keeps out of the input: the marker is raised above that
			// too. A copy opens its device anew and can begin after the pre-roll, so its background is everything
			// it sent before the marker, from its first sound on (wait_for_copies waited for enough of it).
			const size_t cn = t.cl ? t.cl->written.load(std::memory_order_acquire) : 0;
			if (cn) {
				const size_t from = t.cl->first.load(std::memory_order_relaxed);
				backgrounds.push_back(rms_db(t.copy_storage.data() + from, cn - from));
			}
		}
		marker_db_ = jbm::marker_level_db(backgrounds);
		marker_ = jbm::make_marker(seed_, int(rate_));
	}
	const float mul = std::pow(10.0f, marker_db_ / 20.0f);
	for (float &s : marker_)
		s *= mul;

	if (ok && !chime_)
		bench_pause("check_marker"); // a test interface hold between the pre-roll and the marker
	if (ok) {
		// Where the marker starts in every buffer: now, on the clock the sources stamp their audio with.
		marker_at_ = size_t((os_gettime_ns() - base_ns_) / 1000 * rate_ / 1000000);
		played_out_ = play(marker_);
		ok = played_out_;
	}
	if (ok && !chime_)
		ok = sleep_until(os_gettime_ns() + uint64_t((jbm::kMaxLagSeconds + kSlackSeconds) * 1e9f));
	ui_.post([this, gen] { on_captured(gen); });
	if (!ok || chime_)
		return;

	{
		std::unique_lock<std::mutex> lk(mutex_);
		cv_.wait(lk, [this] { return analyse_ || stop_; });
		if (stop_)
			return;
	}
	std::vector<float> input;
	for (Target &t : targets_) {
		if (t.gone || !t.l)
			continue;
		// An input that sent nothing is silent: a loopback sends nothing while its device is.
		const size_t n = t.l->written.load(std::memory_order_acquire);
		const bool delivered = t.l->delivered.load(std::memory_order_relaxed);
		if (!t.uuid.empty() && n == 0 && delivered) {
			t.untested = "its sound came stamped outside the check";
			continue;
		}
		t.r = hear(t.storage, n, input);
		if (t.uuid.empty() || !t.filtered)
			continue;
		if (!t.copied) {
			if (t.r.cls == jbm::InputClass::Silent &&
			    delivered) { // a gate can be closed for the test sound alone
				t.untested = "its filters let nothing through";
				t.untested_filter = true;
			}
			continue;
		}
		hear_before_filters(t, input);
	}
	ui_.post([this, gen] { on_analysed(gen); });
}

// Worker. A copy opens its device anew and can take a while to send its first sound: the marker waits, up to
// kCopyWaitSeconds, for every copy whose input already sends to send kCopyBackgroundSeconds of sound, its
// background. False when the check stops meanwhile.
bool SelfTest::wait_for_copies()
{
	const uint64_t until = os_gettime_ns() + uint64_t(kCopyWaitSeconds * 1e9f);
	const size_t enough = size_t(kCopyBackgroundSeconds * float(rate_));
	for (;;) {
		bool waiting = false;
		for (const Target &t : targets_) {
			if (!t.cl || t.l->written.load(std::memory_order_acquire) == 0)
				continue;
			const size_t cn = t.cl->written.load(std::memory_order_acquire);
			if (cn == 0 || cn - t.cl->first.load(std::memory_order_relaxed) < enough)
				waiting = true;
		}
		if (!waiting || os_gettime_ns() >= until)
			return true;
		if (!sleep_until(os_gettime_ns() + kSleepStepNs))
			return false;
	}
}

// Worker. What a listener's first `n` frames hold of the marker; `input` is scratch.
jbm::InputResult SelfTest::hear(const std::vector<float> &storage, size_t n, std::vector<float> &input) const
{
	const size_t want = marker_.size() + size_t(jbm::kMaxLagSeconds * float(rate_));
	input.assign(want, 0.0f);
	if (n > marker_at_)
		std::copy(storage.begin() + long(marker_at_), storage.begin() + long(std::min(n, marker_at_ + want)),
			  input.begin());
	return jbm::analyse(marker_, input, int(rate_));
}

namespace {
int how_bad(jbm::InputClass c)
{
	switch (c) {
	case jbm::InputClass::Hears:
		return 3;
	case jbm::InputClass::Noisy:
		return 2;
	case jbm::InputClass::Clean:
		return 1;
	case jbm::InputClass::Silent:
		return 0;
	}
	return 0;
}
} // namespace

// Worker. A filtered input with a copy: the copy answers for what a gate or a suppressor keeps out, the input itself
// for what a gain lifts; the worse answer counts (on_captured). Neither sending anything is an idle device, silent like any other.
// A copy that sent nothing, or began after the marker and after its input did (a device that failed to open at
// first), heard only part of it: the input stays untested, unless what it heard itself already says it hears the
// device or is too loud to tell.
void SelfTest::hear_before_filters(Target &t, std::vector<float> &input) const
{
	const Listener &l = *t.l, &c = *t.cl;
	const bool delivered = l.delivered.load(std::memory_order_relaxed);
	if (!delivered && !c.delivered.load(std::memory_order_relaxed))
		return;
	const size_t cn = c.written.load(std::memory_order_acquire);
	const size_t began = c.first.load(std::memory_order_relaxed);
	const size_t input_began = l.written.load(std::memory_order_acquire) ? l.first.load(std::memory_order_relaxed)
									     : SIZE_MAX;
	const size_t slack = rate_ / 10; // two copies of one device start within this of each other
	const bool late = began > marker_at_ && (input_began == SIZE_MAX || began > input_began + slack);
	if (cn == 0 || late) {
		if (t.r.cls == jbm::InputClass::Hears || t.r.cls == jbm::InputClass::Noisy)
			return;
		t.untested = cn == 0 ? "its copy without filters sent no sound"
				     : "its copy without filters began after the test sound";
		t.untested_filter = true;
		return;
	}
	t.before_filters = hear(t.copy_storage, cn, input);
	t.heard_before_filters = true;
}

void SelfTest::on_captured(uint64_t gen)
{
	if (gen != gen_)
		return;
	teardown();
	const bool listed = monitoring_listed(mon_.id);
	// The device the sound went to is not the one it started on: nothing measured belongs to either.
	const jbm::MonKey now = monitoring_key();
	if (!(now == mon_) && played_out_ && !stop_) {
		jb_log(LOG_INFO, "check: monitoring moved from %s (%s) to %s (%s) during the test", mon_.id.c_str(),
		       mon_.resolved_default.c_str(), now.id.c_str(), now.resolved_default.c_str());
		played_out_ = false;
	}
	if (chime_ || !played_out_ || !listed || stop_) {
		join();
		phase_ = Phase::Idle;
		if (chime_) {
			jb_log(LOG_INFO, "check: chime %s", played_out_ ? "played" : "stopped");
			auto done = std::move(chime_done_);
			chime_done_ = nullptr;
			if (done)
				done(played_out_);
			return;
		}
		CheckOutcome out;
		out.mon = mon_;
		out.verdict = played_out_ ? CheckVerdict::Untestable : CheckVerdict::Aborted;
		out.output_started = output_started_;
		report(out);
		auto done = std::move(done_);
		done_ = nullptr;
		if (done)
			done(out);
		return;
	}
	phase_ = Phase::Analysing;
	{
		std::lock_guard<std::mutex> lk(mutex_);
		analyse_ = true;
	}
	cv_.notify_all();
}

void SelfTest::on_analysed(uint64_t gen)
{
	if (gen != gen_)
		return;
	if (worker_.joinable())
		worker_.join();
	phase_ = Phase::Idle;

	CheckOutcome out;
	out.mon = mon_;
	out.verdict = CheckVerdict::Clean;
	for (const Target &t : targets_) {
		if (t.gone || !t.l)
			continue;
		if (!t.uuid.empty() && t.untested) {
			out.untested.push_back({t.key, t.name, t.untested, t.untested_filter});
		} else if (!t.uuid.empty()) {
			TestedInput in{t.key, t.name, t.r, t.output_device};
			if (t.heard_before_filters) {
				in.copied = true;
				in.after_filters = t.r;
				in.before_filters = t.before_filters;
				if (how_bad(t.before_filters.cls) > how_bad(t.r.cls))
					in.r = t.before_filters;
			}
			out.inputs.push_back(in);
			if (in.r.cls == jbm::InputClass::Hears)
				out.verdict = CheckVerdict::Leak;
			else if (in.r.cls == jbm::InputClass::Noisy && out.verdict == CheckVerdict::Clean)
				out.verdict = CheckVerdict::Noisy;
		} else {
			out.ears.push_back({t.endpoint, t.r});
		}
	}
	report(out);
	auto done = std::move(done_);
	done_ = nullptr;
	if (done)
		done(out);
}

// The log lines of one test: they are the whole report of a setup.
void SelfTest::report(CheckOutcome &out)
{
	for (const TestedInput &in : out.inputs) {
		jb_log(LOG_INFO, "check input \"%s\" (%s) dev=%s -> %s gain=%.1f lag_ms=%d snr=%.1f", in.name.c_str(),
		       in.key.kind.c_str(), in.key.device_or_window.c_str(), class_name(in.r.cls), double(in.r.gain_db),
		       int(std::lround(in.r.lag_ms)), double(in.r.ratio_db));
		if (in.copied)
			jb_log(LOG_INFO, "check input \"%s\": after its filters %s gain=%.1f, before them %s gain=%.1f",
			       in.name.c_str(), class_name(in.after_filters.cls), double(in.after_filters.gain_db),
			       class_name(in.before_filters.cls), double(in.before_filters.gain_db));
	}
	for (const UntestedInput &in : out.untested)
		jb_log(LOG_INFO, "check input \"%s\" (%s) dev=%s -> untested: %s", in.name.c_str(), in.key.kind.c_str(),
		       in.key.device_or_window.c_str(), in.why);
	for (const EarsResult &e : out.ears)
		jb_log(LOG_INFO, "check ears \"%s\" -> %s gain=%.1f", e.endpoint.name.c_str(),
		       e.r.cls == jbm::InputClass::Hears ? "yes" : "no", double(e.r.gain_db));
	const double seconds = rate_ ? double(played_) / rate_ : 0.0;
	jb_log(LOG_INFO, "check: %s marker=%.1f/%.2f result=%s%s", reason_, double(marker_db_), seconds,
	       verdict_name(out.verdict), out.output_started ? " (an output started)" : "");
}
