#include "doctest.h"

#include "link/core/ring.hpp"

#include <algorithm>
#include <memory>
#include <thread>
#include <vector>

using namespace jbl;

namespace {
// samples count up, so that a lost, doubled or reordered one is seen
std::vector<float> counting(uint32_t &next, uint32_t n)
{
	std::vector<float> chunk(n);
	for (float &s : chunk)
		s = float(next++);
	return chunk;
}
} // namespace

TEST_CASE("ring_wraps: R90 audio keeps its order over many turns of the ring")
{
	auto ring = std::make_unique<SpscRing>();
	uint32_t written = 0, read = 0;
	Frame frame;
	while (written < SpscRing::kCapacity * 3) {
		const std::vector<float> chunk = counting(written, 1024);
		REQUIRE(ring->push(chunk.data(), 1024, false));
		while (ring->pop(frame)) {
			REQUIRE(frame.n <= kFrameSamples);
			CHECK_FALSE(frame.silent);
			for (uint16_t i = 0; i < frame.n; i++)
				REQUIRE(frame.s[i] == float(read++));
		}
	}
	CHECK(read == written);
	CHECK(ring->dropped() == 0);
}

TEST_CASE("R78: a muted chunk leaves the ring as zeroes, marked, and never mixed with sound")
{
	auto ring = std::make_unique<SpscRing>();
	const std::vector<float> sound(100, 0.5f);
	REQUIRE(ring->push(sound.data(), 100, false));
	REQUIRE(ring->push(sound.data(), 100, true));
	REQUIRE(ring->push(sound.data(), 100, false));
	const bool silent[] = {false, true, false};
	Frame frame;
	for (bool muted : silent) {
		REQUIRE(ring->pop(frame));
		CHECK(frame.silent == muted);
		CHECK(frame.n == 100);
		for (uint16_t i = 0; i < frame.n; i++)
			CHECK(frame.s[i] == (muted ? 0.0f : 0.5f));
	}
	CHECK_FALSE(ring->pop(frame));
}

TEST_CASE("R90: the ring holds six seconds in chunks of any size")
{
	for (uint32_t size : {441u, 480u, 1024u}) {
		auto ring = std::make_unique<SpscRing>();
		const std::vector<float> chunk(size, 0.1f);
		size_t held = 0;
		while (ring->push(chunk.data(), size, false))
			held += size;
		constexpr size_t kSixSeconds = 6 * 48000;
		CHECK(held > kSixSeconds - size);
		CHECK(held <= kSixSeconds);
		CHECK(ring->dropped() == size);
	}
}

TEST_CASE("ring_full_counts_and_keeps_order: a reader that falls behind loses the newest chunks")
{
	auto ring = std::make_unique<SpscRing>();
	uint32_t next = 0;
	constexpr uint32_t kChunk = 4800;
	const uint32_t fits = uint32_t(SpscRing::kCapacity / kChunk);
	for (uint32_t i = 0; i < fits; i++)
		REQUIRE(ring->push(counting(next, kChunk).data(), kChunk, false));
	CHECK_FALSE(ring->push(counting(next, kChunk).data(), kChunk, false));
	CHECK(ring->dropped() == kChunk);

	Frame frame;
	uint32_t read = 0;
	while (ring->pop(frame))
		for (uint16_t i = 0; i < frame.n; i++)
			REQUIRE(frame.s[i] == float(read++));
	CHECK(read == fits * kChunk);
}

TEST_CASE("ring_full_counts_and_keeps_order: one writer and one reader on two threads")
{
	auto ring = std::make_unique<SpscRing>();
	constexpr uint32_t kTotal = 4000000, kChunk = 1024; // below 2^24: every number is a float
	uint64_t lost = 0, retries = 0;
	std::thread writer([&] {
		std::vector<float> chunk(kChunk);
		for (uint32_t first = 0; first < kTotal; first += kChunk) {
			for (uint32_t i = 0; i < kChunk; i++)
				chunk[i] = float(first + i);
			if (!ring->push(chunk.data(), kChunk, false))
				lost += kChunk;
		}
		// the end mark, which the reader waits for
		const float end = -1.0f;
		while (!ring->push(&end, 1, false))
			retries++;
	});

	Frame frame;
	float last = -1.0f;
	uint64_t got = 0;
	bool ordered = true, done = false;
	while (!done) {
		if (!ring->pop(frame)) {
			std::this_thread::yield();
			continue;
		}
		for (uint16_t i = 0; i < frame.n; i++) {
			if (frame.s[i] < 0.0f) {
				done = true;
				break;
			}
			ordered = ordered && frame.s[i] > last;
			last = frame.s[i];
			got++;
		}
	}
	writer.join();
	CHECK(ordered);
	// every sample was either read or counted as dropped
	CHECK(ring->dropped() == lost + retries);
	CHECK(got + lost == (uint64_t(kTotal) + kChunk - 1) / kChunk * kChunk);
}
