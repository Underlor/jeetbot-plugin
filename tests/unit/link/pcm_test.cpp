#include "doctest.h"

#include "link/core/pcm.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <vector>

using namespace jbl;

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr float kAmplitude = 0.5f;

std::vector<float> tone(uint32_t rate, double hz, size_t n)
{
	std::vector<float> out(n);
	for (size_t i = 0; i < n; i++)
		out[i] = kAmplitude * float(std::sin(2.0 * kPi * hz * double(i) / double(rate)));
	return out;
}

std::vector<int16_t> resample(uint32_t rate, const std::vector<float> &in, size_t chunk)
{
	Resampler r(rate);
	std::vector<int16_t> out;
	for (size_t at = 0; at < in.size(); at += chunk)
		r.push(in.data() + at, std::min(chunk, in.size() - at), out);
	return out;
}

// level of the steady part in dB relative to the input tone
double level_db(const std::vector<int16_t> &out)
{
	double sum = 0.0;
	size_t n = 0;
	for (size_t i = 160; i < out.size(); i++, n++)
		sum += double(out[i]) * double(out[i]);
	const double rms = std::sqrt(sum / double(n)) / 32767.0;
	return 20.0 * std::log10(rms / (double(kAmplitude) / std::sqrt(2.0)));
}
} // namespace

TEST_CASE("R73: a 1 kHz tone keeps its level at 16 kHz")
{
	for (uint32_t rate : {44100u, 48000u, 96000u}) {
		INFO(rate);
		const std::vector<int16_t> out = resample(rate, tone(rate, 1000.0, rate), 1024);
		CHECK(std::fabs(level_db(out)) < 0.5);
	}
}

TEST_CASE("R73: what is above 8 kHz does not fold back into the speech")
{
	for (uint32_t rate : {44100u, 48000u, 96000u}) {
		INFO(rate);
		for (double hz : {8200.0, 10000.0, 15000.0}) {
			INFO(hz);
			CHECK(level_db(resample(rate, tone(rate, hz, rate), 1024)) < -40.0);
		}
	}
}

TEST_CASE("R73: a minute of 100 ms frames gives 100 ms frames, with no drift")
{
	for (uint32_t rate : {44100u, 48000u, 88200u}) {
		INFO(rate);
		Resampler r(rate);
		const std::vector<float> chunk(rate / 10, 0.0f);
		std::vector<int16_t> out;
		size_t total = 0;
		for (size_t k = 1; k <= 600; k++) {
			out.clear();
			r.push(chunk.data(), chunk.size(), out);
			REQUIRE(out.size() >= kPacketSamples - 1);
			REQUIRE(out.size() <= kPacketSamples + 1);
			total += out.size();
			REQUIRE(total + 1 >= k * kPacketSamples);
			REQUIRE(total <= k * kPacketSamples + 1);
		}
	}
}

TEST_CASE("R73: the cuts between chunks are not heard")
{
	for (uint32_t rate : {44100u, 48000u}) {
		INFO(rate);
		const std::vector<float> in = tone(rate, 1000.0, rate);
		const std::vector<int16_t> whole = resample(rate, in, in.size());
		for (size_t chunk : {1u, 441u, 1024u}) {
			INFO(chunk);
			CHECK(resample(rate, in, chunk) == whole);
		}
	}
}

TEST_CASE("R73: a level above full scale is clipped, a broken sample is silence")
{
	const std::vector<int16_t> loud = resample(48000, std::vector<float>(4800, 3.0f), 4800);
	CHECK(loud.back() == 32767);
	const std::vector<int16_t> broken = resample(48000, std::vector<float>(4800, std::nanf("")), 4800);
	CHECK(broken.back() == 0);
}

TEST_CASE("R74: nothing of an ended session reaches the next one")
{
	Resampler r(48000);
	std::vector<int16_t> out;
	const std::vector<float> loud(4800, 0.9f), quiet(4800, 0.0f);
	r.push(loud.data(), loud.size(), out);
	r.reset();
	out.clear();
	r.push(quiet.data(), quiet.size(), out);
	CHECK(std::all_of(out.begin(), out.end(), [](int16_t s) { return s == 0; }));
}

TEST_CASE("R88: a device that delivers nothing is filled with zeroes at real time")
{
	GapFiller filler;
	CHECK(filler.zeros_due(1000, 480, 48000) == 0);
	uint64_t zeros = 0;
	for (int64_t now = 1010; now < 1300; now += 10)
		CHECK(filler.zeros_due(now, 0, 48000) == 0);
	for (int64_t now = 1300; now <= 11000; now += 10)
		zeros += filler.zeros_due(now, 0, 48000);
	CHECK(zeros == 10 * 48000);
	// the device is back
	CHECK(filler.zeros_due(11010, 480, 48000) == 0);
	CHECK(filler.zeros_due(11020, 0, 48000) == 0);
}

TEST_CASE("R88: no drift at 44.1 kHz, and a device that never delivered is filled too")
{
	GapFiller filler;
	uint64_t zeros = 0;
	for (int64_t now = 0; now <= 60000; now += 7)
		zeros += filler.zeros_due(now, 0, 44100);
	CHECK(zeros == uint64_t(59997) * 44100 / 1000);
}

TEST_CASE("R84 R88: the time a computer slept is not filled")
{
	GapFiller filler;
	CHECK(filler.zeros_due(0, 480, 48000) == 0);
	CHECK(filler.zeros_due(3600000, 0, 48000) == 48000);
	CHECK(filler.zeros_due(3600010, 0, 48000) == 480);
	filler.reset();
	CHECK(filler.zeros_due(7200000, 0, 48000) == 0);
}

TEST_CASE("the level of a message is its loudest sample, whatever its sign")
{
	const auto bytes = [](std::initializer_list<int16_t> samples) {
		std::string out;
		for (const int16_t s : samples) {
			out.push_back(static_cast<char>(static_cast<uint16_t>(s) & 0xff));
			out.push_back(static_cast<char>(static_cast<uint16_t>(s) >> 8));
		}
		return out;
	};
	CHECK(peak_s16le("") == 0.0f);
	CHECK(peak_s16le(bytes({0, 0, 0})) == 0.0f);
	CHECK(peak_s16le(bytes({100, -16384, 200})) == 0.5f);
	CHECK(peak_s16le(bytes({-32768, 1})) == 1.0f);
}
