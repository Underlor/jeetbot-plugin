#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace jbl {

inline constexpr uint16_t kFrameSamples = 480; // 10 ms at 48 kHz

// What the network thread takes out of the ring at a time.
struct Frame {
	float s[kFrameSamples];
	uint16_t n;
	bool silent; // R78: the samples are zeroes, viewers do not hear the microphone
};

// From the audio thread to the network thread: one writer, one reader, no lock, no allocation after construction. It
// holds 6 s at 48 kHz, whatever the sizes of the chunks. The silence flag is stored with every sample, so a mute cannot
// arrive later than the audio it belongs to.
class SpscRing {
public:
	static constexpr size_t kCapacity = 6 * 48000;

	SpscRing();

	// Writer. A chunk that does not fit is dropped whole and counted, so what is queued stays in order. A silent chunk
	// is stored as zeroes.
	bool push(const float *mono, uint32_t n, bool silent);
	// Reader. Up to kFrameSamples that share one silence flag; false when the ring is empty.
	bool pop(Frame &out);
	uint64_t dropped() const; // samples

private:
	std::vector<float> samples_;
	std::vector<uint8_t> silent_;
	std::atomic<uint64_t> head_{0}; // samples written, ever
	std::atomic<uint64_t> tail_{0}; // samples read, ever
	std::atomic<uint64_t> dropped_{0};
};

} // namespace jbl
