#include "doctest.h"

#include "core/correlate.hpp"
#include "core/listen.hpp"
#include "core/marker.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace jbm;

namespace {
constexpr uint32_t kRate = 48000;
constexpr size_t kChunk = 480; // a WASAPI packet: 10 ms
constexpr uint64_t kBaseNs = 1000000000ull;

uint64_t at_frame(int64_t frame)
{
	return uint64_t(int64_t(kBaseNs) + frame * 1000000000ll / int64_t(kRate));
}

struct Ring {
	std::vector<float> samples;
	ListenBuffer buf;
	size_t written = 0;
	size_t first = SIZE_MAX;

	// A device-timed source (a loopback) unless said otherwise.
	explicit Ring(size_t frames, bool device_timed = true)
		: samples(frames, 0.0f),
		  buf{samples.data(), frames, kRate, kBaseNs, device_timed}
	{
	}

	// One chunk of `mono` from `from` on, `frames` long, on every channel of `channels` that `on` names.
	void send(const std::vector<float> &mono, size_t from, size_t frames, uint64_t ts, size_t channels = 2,
		  std::vector<size_t> on = {0, 1})
	{
		std::vector<std::vector<float>> planes(channels, std::vector<float>(frames, 0.0f));
		for (size_t c : on)
			for (size_t i = 0; i < frames; i++)
				planes[c][i] = mono[from + i];
		std::vector<const float *> p;
		for (auto &pl : planes)
			p.push_back(pl.data());
		written = listen_place(buf, written, ts, p.data(), channels, frames, &first);
	}
};

std::vector<float> ramp(size_t n)
{
	std::vector<float> x(n);
	for (size_t i = 0; i < n; i++)
		x[i] = 0.001f * float(i % 997 + 1);
	return x;
}
} // namespace

TEST_CASE("R58 listener_places_a_sound_after_a_gap_where_its_timestamp_says")
{
	// A loopback capture sends nothing while its device is silent. The chunk after such a gap goes where its
	// timestamp falls; appended right after the chunk before, every later frame would land early.
	const std::vector<float> src = ramp(30 * kChunk);
	Ring r(40 * kChunk);
	size_t pos = 0;
	for (int k = 0; k < 5; k++, pos += kChunk)
		r.send(src, pos, kChunk, at_frame(int64_t(pos)));
	CHECK(r.written == 5 * kChunk);
	pos += 7 * kChunk; // 70 ms of nothing
	for (int k = 0; k < 5; k++, pos += kChunk)
		r.send(src, pos, kChunk, at_frame(int64_t(pos)));
	CHECK(r.written == 17 * kChunk);
	for (size_t i = 5 * kChunk; i < 12 * kChunk; i++)
		REQUIRE(r.samples[i] == 0.0f); // the gap stays silent
	for (size_t i = 12 * kChunk; i < 17 * kChunk; i++)
		REQUIRE(r.samples[i] == src[i]);
}

TEST_CASE("R58 listener_appends_through_timestamp_jitter")
{
	// Stamps off by less than 70 ms are jitter, also when that is more than a chunk (a loaded machine): every chunk
	// follows the one before, the sound is not smeared.
	const std::vector<float> src = ramp(10 * kChunk);
	Ring r(20 * kChunk);
	const int64_t jitter[] = {0, 96, -960, 48, -2400, 1440, 0, -3300, 3300, 0}; // up to 69 ms
	for (size_t k = 0; k < 10; k++)
		r.send(src, k * kChunk, kChunk, at_frame(int64_t(k * kChunk) + jitter[k]));
	CHECK(r.written == 10 * kChunk);
	for (size_t i = 0; i < 10 * kChunk; i++)
		REQUIRE(r.samples[i] == src[i]);
}

