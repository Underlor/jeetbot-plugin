#include "core/gain.hpp"

#include <cmath>
#include <cstdio>

namespace jbm {

namespace {
// The OBS mixer fader curve: db = -(R+O) * ((R+O)/O)^(-pos) + O
constexpr double kRange = 96.0, kOffset = 6.0;
constexpr double kRatio = (kRange + kOffset) / kOffset;
} // namespace

float db_to_mul(float db)
{
	if (std::isnan(db) || db <= kMinDb)
		return 0.0f;
	if (db > kMaxDb)
		return 1.0f;
	return std::pow(10.0f, db / 20.0f);
}

float mul_to_db(float mul)
{
	if (!(mul > 0.0f))
		return -INFINITY;
	return 20.0f * std::log10(mul);
}

float pos_to_db(float pos)
{
	if (!(pos > 0.0f))
		return -INFINITY;
	if (pos >= 1.0f)
		return 0.0f;
	return float(-(kRange + kOffset) * std::pow(kRatio, -double(pos)) + kOffset);
}

float db_to_pos(float db)
{
	if (std::isnan(db) || db <= kMinDb)
		return 0.0f;
	if (db >= kMaxDb)
		return 1.0f;
	return float(-std::log((kOffset - double(db)) / (kRange + kOffset)) / std::log(kRatio));
}

float clamp_db(float db)
{
	if (std::isnan(db) || db < kMinDb)
		return kMinDb;
	if (db > kMaxDb)
		return kMaxDb;
	return db;
}

std::string format_db(float db)
{
	if (std::isnan(db) || db <= kMinDb)
		return "-inf";
	char buf[32];
	std::snprintf(buf, sizeof buf, "%.1f", double(db));
	return buf;
}

} // namespace jbm
