#include "doctest.h"

#include "core/correlate.hpp"
#include "core/gain.hpp"
#include "core/marker.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <vector>

using namespace jbm;

namespace {
constexpr int kRate = 48000;
constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kSeed = 20261205;
using Signal = std::vector<float>;

// Deterministic numbers for the synthetic corpus.
struct Rng {
	uint32_t s;
	uint32_t next()
	{
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		return s;
	}
	double unit() { return double(next()) / 4294967295.0; }
	double gauss() // sum of 12 uniforms
	{
		double a = 0;
		for (int i = 0; i < 12; i++)
			a += unit();
		return a - 6.0;
	}
};

size_t samples(double seconds)
{
	return size_t(std::lround(seconds * kRate));
}

double rms_db(const Signal &x)
{
	double e = 0;
	for (float v : x)
		e += double(v) * v;
	return 10.0 * std::log10(e / double(x.size()));
}

float peak(const Signal &x)
{
	float p = 0;
	for (float v : x)
		p = std::max(p, std::fabs(v));
	return p;
}

void scale_to_rms(Signal &x, double db)
{
	const double g = std::pow(10.0, (db - rms_db(x)) / 20.0);
	for (float &v : x)
		v = float(v * g);
}

Signal scaled(Signal x, double db)
{
	const float g = float(std::pow(10.0, db / 20.0));
	for (float &v : x)
		v *= g;
	return x;
}

// The marker as played: the chirp at the level the rule gives for this background.
Signal played_marker(double background_db, uint32_t seed = kSeed)
{
	const float level = marker_level_db({float(background_db)});
	return scaled(make_marker(seed, kRate), level);
}

Signal room_noise(size_t n, double db)
{
	Rng r{7};
	Signal x(n);
	for (float &v : x)
		v = float(r.gauss());
	scale_to_rms(x, db);
	return x;
}

// Notes with harmonics and drum-like noise bursts: tonal and wideband, like the game or music an input carries.
Signal music(size_t n, double db, uint32_t seed = 11)
{
	Rng r{seed};
	Signal x(n, 0.0f);
	const size_t note = samples(0.3);
	for (size_t start = 0; start < n; start += note) {
		for (int voice = 0; voice < 3; voice++) {
			const double f = 130.8 * std::pow(2.0, double(r.next() % 36) / 12.0);
			for (size_t i = start; i < std::min(n, start + note); i++) {
				const double t = double(i - start) / kRate;
				double s = 0;
				for (int h = 1; h <= 6; h++)
					s += std::sin(2.0 * kPi * f * h * t) / h;
				x[i] += float(s * std::exp(-3.0 * t));
			}
		}
	}
	const size_t beat = samples(0.5);
	for (size_t start = 0; start < n; start += beat)
		for (size_t i = start; i < std::min(n, start + samples(0.08)); i++)
			x[i] += float(2.0 * r.gauss() * std::exp(-double(i - start) / samples(0.02)));
	scale_to_rms(x, db);
	return x;
}

// Route effects ---------------------------------------------------------------------------------------------------

// +6 dB peaking EQ at 1 kHz, Q 1 (RBJ biquad)
Signal peaking_eq(const Signal &x)
{
	const double a = std::pow(10.0, 6.0 / 40.0), w = 2.0 * kPi * 1000.0 / kRate, alpha = std::sin(w) / 2.0;
	const double b0 = 1 + alpha * a, b1 = -2 * std::cos(w), b2 = 1 - alpha * a;
	const double a0 = 1 + alpha / a, a1 = -2 * std::cos(w), a2 = 1 - alpha / a;
	Signal y(x.size());
	double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
	for (size_t i = 0; i < x.size(); i++) {
		const double out = (b0 * x[i] + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2) / a0;
		x2 = x1;
		x1 = x[i];
		y2 = y1;
		y1 = out;
		y[i] = float(out);
	}
	return y;
}

// Band-limited resampling by windowed-sinc interpolation.
Signal resample(const Signal &x, int from, int to)
{
	const double ratio = double(from) / to;
	const double fc = 0.5 * std::min(1.0, 1.0 / ratio) * 0.95;
	const int half = 32;
	Signal y(size_t(double(x.size()) / ratio));
	for (size_t j = 0; j < y.size(); j++) {
		const double t = double(j) * ratio;
		const long c = long(t);
		double acc = 0;
		for (long i = c - half; i <= c + half; i++) {
			if (i < 0 || i >= long(x.size()))
				continue;
			const double d = t - double(i);
			const double sinc = d == 0 ? 2.0 * fc : std::sin(2.0 * kPi * fc * d) / (kPi * d);
			const double w = 0.5 + 0.5 * std::cos(kPi * d / (half + 1));
			acc += x[size_t(i)] * sinc * w;
		}
		y[j] = float(acc);
	}
	return y;
}

Signal resample_round_trip(const Signal &x)
{
	return resample(resample(x, 48000, 44100), 44100, 48000);
}

// 3:1 compressor, threshold -50 dBFS, 5 ms attack, 50 ms release
Signal compressor(const Signal &x)
{
	const double att = std::exp(-1.0 / (0.005 * kRate)), rel = std::exp(-1.0 / (0.05 * kRate));
	double env = 0;
	Signal y(x.size());
	for (size_t i = 0; i < x.size(); i++) {
		const double a = std::fabs(x[i]);
		env = a > env ? att * env + (1 - att) * a : rel * env + (1 - rel) * a;
		const double env_db = env > 0 ? 20.0 * std::log10(env) : -200.0;
		const double over = std::max(0.0, env_db + 50.0);
		y[i] = float(x[i] * std::pow(10.0, -over * (2.0 / 3.0) / 20.0));
	}
	return y;
}

// The mix plays the marker on both channels; a stream path that pans and sums them to mono.
Signal stereo_to_mono(const Signal &x)
{
	Signal y(x.size());
	for (size_t i = 0; i < x.size(); i++)
		y[i] = float(0.5 * (x[i] + 0.8 * x[i]));
	return y;
}

enum class Effect { None, Eq, Resample, Compressor, Mono };
const char *effect_name(Effect e)
{
	switch (e) {
	case Effect::None:
		return "direct";
	case Effect::Eq:
		return "eq";
	case Effect::Resample:
		return "44k1";
	case Effect::Compressor:
		return "compressor";
	case Effect::Mono:
		return "mono";
	}
	return "";
}

Signal through(Effect e, const Signal &x)
{
	switch (e) {
	case Effect::None:
		return x;
	case Effect::Eq:
		return peaking_eq(x);
	case Effect::Resample:
		return resample_round_trip(x);
	case Effect::Compressor:
		return compressor(x);
	case Effect::Mono:
		return stereo_to_mono(x);
	}
	return x;
}

enum class Background { None, Room, Music30, Music15 };
const char *background_name(Background b)
{
	switch (b) {
	case Background::None:
		return "none";
	case Background::Room:
		return "room-60";
	case Background::Music30:
		return "music-30";
	case Background::Music15:
		return "music-15";
	}
	return "";
}
double background_db(Background b)
{
	switch (b) {
	case Background::None:
		return -200.0;
	case Background::Room:
		return -60.0;
	case Background::Music30:
		return -30.0;
	case Background::Music15:
		return -15.0;
	}
	return 0;
}
Signal background(Background b, size_t n)
{
	static std::map<std::pair<Background, size_t>, Signal> cache; // the same background for every case
	Signal &x = cache[{b, n}];
	if (!x.empty())
		return x;
	switch (b) {
	case Background::None:
		x = Signal(n, 0.0f);
		break;
	case Background::Room:
		x = room_noise(n, -60.0);
		break;
	case Background::Music30:
		x = music(n, -30.0);
		break;
	case Background::Music15:
		x = music(n, -15.0);
		break;
	}
	return x;
}

// What an input records from the start of the marker on: the marker plus its tail, the route's copy of what was
// played at the given gain and delay, and the input's own background.
Signal input_with_route(const Signal &route, double delay_s, Background b)
{
	const size_t n = route.size() + samples(1.5);
	Signal x = background(b, n);
	const size_t at = samples(delay_s);
	for (size_t i = 0; i < route.size() && at + i < n; i++)
		x[at + i] += route[i];
	return x;
}

Signal input_with(const Signal &played, double gain_db, double delay_s, Background b, Effect e = Effect::None)
{
	return input_with_route(through(e, scaled(played, gain_db)), delay_s, b);
}

struct Case {
	double gain_db;
	double delay_s;
	Background bg;
	Effect effect;
	std::string name() const
	{
		return std::to_string(int(gain_db)) + "dB_" + std::to_string(int(delay_s * 1000)) + "ms_" +
		       background_name(bg) + "_" + effect_name(effect);
	}
};

std::vector<Case> corpus(bool leaks)
{
	std::vector<Case> out;
	const double gains[] = {0, -10, -25, -35, -40};
	for (double g : gains) {
		if ((g >= kLeakGainDb) != leaks)
			continue;
		for (double d : {0.005, 0.3, 1.4})
			for (Background b :
			     {Background::None, Background::Room, Background::Music30, Background::Music15})
				for (Effect e :
				     {Effect::None, Effect::Eq, Effect::Resample, Effect::Compressor, Effect::Mono})
					out.push_back({g, d, b, e});
	}
	return out;
}

// The monitoring device: a shared-mode engine that takes a 10 ms period of frames at a time from what the self-test
// has sent. When less is there, it plays that and silence for the rest of the period, and the marker goes on after
// the gap (the Windows engine, seen in a loopback recording of the monitoring device during a check). The marker
// is sent in 1024-frame chunks, each when send_at says, late by up to jitter_s; the engine's periods start phase_s
// after the first chunk. Returns what the device played from the first chunk on.
template<typename SendAt>
Signal through_device(const Signal &played, SendAt send_at, double phase_s, double jitter_s, uint32_t seed)
{
	constexpr size_t kChunk = 1024, kPeriod = 480;
	Rng r{seed};
	std::vector<double> sent_at; // when chunk k went out
	for (size_t pos = 0; pos < played.size(); pos += kChunk) {
		const double t = send_at(pos) + jitter_s * r.unit();
		sent_at.push_back(sent_at.empty() ? t : std::max(sent_at.back(), t));
	}
	Signal out(samples(phase_s), 0.0f);
	size_t taken = 0;
	for (double t = phase_s; taken < played.size(); t += double(kPeriod) / kRate) {
		size_t there = 0;
		for (size_t k = 0; k < sent_at.size() && sent_at[k] <= t; k++)
			there = std::min(played.size(), (k + 1) * kChunk);
		const size_t n = std::min(kPeriod, there - taken);
		out.insert(out.end(), played.begin() + long(taken), played.begin() + long(taken + n));
		out.insert(out.end(), kPeriod - n, 0.0f);
		taken += n;
	}
	return out;
}

InputResult run(const Case &c)
{
	// The linear effects commute with the route gain, so each is applied once per background.
	static std::map<std::pair<Background, Effect>, Signal> linear;
	const Signal played = played_marker(background_db(c.bg));
	Signal route;
	if (c.effect == Effect::Compressor) {
		route = compressor(scaled(played, c.gain_db));
	} else {
		Signal &r = linear[{c.bg, c.effect}];
		if (r.empty())
			r = through(c.effect, played);
		route = scaled(r, c.gain_db);
	}
	route.resize(played.size()); // the resampler may lose a sample at the end
	return analyse(played, input_with_route(route, c.delay_s, c.bg), kRate);
}
} // namespace

