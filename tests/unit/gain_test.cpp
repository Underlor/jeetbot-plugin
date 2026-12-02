#include "doctest.h"

#include "core/gain.hpp"

#include <cmath>
#include <limits>

using namespace jbm;

TEST_CASE("roundtrip_pos_db_pos")
{
	// a lossy conversion makes the slider snap to another position
	for (int i = 0; i <= 1000; i++) {
		const float pos = float(i) / 1000.0f;
		CHECK(std::fabs(db_to_pos(pos_to_db(pos)) - pos) < 1e-4f);
	}
}

TEST_CASE("known_points")
{
	// a curve that differs from the OBS mixer fader would put the slider out of step with it
	CHECK(pos_to_db(1.0f) == doctest::Approx(0.0f).epsilon(1e-4));
	CHECK(pos_to_db(0.5f) == doctest::Approx(-18.74f).epsilon(1e-3));
	CHECK(pos_to_db(0.0f) == -std::numeric_limits<float>::infinity());
	CHECK(db_to_pos(0.0f) == 1.0f);
	CHECK(db_to_pos(kMinDb) == 0.0f);
}

TEST_CASE("edges")
{
	// NaN or infinity must never reach the device as a gain
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();
	CHECK(db_to_mul(nan) == 0.0f);
	CHECK(db_to_mul(-inf) == 0.0f);
	CHECK(db_to_mul(-96.0f) == 0.0f);
	CHECK(db_to_mul(3.0f) == 1.0f);
	CHECK(db_to_mul(inf) == 1.0f);
	CHECK(db_to_mul(0.0f) == doctest::Approx(1.0f));
	CHECK(db_to_mul(-20.0f) == doctest::Approx(0.1f));
	CHECK(mul_to_db(0.0f) == -inf);
	CHECK(mul_to_db(-1.0f) == -inf);
	CHECK(mul_to_db(nan) == -inf);
	CHECK(mul_to_db(0.1f) == doctest::Approx(-20.0f));
	CHECK(db_to_pos(nan) == 0.0f);
	CHECK(pos_to_db(nan) == -inf);
}

TEST_CASE("clamp")
{
	// the bottom of the slider must be a level that can be saved and still plays as silence
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();
	CHECK(clamp_db(-inf) == -96.0f);
	CHECK(clamp_db(nan) == -96.0f);
	CHECK(clamp_db(-200.0f) == -96.0f);
	CHECK(clamp_db(3.0f) == 0.0f);
	CHECK(clamp_db(inf) == 0.0f);
	CHECK(clamp_db(-18.0f) == -18.0f);
	CHECK(db_to_mul(clamp_db(pos_to_db(0.0f))) == 0.0f);
	CHECK(std::isfinite(clamp_db(pos_to_db(0.0f))));
}

TEST_CASE("format")
{
	CHECK(format_db(-18.0f) == "-18.0");
	CHECK(format_db(0.0f) == "0.0");
	CHECK(format_db(-96.0f) == "-inf");
	CHECK(format_db(-std::numeric_limits<float>::infinity()) == "-inf");
	CHECK(format_db(-95.9f) == "-95.9");
}
