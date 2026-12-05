#include "core/marker.hpp"

#include <algorithm>
#include <cmath>

namespace jbm {

namespace {
constexpr double kPi = 3.14159265358979323846;

// xorshift32: the same numbers from the same seed with every compiler and standard library
struct XorShift {
	uint32_t s;
	// Consecutive seeds start far apart: the seed goes through a 32-bit mixing function first.
	explicit XorShift(uint32_t seed) : s(mix(seed)) {}
	static uint32_t mix(uint32_t h)
	{
		h ^= h >> 16;
		h *= 0x85ebca6bu;
		h ^= h >> 13;
		h *= 0xc2b2ae35u;
		h ^= h >> 16;
		return h ? h : 0x9e3779b9u;
	}
	uint32_t next()
	{
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		return s;
	}
	// in [-1, 1]
	double signed_unit() { return double(next()) / 4294967295.0 * 2.0 - 1.0; }
};
} // namespace

std::vector<float> make_marker(uint32_t seed, int rate, float seconds, float f0, float f1)
{
	const size_t n = rate > 0 && seconds > 0 ? size_t(std::lround(double(seconds) * rate)) : 0;
	std::vector<float> out(n);
	if (n == 0)
		return out;

	XorShift rng(seed);
	const double fa = f0 * (1.0 + kMarkerSeedSpread * rng.signed_unit());
	const double fb = f1 * (1.0 + kMarkerSeedSpread * rng.signed_unit());
	const double phase0 = kPi * rng.signed_unit();
	const double t_total = double(n) / rate;
	const double k = std::log(fb / fa) / t_total; // instantaneous frequency fa * exp(k t)
	const size_t fade = std::min(n / 2, size_t(std::lround(double(kMarkerFadeSeconds) * rate)));

	for (size_t i = 0; i < n; i++) {
		const double t = double(i) / rate;
		const double phase = phase0 + 2.0 * kPi * fa * (std::exp(k * t) - 1.0) / k;
		double env = 1.0;
		const size_t from_edge = std::min(i, n - 1 - i);
		if (from_edge < fade)
			env = 0.5 - 0.5 * std::cos(kPi * double(from_edge) / double(fade));
		out[i] = float(env * std::sin(phase));
	}
	return out;
}

double marker_send_at(size_t sent, int rate, float lead_seconds)
{
	return rate > 0 ? std::max(0.0, double(sent) / rate - double(lead_seconds)) : 0.0;
}

float marker_level_db(const std::vector<float> &backgrounds_db)
{
	float level = kMarkerFloorDb;
	for (float b : backgrounds_db)
		if (b + kMarkerAboveBackgroundDb > level) // NaN never raises it
			level = b + kMarkerAboveBackgroundDb;
	return std::min(level, kMarkerCapDb);
}

} // namespace jbm