TEST_CASE("R58 leak_missed: every route at or above the leak line is found, or the input is reported noisy")
{
	// A route that is missed and called clean puts a second copy on the stream with nothing to warn about it.
	// Noisy is allowed only under music: the input then stays untested and the id rule decides (R59).
	for (const Case &c : corpus(true)) {
		INFO("leak_missed_" << c.name());
		const InputResult r = run(c);
		INFO("ratio " << r.ratio_db << " gain " << r.gain_db << " min " << r.min_detectable_db);
		CHECK(r.cls != InputClass::Clean);
		CHECK(r.cls != InputClass::Silent);
		if (c.bg == Background::None || c.bg == Background::Room) {
			CHECK(r.cls == InputClass::Hears);
			CHECK(std::fabs(r.lag_ms - c.delay_s * 1000.0) < 0.5); // the EQ adds a little group delay
		}
	}
}

TEST_CASE("R58 false_leak: a route below the leak line never counts as a leak")
{
	// A false leak blocks the level for me and offers to move monitoring where nothing is wrong.
	for (const Case &c : corpus(false)) {
		INFO("false_leak_" << c.name());
		const InputResult r = run(c);
		INFO("ratio " << r.ratio_db << " gain " << r.gain_db << " min " << r.min_detectable_db);
		CHECK(r.cls != InputClass::Hears);
		if (c.bg == Background::None || c.bg == Background::Room)
			CHECK(r.cls != InputClass::Noisy);
	}
}

