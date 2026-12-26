#include "link/core/pcm.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numeric>

namespace jbl {

namespace {

constexpr double kPi = 3.14159265358979323846;
// Filter length: 4 ms at the input rate (192 taps at 48 kHz). With a Kaiser window for 60 dB of stop-band attenuation
// this gives a transition about 900 Hz wide; centred on 7.2 kHz it keeps speech flat up to 6.7 kHz and is fully down
// before 8 kHz, so nothing above the new Nyquist frequency folds back. Cost: about 3 million multiplications a second,
// delay 2 ms.
constexpr uint32_t kHalfPerSecond = 500; // half of the filter lasts 1/500 s
constexpr double kCutoffHz = 7200.0;
constexpr double kBeta = 5.653; // Kaiser, 60 dB

// Modified Bessel function of the first kind, order 0, by its series.
double bessel_i0(double x)
{
	double term = 1.0, sum = 1.0;
	for (int k = 1; k < 32; k++) {
		term *= (x / (2.0 * k)) * (x / (2.0 * k));
		sum += term;
	}
	return sum;
}

// The low-pass at distance d (in input samples) from its centre.
double kernel(double d, double half, double cutoff)
{
	const double edge = d / half;
	if (std::fabs(edge) > 1.0)
		return 0.0;
	const double x = 2.0 * cutoff * d;
	const double sinc = x == 0.0 ? 1.0 : std::sin(kPi * x) / (kPi * x);
	return sinc * bessel_i0(kBeta * std::sqrt(1.0 - edge * edge)) / bessel_i0(kBeta);
}

int16_t to_s16(float v)
{
	if (!std::isfinite(v))
		return 0;
	return int16_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
}

} // namespace

float peak_s16le(std::string_view bytes)
{
	int loudest = 0;
	for (size_t i = 0; i + 1 < bytes.size(); i += 2) {
		const auto low = static_cast<uint8_t>(bytes[i]);
		const auto high = static_cast<uint8_t>(bytes[i + 1]);
		const auto sample = static_cast<int16_t>(low | (high << 8));
		loudest = std::max(loudest, std::abs(static_cast<int>(sample)));
	}
	return static_cast<float>(loudest) / 32768.0f;
}

Resampler::Resampler(uint32_t in_rate)
{
	const uint32_t common = std::gcd(in_rate, kSendRate);
	up_ = kSendRate / common;
	down_ = in_rate / common;
	const size_t half = (in_rate + kHalfPerSecond - 1) / kHalfPerSecond;
	taps_ = 2 * half;
	// cycles per input sample; the second bound matters only below 16 kHz
	const double cutoff = std::min(kCutoffHz / double(in_rate), 0.45);

	coeffs_.resize(size_t(up_) * taps_);
	std::vector<double> row(taps_);
	for (uint32_t phase = 0; phase < up_; phase++) {
		double sum = 0.0;
		for (size_t j = 0; j < taps_; j++) {
			const double d = double(j) - double(half) + 1.0 - double(phase) / double(up_);
			row[j] = kernel(d, double(half), cutoff);
			sum += row[j];
		}
		// every phase passes a constant level unchanged
		for (size_t j = 0; j < taps_; j++)
			coeffs_[size_t(phase) * taps_ + j] = float(row[j] / sum);
	}
	reset();
}

void Resampler::reset()
{
	buffer_.assign(taps_ - 1, 0.0f);
	phase_ = 0;
}

void Resampler::push(const float *in, size_t n, std::vector<int16_t> &out)
{
	buffer_.insert(buffer_.end(), in, in + n);
	size_t pos = 0;
	while (pos + taps_ <= buffer_.size()) {
		const float *row = coeffs_.data() + size_t(phase_) * taps_;
		float y = 0.0f;
		for (size_t j = 0; j < taps_; j++)
			y += row[j] * buffer_[pos + j];
		out.push_back(to_s16(y));
		phase_ += down_;
		pos += phase_ / up_;
		phase_ %= up_;
	}
	buffer_.erase(buffer_.begin(), buffer_.begin() + std::ptrdiff_t(pos));
}

uint32_t GapFiller::zeros_due(int64_t now_ms, uint32_t received, uint32_t rate)
{
	if (received > 0 || !since_ms_) {
		since_ms_ = now_ms;
		given_ = 0;
		return 0;
	}
	const int64_t silent_ms = now_ms - *since_ms_;
	if (silent_ms < kGapMs)
		return 0;
	const uint64_t want = uint64_t(silent_ms) * rate / 1000;
	const uint64_t due = want - given_;
	given_ = want;
	return uint32_t(std::min<uint64_t>(due, rate));
}

void GapFiller::reset()
{
	since_ms_.reset();
	given_ = 0;
}

} // namespace jbl