TEST_CASE("R58 listener_drops_a_chunk_stamped_over_what_it_has")
{
	// A chunk stamped 70 ms or more before where the last one ended overwrites nothing; the next one in time still
	// follows the last.
	const std::vector<float> src = ramp(20 * kChunk);
	Ring r(30 * kChunk);
	for (size_t k = 0; k < 10; k++)
		r.send(src, k * kChunk, kChunk, at_frame(int64_t(k * kChunk)));
	const std::vector<float> before(r.samples.begin(), r.samples.begin() + long(10 * kChunk));
	const std::vector<float> other(20 * kChunk, 0.5f);
	r.send(other, 0, kChunk, at_frame(int64_t(2 * kChunk)));
	CHECK(r.written == 10 * kChunk);
	CHECK(std::equal(before.begin(), before.end(), r.samples.begin()));
	r.send(src, 10 * kChunk, kChunk, at_frame(int64_t(10 * kChunk)));
	CHECK(r.written == 11 * kChunk);
	CHECK(r.samples[10 * kChunk] == src[10 * kChunk]);
}

TEST_CASE("R58 listener_places_nothing_outside_its_buffer")
{
	// Stamps far from the check's clock: nothing is written and the end stays where it was.
	const std::vector<float> src = ramp(kChunk);
	Ring r(4 * kChunk);
	r.send(src, 0, kChunk, at_frame(100 * int64_t(kChunk)));
	CHECK(r.written == 0);
	r.send(src, 0, kChunk, kBaseNs - 1000000000ull);
	CHECK(r.written == 0);
}

TEST_CASE("R58 listener_route_after_a_gap_is_found_at_its_gain")
{
	// The marker through a loopback that went quiet for 100 ms in the middle: found at its level, not read low.
	const std::vector<float> played = [] {
		std::vector<float> m = make_marker(7, int(kRate));
		for (float &v : m)
			v *= std::pow(10.0f, kMarkerFloorDb / 20.0f);
		return m;
	}();
	const size_t lag = kRate / 100; // 10 ms route
	Ring r(played.size() + size_t(kMaxLagSeconds * float(kRate)) + kChunk);
	std::vector<float> route(played.size() + lag, 0.0f);
	std::copy(played.begin(), played.end(), route.begin() + long(lag));
	const size_t gap_from = 30 * kChunk, gap_to = gap_from + 10 * kChunk;
	for (size_t pos = 0; pos + kChunk <= route.size(); pos += kChunk)
		if (pos < gap_from || pos >= gap_to)
			r.send(route, pos, kChunk, at_frame(int64_t(pos)));
	const std::vector<float> input(r.samples.begin(), r.samples.end());
	const InputResult res = analyse(played, input, int(kRate));
	CHECK(res.cls == InputClass::Hears);
	CHECK(res.gain_db == doctest::Approx(0.0).epsilon(0.5));
}

TEST_CASE("R58 listener_reads_a_route_at_its_level_in_a_surround_mix")
{
	// Only the channels that carry sound are averaged: a stereo route in 5.1 and 7.1 mixes, and a microphone that
	// the mix put on one channel, read at their own level.
	const std::vector<float> src = ramp(kChunk);
	struct Case {
		size_t channels;
		std::vector<size_t> on;
	};
	for (const Case &c :
	     {Case{2, {0, 1}}, Case{6, {0, 1}}, Case{8, {0, 1}}, Case{6, {2}}, Case{8, {2}}, Case{2, {0}}}) {
		INFO(c.channels << " channels, " << c.on.size() << " with sound");
		Ring r(2 * kChunk);
		r.send(src, 0, kChunk, at_frame(0), c.channels, c.on);
		REQUIRE(r.written == kChunk);
		for (size_t i = 0; i < kChunk; i++)
			REQUIRE(r.samples[i] == doctest::Approx(src[i]));
	}
	// two channels with different sound: their mean
	Ring r(2 * kChunk);
	std::vector<float> left(kChunk, 0.4f), right(kChunk, 0.2f), none(kChunk, 0.0f);
	const float *planes[] = {left.data(), right.data(), none.data(), none.data(), nullptr, none.data()};
	r.written = listen_place(r.buf, 0, at_frame(0), planes, 6, kChunk);
	CHECK(r.samples[0] == doctest::Approx(0.3f));
	// nothing on any channel: silence
	Ring q(2 * kChunk);
	const float *quiet[] = {none.data(), none.data()};
	q.written = listen_place(q.buf, 0, at_frame(0), quiet, 2, kChunk);
	CHECK(q.written == kChunk);
	CHECK(q.samples[0] == 0.0f);
}