TEST_CASE("R58 negligible_bleed_is_clean_and_measured")
{
	// A bleed at -40 dB in a quiet room is found, logged with its gain, and is not a leak.
	const Signal played = played_marker(-60.0);
	const InputResult r = analyse(played, input_with(played, -40.0, 0.3, Background::Room), kRate);
	CHECK(r.cls == InputClass::Clean);
	CHECK(r.ratio_db >= kHearsRatioDb);
	CHECK(r.gain_db == doctest::Approx(-40.0).epsilon(0.075)); // +-3 dB
}

TEST_CASE("R58 room_floor_behind_a_gate_is_clean")
{
	// A gate or a suppressor keeps a room floor out of what an input sends, and its copy without filters hears it.
	// The marker is raised by the louder background of the two: with nothing routed the copy reads clean, not too
	// loud to tell, and a route at the leak line is found. Raised by the silent side alone, the copy is noisy.
	for (double floor_db : {-50.0, -45.0, -42.0, -37.0}) {
		INFO("floor " << floor_db);
		const float level = marker_level_db({-200.0f, float(floor_db)}); // after the filters, before them
		const Signal played = scaled(make_marker(kSeed, kRate), level);
		const Signal floor = room_noise(played.size() + samples(1.5), floor_db);
		CHECK(analyse(played, floor, kRate).cls == InputClass::Clean);
		Signal routed = floor;
		const Signal route = scaled(played, kLeakGainDb);
		for (size_t i = 0; i < route.size(); i++)
			routed[samples(0.3) + i] += route[i];
		CHECK(analyse(played, routed, kRate).cls == InputClass::Hears);
	}
	const Signal quiet = played_marker(-200.0);
	CHECK(analyse(quiet, room_noise(quiet.size() + samples(1.5), -42.0), kRate).cls == InputClass::Noisy);
}

