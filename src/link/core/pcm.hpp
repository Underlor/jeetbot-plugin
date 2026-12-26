#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace jbl {

inline constexpr uint32_t kSendRate = 16000;             // Hz, mono, signed 16 bit
inline constexpr size_t kPacketSamples = kSendRate / 10; // 100 ms: one audio message

// The loudest sample of a message of signed 16 bit little-endian audio, 0 to 1.
float peak_s16le(std::string_view bytes);

// From the OBS mix rate, any rate, to kSendRate: a Kaiser-windowed sinc low-pass in polyphase form.
class Resampler {
public:
	explicit Resampler(uint32_t in_rate);

	// Appends to out. After n input samples in total out has got ceil(n * kSendRate / in_rate) samples in total.
	void push(const float *in, size_t n, std::vector<int16_t> &out);
	// Forgets what was heard, so that nothing of an ended session reaches the next one.
	void reset();

private:
	uint32_t up_; // out : in = up_ : down_
	uint32_t down_;
	size_t taps_;
	uint32_t phase_ = 0;
	std::vector<float> coeffs_; // up_ rows of taps_
	std::vector<float> buffer_; // input not used up yet
};

// R88: a device that was unplugged delivers nothing at all. The reader of the ring then adds zeroes at real time, so
// that the session and its claim on the channel stay alive.
class GapFiller {
public:
	static constexpr int64_t kGapMs = 300; // far longer than the chunks of any device

	// Called on every turn of the reader with the number of samples the ring just gave. Returns how many zero samples
	// to add: at most one second, so that the time a computer slept through is not filled.
	uint32_t zeros_due(int64_t now_ms, uint32_t received, uint32_t rate);
	void reset();

private:
	std::optional<int64_t> since_ms_; // the last real input, or the first turn
	uint64_t given_ = 0;              // zeroes accounted for since then
};

} // namespace jbl
