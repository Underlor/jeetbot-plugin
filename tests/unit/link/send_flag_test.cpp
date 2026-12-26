#include "doctest.h"

#include "link/core/send_flag.hpp"

using jbl::SendFlag;

TEST_CASE("send_flag_starts_closed_and_follows_the_ui")
{
	SendFlag flag;
	CHECK_FALSE(flag.open());
	flag.set(true, flag.cuts());
	CHECK(flag.open());
	flag.set(false, flag.cuts());
	CHECK_FALSE(flag.open());
}

// R74: what was decided before the stop signal does not open the flag after it
TEST_CASE("send_flag_cut_beats_a_decision_taken_before_it")
{
	SendFlag flag;
	flag.set(true, flag.cuts());
	const auto before = flag.cuts();
	flag.cut();
	CHECK_FALSE(flag.open());
	flag.set(true, before);
	CHECK_FALSE(flag.open());
	flag.set(true, flag.cuts()); // the next look, which has seen the stop
	CHECK(flag.open());
}

// R74: a UI thread that hangs or dies stops repeating it, and the sound stops
TEST_CASE("send_flag_holds_for_three_seconds_unless_it_is_said_again")
{
	using std::chrono::milliseconds;
	SendFlag flag;
	const auto start = SendFlag::Clock::now();
	flag.set(true, flag.cuts(), start);
	CHECK(flag.open(start + milliseconds(2999)));
	CHECK_FALSE(flag.open(start + milliseconds(3000)));
	flag.set(true, flag.cuts(), start + milliseconds(4000));
	CHECK(flag.open(start + milliseconds(5000)));
}