TEST_CASE("R58 direct_route_gain_is_measured")
{
	// The logged gain is what the route does to the marker; a wrong estimate moves the leak line.
	for (double g : {0.0, -10.0, -25.0}) {
		const Signal played = played_marker(-200.0);
		const InputResult r = analyse(played, input_with(played, g, 0.3, Background::None), kRate);
		CHECK(r.gain_db == doctest::Approx(g).epsilon(0.02));
	}
}

TEST_CASE("R58 gain_through_a_device_fed_in_chunks")
{
	// An output capture of the monitoring device itself has a gain of 0 dB. A feed with no lead runs a WASAPI device
	// dry (the first gap at about 13 ms, then wherever a chunk comes late): the marker plays broken and its gain read
	// 1 to 5 dB low on Windows. Sent kMarkerLeadSeconds ahead, chunks late by up to 20 ms leave no gap.
	const Signal played = played_marker(-200.0);
	auto no_lead = [](size_t pos) {
		return double(pos) / kRate;
	};
	auto lead = [](size_t pos) {
		return marker_send_at(pos, kRate, kMarkerLeadSeconds);
	};
	double worst_no_lead = 0;
	for (int phase_ms = 0; phase_ms < 10; phase_ms++) {
		for (double jitter_s : {0.0, 0.002, 0.02}) {
			INFO("phase " << phase_ms << " ms, jitter " << jitter_s * 1000 << " ms");
			const double phase_s = phase_ms / 1000.0;
			const uint32_t seed = uint32_t(phase_ms + 1);
			Signal fed = through_device(played, lead, phase_s, jitter_s, seed);
			const InputResult r = analyse(played, input_with_route(fed, 0.0, Background::Room), kRate);
			CHECK(r.cls == InputClass::Hears);
			CHECK(std::fabs(r.gain_db) < 0.5);
			fed = through_device(played, no_lead, phase_s, jitter_s, seed);
			worst_no_lead = std::min(
				worst_no_lead,
				double(analyse(played, input_with_route(fed, 0.0, Background::Room), kRate).gain_db));
		}
	}
	CHECK(worst_no_lead < -3.0); // the model shows the offset the lead removes
}

TEST_CASE("R58 uncorrelated_music_is_not_a_leak")
{
	// Loud game sound or music on an input that does not hear the monitoring device must not look like the marker.
	for (double db : {-45.0, -30.0, -15.0, -6.0}) {
		INFO("music " << db);
		const Signal played = played_marker(db);
		const InputResult r = analyse(played, music(played.size() + samples(1.5), db, 99), kRate);
		CHECK(r.cls != InputClass::Hears);
	}
}

