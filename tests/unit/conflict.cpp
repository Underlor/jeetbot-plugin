#include "doctest.h"

#include "core/conflict.hpp"

using namespace jbm;

namespace {
DeviceMatch win(const char *cap, const char *mon, const char *def = "")
{
	return match_device_ids(cap, mon, def, IdRules::Windows);
}
DeviceMatch pulse(const char *cap, const char *mon)
{
	return match_device_ids(cap, mon, "", IdRules::Pulse);
}
Capture cap(DeviceMatch m, bool active = true, bool muted = false, float mul = 1.0f)
{
	return Capture{m, active, muted, mul};
}
} // namespace

TEST_CASE("R33 windows: an empty id on either side never matches")
{
	CHECK(win("", "default", "x") == DeviceMatch::No);
	CHECK(win("default", "", "x") == DeviceMatch::No);
	CHECK(win("", "", "x") == DeviceMatch::No);
}

TEST_CASE("R31 windows: default/default is a match without knowing the default id")
{
	CHECK(win("default", "default") == DeviceMatch::Yes);
	CHECK(win("default", "default", "{dev}") == DeviceMatch::Yes);
}

TEST_CASE("R31 windows: explicit ids compare by exact equality")
{
	CHECK(win("{a}", "{a}") == DeviceMatch::Yes);
	CHECK(win("{a}", "{b}") == DeviceMatch::No);
	CHECK(win("{a}", "{A}") == DeviceMatch::No);
}

TEST_CASE("R31 R49 windows: default resolves to the default endpoint on one side")
{
	// catches a missed conflict: capture on "default", monitoring on the endpoint that is the default
	CHECK(win("default", "{a}", "{a}") == DeviceMatch::Yes);
	CHECK(win("{a}", "default", "{a}") == DeviceMatch::Yes);
	// catches a false block on the recommended "other monitoring device" fix
	CHECK(win("default", "{b}", "{a}") == DeviceMatch::No);
	CHECK(win("{b}", "default", "{a}") == DeviceMatch::No);
}

TEST_CASE("R33 windows: default with an unknown default id is Unknown, not No")
{
	CHECK(win("default", "{a}", "") == DeviceMatch::Unknown);
	CHECK(win("{a}", "default", "") == DeviceMatch::Unknown);
}

TEST_CASE("R33 pulse: the four combinations measured on the sound server")
{
	CHECK(pulse("default", "default") == DeviceMatch::Yes);
	CHECK(pulse("mon.monitor", "mon") == DeviceMatch::Yes);
	CHECK(pulse("default", "mon") == DeviceMatch::Unknown);
	CHECK(pulse("mon.monitor", "default") == DeviceMatch::Unknown);
}

TEST_CASE("R31 pulse: equal ids match, unrelated ids do not, the suffix is one-directional")
{
	CHECK(pulse("mon", "mon") == DeviceMatch::Yes);
	CHECK(pulse("mon.monitor", "other") == DeviceMatch::No);
	CHECK(pulse("other.monitor", "mon") == DeviceMatch::No);
	CHECK(pulse("mon", "mon.monitor") == DeviceMatch::No);
	CHECK(pulse("", "mon") == DeviceMatch::No);
	CHECK(pulse("mon", "") == DeviceMatch::No);
}

TEST_CASE("R32 capture_live: muted, fader at zero and inactive captures are not live")
{
	CHECK(capture_live(cap(DeviceMatch::Yes)));
	// catches blocking users who muted Desktop Audio
	CHECK_FALSE(capture_live(cap(DeviceMatch::Yes, true, true)));
	CHECK_FALSE(capture_live(cap(DeviceMatch::Yes, true, false, 0.0f)));
	CHECK_FALSE(capture_live(cap(DeviceMatch::Yes, true, false, 0.0001f)));
	CHECK(capture_live(cap(DeviceMatch::Yes, true, false, 0.0002f)));
	CHECK_FALSE(capture_live(cap(DeviceMatch::Yes, false)));
}

TEST_CASE("R31 R32 conflict_active: empty list and non-matching captures give no conflict")
{
	CHECK_FALSE(conflict_active({}));
	CHECK_FALSE(conflict_active({cap(DeviceMatch::No)}));
	CHECK(conflict_active({cap(DeviceMatch::Yes)}));
	// an undecidable match blocks: fail-safe
	CHECK(conflict_active({cap(DeviceMatch::Unknown)}));
	CHECK_FALSE(conflict_active({cap(DeviceMatch::Yes, true, true)}));
	CHECK_FALSE(conflict_active({cap(DeviceMatch::Yes, true, false, 0.0f)}));
	CHECK_FALSE(conflict_active({cap(DeviceMatch::Yes, false)}));
}

TEST_CASE("R48 conflict_active: two captures, only the second is live")
{
	CHECK(conflict_active({cap(DeviceMatch::Yes, false), cap(DeviceMatch::Yes)}));
	CHECK(conflict_active({cap(DeviceMatch::Yes, true, true), cap(DeviceMatch::Unknown)}));
	// the live one matches nothing: the dead matching one does not count
	CHECK_FALSE(conflict_active({cap(DeviceMatch::Yes, false), cap(DeviceMatch::No)}));
}

TEST_CASE("R53 any_capture_live: a live capture on another device is no conflict but is live")
{
	const std::vector<Capture> other{cap(DeviceMatch::No)};
	CHECK_FALSE(conflict_active(other));
	CHECK(any_capture_live(other));
	CHECK_FALSE(any_capture_live({}));
	CHECK_FALSE(any_capture_live({cap(DeviceMatch::Yes, true, true), cap(DeviceMatch::No, false)}));
	CHECK(any_capture_live({cap(DeviceMatch::Yes, false), cap(DeviceMatch::No)}));
}
