#include "doctest.h"

#include "link/core/source_pick.hpp"

using namespace jbl;

namespace {
const SourceInfo kMic{"m1", "Mic/Aux", "wasapi_input_capture"};
const SourceInfo kHeadset{"h1", "Headset", "wasapi_input_capture"};
const SourceInfo kCard{"c1", "Capture card", "dshow_input"};
const SourceInfo kGame{"g1", "Desktop", "wasapi_output_capture"};
} // namespace

TEST_CASE("pick_by_uuid: R87 the first saved source that exists, of any kind")
{
	const std::vector<SavedMic> saved{{"gone", "Old"}, {"c1", "renamed since"}, {"m1", "Mic/Aux"}};
	const Pick p = pick_source(saved, {kMic, kCard}, {});
	CHECK(p.uuid == "c1");
	CHECK_FALSE(p.ambiguous);
}

TEST_CASE("pick_by_name: R86 R87 a source re-created under the same name is found again")
{
	const std::vector<SavedMic> saved{{"old", "Headset"}};
	CHECK(pick_source(saved, {kMic, kHeadset}, {}).uuid == "h1");
	// a uuid match anywhere in the list comes before a name match
	const std::vector<SavedMic> two{{"old", "Headset"}, {"m1", "Mic/Aux"}};
	CHECK(pick_source(two, {kHeadset, kMic}, {}).uuid == "m1");
}

TEST_CASE("pick_by_name: R86 a name alone never picks another kind of source")
{
	const std::vector<SavedMic> saved{{"old", "Capture card"}};
	const Pick p = pick_source(saved, {kCard, kGame}, {});
	CHECK(p.uuid.empty());
	CHECK_FALSE(p.ambiguous);
}

TEST_CASE("pick_only_candidate: R85 the only microphone is chosen without a question")
{
	CHECK(pick_source({}, {kGame, kHeadset, kCard}, {}).uuid == "h1");
	// a Mic/Aux channel is a candidate whatever its kind, and is counted once
	const SourceInfo channel{"x1", "Aux", "some_capture"};
	CHECK(pick_source({}, {channel, kGame}, {"x1"}).uuid == "x1");
	CHECK(pick_source({}, {kMic}, {"m1"}).uuid == "m1");
}

TEST_CASE("pick_ambiguous: R89 two candidates and nothing saved")
{
	const Pick p = pick_source({}, {kMic, kHeadset}, {"m1"});
	CHECK(p.uuid.empty());
	CHECK(p.ambiguous);
	CHECK(pick_source({{"old", "Old"}}, {kMic, kHeadset}, {}).ambiguous);
}

TEST_CASE("pick_nothing: R85 a source that is no microphone is never picked by itself")
{
	const Pick p = pick_source({{"old", "Old"}}, {kCard, kGame}, {});
	CHECK(p.uuid.empty());
	CHECK_FALSE(p.ambiguous);
	CHECK(pick_source({}, {}, {"m1"}).uuid.empty());
}

TEST_CASE("R89: the input capture kinds")
{
	for (const char *kind :
	     {"wasapi_input_capture", "asio_input_capture", "pulse_input_capture", "alsa_input_capture"})
		CHECK(input_capture_kind(kind));
	CHECK_FALSE(input_capture_kind("wasapi_output_capture"));
	CHECK_FALSE(input_capture_kind("pulse_output_capture"));
	CHECK_FALSE(input_capture_kind(""));
}