TEST_CASE("R58 other_seed_is_not_a_leak")
{
	// The tail of an earlier run's marker, still coming through a slow route, must not pass for this run's.
	// An earlier run's marker ended at least 2 s (tail and pre-roll) before this one starts, so only its end can
	// reach the searched lags.
	const Signal played = played_marker(-200.0);
	for (uint32_t other : {1u, 2u, 3u, 77u, 4096u, kSeed - 1, kSeed + 1})
		for (double tail_s : {0.5, 1.0, 1.5}) {
			INFO("seed " << other << " tail " << tail_s);
			const Signal earlier = scaled(make_marker(other, kRate), kMarkerFloorDb);
			Signal input(played.size() + samples(1.5), 0.0f);
			const size_t tail = samples(tail_s);
			for (size_t i = 0; i < tail; i++)
				input[i] = earlier[earlier.size() - tail + i];
			const InputResult r = analyse(played, input, kRate);
			CHECK(r.cls != InputClass::Hears);
		}
}

TEST_CASE("R56 marker_level_rule")
{
	CHECK(marker_level_db({}) == kMarkerFloorDb);
	CHECK(marker_level_db({-60.0f}) == kMarkerFloorDb);
	CHECK(marker_level_db({-50.0f}) == doctest::Approx(-43.0f));
	CHECK(marker_level_db({-80.0f, -40.0f}) == doctest::Approx(-33.0f));
	CHECK(marker_level_db({-37.0f}) == doctest::Approx(-30.0f));
	CHECK(marker_level_db({-20.0f}) == kMarkerCapDb);
}

TEST_CASE("R56 chirp_never_above_cap")
{
	// The test sound is never louder than -30 dBFS, whatever the background: its peak sample is checked.
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();
	const float cap = db_to_mul(kMarkerCapDb) * 1.0001f;
	for (float bg : {-200.0f, -60.0f, -37.0f, -30.0f, -10.0f, 0.0f, 12.0f, inf, nan}) {
		INFO("background " << bg);
		const float level = marker_level_db({bg});
		CHECK(level <= kMarkerCapDb);
		CHECK(peak(scaled(make_marker(kSeed, kRate), level)) <= cap);
	}
	// the ask chime: 0.5 s of the same chirp at the cap
	const Signal chime = scaled(make_marker(kSeed, kRate, kChimeSeconds), kMarkerCapDb);
	CHECK(chime.size() == samples(kChimeSeconds));
	CHECK(peak(chime) <= cap);
	for (int rate : {44100, 48000, 96000})
		CHECK(peak(make_marker(kSeed, rate)) <= 1.0f);
}

TEST_CASE("R56 chirp_envelope_has_no_click")
{
	// A step at either end is an audible click; the first and last 50 ms follow the raised cosine.
	for (int rate : {44100, 48000}) {
		const Signal m = make_marker(kSeed, rate);
		const size_t n = m.size(), fade = size_t(std::lround(kMarkerFadeSeconds * rate));
		REQUIRE(n == size_t(std::lround(kMarkerSeconds * rate)));
		CHECK(m.front() == 0.0f);
		CHECK(m.back() == 0.0f);
		for (size_t i = 0; i < fade; i++) {
			const float env = float(0.5 - 0.5 * std::cos(kPi * double(i) / double(fade))) + 1e-6f;
			CHECK(std::fabs(m[i]) <= env);
			CHECK(std::fabs(m[n - 1 - i]) <= env);
		}
		// between the fades the sweep is at full level
		CHECK(peak(Signal(m.begin() + long(fade), m.end() - long(fade))) > 0.999f);
	}
}

