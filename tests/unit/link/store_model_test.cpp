#include "doctest.h"

#include "link/core/store_model.hpp"

#include <algorithm>
#include <string>

using namespace jbl;

TEST_CASE("bad_store_is_unlinked: R115 a broken account file counts as not linked")
{
	const RawLink good{1, "c2VhbGVk", 42, "streamer"};
	const auto link = read_link(good);
	REQUIRE(link.has_value());
	CHECK(link->refresh == "c2VhbGVk");
	CHECK(link->channel_id == 42);
	CHECK(link->channel_name == "streamer");

	CHECK_FALSE(read_link(RawLink{}).has_value());
	RawLink bad = good;
	bad.v = 2;
	CHECK_FALSE(read_link(bad).has_value());
	bad = good;
	bad.refresh.clear();
	CHECK_FALSE(read_link(bad).has_value());
	// the channel is not what makes a link: it can be asked for again, the code cannot
	RawLink unknown = good;
	unknown.channel_id = 0;
	REQUIRE(read_link(unknown).has_value());
	CHECK(read_link(unknown)->channel_id == 0);
}

TEST_CASE("R93 R99: the settings keep the name in use and the newest version seen")
{
	RawConfig raw;
	raw.v = 1;
	raw.has_listen = true;
	raw.listen = false;
	raw.host = 1;
	raw.dock_shown_once = true;
	raw.latest_seen = "1.2.0";
	const Config c = read_config(raw);
	CHECK_FALSE(c.listen);
	CHECK(c.host == 1);
	CHECK(c.dock_shown_once);
	CHECK(c.latest_seen == "1.2.0");
	raw.host = 5;
	CHECK(read_config(raw).host == 0);
}

TEST_CASE("R73: without settings, or with unreadable ones, the switch is on")
{
	CHECK(read_config(RawConfig{}).listen);
	RawConfig raw;
	raw.v = 1;
	CHECK(read_config(raw).listen);
}

TEST_CASE("R87: saved microphones, most recent first, at most 32")
{
	std::vector<SavedMic> mics;
	for (int i = 0; i < 40; i++)
		remember_mic(mics, {"u" + std::to_string(i), "Mic"});
	REQUIRE(mics.size() == kMaxSavedMics);
	CHECK(mics.front().uuid == "u39");
	CHECK(mics.back().uuid == "u8");
	remember_mic(mics, mics.back());
	CHECK(mics.size() == kMaxSavedMics);
	CHECK(mics[0].uuid == "u8");
	CHECK(mics[1].uuid == "u39");
	// one from the middle moves to the front, it is not copied there
	remember_mic(mics, mics[5]);
	const std::string moved = mics.front().uuid;
	CHECK(std::count_if(mics.begin(), mics.end(), [&](const SavedMic &m) { return m.uuid == moved; }) == 1);
	CHECK(mics[1].uuid == "u8");
	remember_mic(mics, {"u8", "Mic"});

	RawConfig raw;
	raw.v = 1;
	raw.mics = mics;
	raw.mics.insert(raw.mics.begin(), SavedMic{"", "no id"});
	raw.mics.push_back({"extra", "Mic"});
	const Config c = read_config(raw);
	REQUIRE(c.mics.size() == kMaxSavedMics);
	CHECK(c.mics.front().uuid == "u8");
}

TEST_CASE("R99: a newer version is told apart")
{
	CHECK(newer_version("1.2.0", "1.1.9"));
	CHECK(newer_version("1.10.0", "1.9.0"));
	CHECK(newer_version("2.0.0", "1.9.9"));
	CHECK(newer_version("1.2.1", "1.2.0-rc1"));
	CHECK_FALSE(newer_version("1.2.0", "1.2.0"));
	CHECK_FALSE(newer_version("1.1.0", "1.2.0"));
	for (const char *unreadable : {"", "1", "1.2", "v1.3.0", "1..3", "new"}) {
		INFO(unreadable);
		CHECK_FALSE(newer_version(unreadable, "1.2.0"));
		CHECK_FALSE(newer_version("1.2.0", unreadable));
	}
}
