#include "doctest.h"

#include "core/settings.hpp"

#include <limits>

using namespace jbm;

namespace {
RawSettings raw(const char *mode, bool has_db, double db, bool muted = false, long long v = 1)
{
	RawSettings r;
	r.present = true;
	r.v = v;
	r.mode = mode;
	r.has_db = has_db;
	r.db = db;
	r.muted = muted;
	return r;
}
} // namespace

TEST_CASE("absent_is_off")
{
	// R21: a source we never touched must not be switched on by a default
	const SourceSettings s = normalize(RawSettings{});
	CHECK(s.mode == Mode::Off);
	CHECK_FALSE(s.has_db);
	CHECK_FALSE(s.muted);
}

TEST_CASE("unknown_mode_is_off")
{
	// R42: a mode this version does not know reads as off
	CHECK(normalize(raw("offset", true, -10)).mode == Mode::Off);
	CHECK(normalize(raw("", true, -10)).mode == Mode::Off);
	CHECK(normalize(raw("own", true, -10)).mode == Mode::Own);
}

TEST_CASE("future_version_reads_known_fields")
{
	// R42: data written by a newer version is still read, so a downgrade loses nothing
	const SourceSettings s = normalize(raw("own", true, -12.5, true, 2));
	CHECK(s.mode == Mode::Own);
	CHECK(s.has_db);
	CHECK(s.db == -12.5f);
	CHECK(s.muted);
}

TEST_CASE("non_finite_and_out_of_range_db")
{
	// R21: bad saved data must not become gain, and a silent level must not come back loud
	const double inf = std::numeric_limits<double>::infinity();
	const double nan = std::numeric_limits<double>::quiet_NaN();
	for (double bad : {-inf, nan, -200.0, -1e300}) {
		const SourceSettings s = normalize(raw("own", true, bad));
		CHECK(s.has_db);
		CHECK(s.db == -96.0f);
	}
	for (double loud : {inf, 12.0, 1e300}) {
		const SourceSettings s = normalize(raw("own", true, loud));
		CHECK(s.has_db);
		CHECK(s.db == 0.0f);
	}
	CHECK_FALSE(normalize(raw("own", false, 0)).has_db);
}

TEST_CASE("muted_without_mode")
{
	// the muted flag survives while the ear is off
	const SourceSettings s = normalize(raw("off", false, 0, true));
	CHECK(s.mode == Mode::Off);
	CHECK(s.muted);
}

TEST_CASE("mode_name")
{
	CHECK(std::string(mode_name(Mode::Off)) == "off");
	CHECK(std::string(mode_name(Mode::Own)) == "own");
}