TEST_CASE("R59 chirp_gain_comparable_to_noise")
{
	// The minimum detectable gain decides between clean and noisy (R59). The chirp must stay within 5 dB of a
	// band-limited noise marker (400-4000 Hz, same length, fades and RMS) on the same backgrounds.
	Rng r{5};
	Signal white(samples(kMarkerSeconds));
	for (float &v : white)
		v = float(r.gauss());
	// band-pass 400-4000 Hz: windowed-sinc difference of two low-passes
	const int taps = 511, mid = taps / 2;
	std::vector<double> h(taps);
	for (int i = 0; i < taps; i++) {
		const int k = i - mid;
		auto lp = [k](double fc) {
			return k == 0 ? 2.0 * fc : std::sin(2.0 * kPi * fc * k) / (kPi * k);
		};
		h[size_t(i)] =
			(lp(4000.0 / kRate) - lp(400.0 / kRate)) * (0.42 - 0.5 * std::cos(2.0 * kPi * i / (taps - 1)) +
								    0.08 * std::cos(4.0 * kPi * i / (taps - 1)));
	}
	Signal noise(white.size());
	for (size_t j = 0; j < white.size(); j++) {
		double acc = 0;
		for (int i = 0; i < taps; i++) {
			const long idx = long(j) + i - mid;
			if (idx >= 0 && idx < long(white.size()))
				acc += h[size_t(i)] * white[size_t(idx)];
		}
		noise[j] = float(acc);
	}
	const Signal chirp = make_marker(kSeed, kRate);
	const size_t fade = samples(kMarkerFadeSeconds);
	for (size_t i = 0; i < fade; i++) {
		const float env = float(0.5 - 0.5 * std::cos(kPi * double(i) / double(fade)));
		noise[i] *= env;
		noise[noise.size() - 1 - i] *= env;
	}

	for (Background b : {Background::Room, Background::Music30, Background::Music15}) {
		INFO(background_name(b));
		Signal c = chirp, nz = noise;
		scale_to_rms(c, marker_level_db({float(background_db(b))}) - 3.0);
		scale_to_rms(nz, rms_db(c));
		const Signal bg = background(b, c.size() + samples(1.5));
		const InputResult rc = analyse(c, bg, kRate);
		const InputResult rn = analyse(nz, bg, kRate);
		INFO("chirp " << rc.min_detectable_db << " noise " << rn.min_detectable_db);
		CHECK(std::fabs(rc.min_detectable_db - rn.min_detectable_db) <= 5.0f);
	}
}

TEST_CASE("R59 silence_is_silent")
{
	// A loopback of an endpoint nothing plays to delivers no packets or zeros: silent, which counts as clean.
	const Signal played = played_marker(-200.0);
	CHECK(analyse(played, {}, kRate).cls == InputClass::Silent);
	CHECK(analyse(played, Signal(samples(3.5), 0.0f), kRate).cls == InputClass::Silent);
	CHECK(analyse(played, room_noise(samples(3.5), -95.0), kRate).cls == InputClass::Silent);
	CHECK(analyse(played, room_noise(samples(3.5), -85.0), kRate).cls == InputClass::Clean);
}

TEST_CASE("R59 loud_input_is_noisy")
{
	// An input too loud for a -30 dB route to be found is noisy, never clean: it stays untested.
	const Signal played = played_marker(-6.0);
	const InputResult r = analyse(played, music(played.size() + samples(1.5), -6.0, 3), kRate);
	CHECK(r.cls == InputClass::Noisy);
	CHECK(r.min_detectable_db > kLeakGainDb);
}

TEST_CASE("R58 delay_beyond_window_is_clean")
{
	// Documents the limit: a route slower than 1.5 s is not looked for, and the input reads as clean.
	const Signal played = played_marker(-200.0);
	const InputResult r = analyse(played, input_with(played, 0.0, 1.7, Background::None), kRate);
	CHECK(r.cls == InputClass::Clean);
}

TEST_CASE("R56 same_seed_same_samples")
{
	// One seed gives the same marker on every platform; another seed gives another one.
	const Signal a = make_marker(kSeed, kRate), b = make_marker(kSeed, kRate);
	CHECK(a == b);
	CHECK(make_marker(kSeed + 1, kRate) != a);
	double sum = 0, weighted = 0;
	for (size_t i = 0; i < a.size(); i++) {
		sum += double(a[i]) * a[i];
		weighted += double(a[i]) * double(i % 97);
	}
	CHECK(sum == doctest::Approx(46499.5000).epsilon(1e-6));
	CHECK(weighted == doctest::Approx(-8868.0675).epsilon(1e-4)); // a signed sum: allow last-bit differences of sin
	CHECK(a[1000] == doctest::Approx(0.3692404).epsilon(1e-5));
}

TEST_CASE("selftest_analysis_time" * doctest::skip())
{
	// Local only (--no-skip): prints how long the analysis of 10 inputs of 4 s takes. Nothing asserts on time.
	const Signal played = played_marker(-60.0);
	std::vector<Signal> inputs;
	for (int i = 0; i < 10; i++)
		inputs.push_back(input_with(played, -10.0 * i, 0.3, Background::Room));
	for (Signal &x : inputs)
		x.resize(samples(4.0));
	const auto t0 = std::chrono::steady_clock::now();
	for (const Signal &x : inputs)
		analyse(played, x, kRate);
	const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	MESSAGE("analysis of 10 inputs x 4 s: " << ms << " ms");
}