TEST_CASE("R58 listener_keeps_appending_an_arrival_stamped_input_after_a_stall")
{
	// A microphone stamps its chunks by when they arrive. After a 200 ms stall of its capture thread the chunks it
	// held arrive back to back with late stamps: every one still follows the one before, nothing is moved or lost.
	const std::vector<float> src = ramp(60 * kChunk);
	Ring r(70 * kChunk, false);
	for (size_t k = 0; k < 60; k++) {
		int64_t arrival = int64_t((k + 1) * kChunk);
		if (k >= 20 && k < 40)
			arrival = std::max(arrival, int64_t(40 * kChunk)); // held from chunk 20 to 40, then all at once
		r.send(src, k * kChunk, kChunk, at_frame(arrival - int64_t(kChunk)));
	}
	CHECK(r.written == 60 * kChunk);
	for (size_t i = 0; i < 60 * kChunk; i++)
		REQUIRE(r.samples[i] == src[i]);
}

TEST_CASE("R58 listener_route_through_a_stalled_microphone_is_found_at_its_gain")
{
	// The marker through a microphone whose capture thread stalled 200 ms in the middle of it, and one that delivers
	// in bursts of 150 ms throughout: found at its level, the leak not read low.
	const std::vector<float> played = [] {
		std::vector<float> m = make_marker(11, int(kRate));
		for (float &v : m)
			v *= std::pow(10.0f, kMarkerFloorDb / 20.0f);
		return m;
	}();
	const size_t lag = 3 * kRate / 100; // 30 ms route
	std::vector<float> route(played.size() + lag + 20 * kChunk, 0.0f);
	std::copy(played.begin(), played.end(), route.begin() + long(lag));
	const int64_t stall_from = 100 * int64_t(kChunk), stall_to = stall_from + 20 * int64_t(kChunk);
	const int64_t burst = 15 * int64_t(kChunk);
	for (int pattern = 0; pattern < 2; pattern++) {
		INFO((pattern == 0 ? "one 200 ms stall" : "bursts of 150 ms"));
		Ring r(route.size() + kChunk, false);
		for (size_t pos = 0; pos + kChunk <= route.size(); pos += kChunk) {
			int64_t arrival = int64_t(pos + kChunk);
			if (pattern == 0 && arrival > stall_from && arrival <= stall_to)
				arrival = stall_to;
			if (pattern == 1)
				arrival = (arrival + burst - 1) / burst * burst;
			r.send(route, pos, kChunk, at_frame(arrival - int64_t(kChunk)));
		}
		const std::vector<float> input(r.samples.begin(), r.samples.end());
		const InputResult res = analyse(played, input, int(kRate));
		CHECK(res.cls == InputClass::Hears);
		CHECK(res.gain_db == doctest::Approx(0.0).epsilon(0.5));
	}
}

TEST_CASE("R58 listener_tells_where_its_first_sound_landed")
{
	// The check needs to know whether a copy it made was heard from the start: where the first chunk landed.
	const std::vector<float> src = ramp(10 * kChunk);
	Ring r(20 * kChunk);
	r.send(src, 0, kChunk, at_frame(int64_t(3 * kChunk)));
	CHECK(r.first == 3 * kChunk);
	r.send(src, kChunk, kChunk, at_frame(int64_t(4 * kChunk)));
	CHECK(r.first == 3 * kChunk);
	Ring q(20 * kChunk);
	q.send(src, 0, kChunk, at_frame(-int64_t(kChunk) / 2)); // half before the check's start
	CHECK(q.first == 0);
}
