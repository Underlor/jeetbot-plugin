#include "doctest.h"

#include "link/core/decide.hpp"

#include <vector>

using namespace jbl;

namespace {
constexpr int64_t kNow = 100000000;

// linked, switch on, a microphone, nothing going on
Facts idle()
{
	Facts f;
	f.linked = true;
	f.enabled = true;
	f.source_found = true;
	f.now_ms = kNow;
	return f;
}

Facts streaming()
{
	Facts f = idle();
	f.live = true;
	f.sock = Sock::Listening;
	return f;
}

Facts refused(ServerError code, int64_t age)
{
	Facts f = streaming();
	f.sock = Sock::Down;
	f.refusal = Refusal{code, kNow - age};
	return f;
}

const ServerError kCodes[] = {
	ServerError::Invalid,        ServerError::TokenInvalid,   ServerError::Forbidden,
	ServerError::UpdateRequired, ServerError::Unavailable,    ServerError::AsrUnavailable,
	ServerError::Busy,           ServerError::UpstreamClosed, ServerError::TakenOver,
	ServerError::Restart,        ServerError::Disabled,       ServerError::SubscriptionRequired,
	ServerError::Unknown,
};
} // namespace

TEST_CASE("never_sends_when: R71 R72 R79 R89 the whole table of facts")
{
	std::vector<std::optional<Refusal>> refusals{std::nullopt};
	for (ServerError code : kCodes)
		for (int64_t age : {int64_t(0), int64_t(31000), int64_t(11 * 60 * 1000)})
			refusals.push_back(Refusal{code, kNow - age});
	const std::optional<int64_t> lost[] = {std::nullopt, kNow, kNow - 10000, kNow - 40000};

	int cases = 0, leaks = 0, held_back = 0, sockets = 0;
	for (int bits = 0; bits < 64; bits++) {
		for (int64_t check_left_ms : {int64_t(0), int64_t(1), kCheckMs}) {
			for (Sock sock : {Sock::Closed, Sock::Connecting, Sock::Listening, Sock::Down}) {
				for (const auto &refusal : refusals) {
					for (const auto &lost_at : lost) {
						Facts f;
						f.linked = bits & 1;
						f.enabled = bits & 2;
						f.source_found = bits & 4;
						f.source_ambiguous = bits & 8;
						f.live = bits & 16;
						f.muted = bits & 32;
						f.check_left_ms = check_left_ms;
						f.sock = sock;
						f.refusal = refusal;
						f.source_lost_at_ms = lost_at;
						f.now_ms = kNow;
						const Decision d = decide(f);
						cases++;

						// No microphone audio leaves the computer unless the switch is on, the plugin is
						// linked, and either a live output is active or a check the user started is running.
						const bool switch_on = f.enabled;
						const bool plugin_linked = f.linked;
						const bool output_live = f.live;
						const bool check_running = f.check_left_ms > 0;
						const bool allowed = switch_on && plugin_linked &&
								     (output_live || check_running);
						if (d.may_send && !allowed)
							leaks++;
						// and with a microphone and no refusal, what is allowed is also done
						if (allowed && f.source_found && !f.refusal && !d.may_send)
							held_back++;
						if (d.may_send != d.want_socket)
							sockets++;
					}
				}
			}
		}
	}
	CHECK(cases == 64 * 3 * 4 * 40 * 4);
	CHECK(leaks == 0);
	CHECK(held_back == 0);
	CHECK(sockets == 0);
}

TEST_CASE("R71: not linked, nothing happens")
{
	Facts f = streaming();
	f.linked = false;
	const Decision d = decide(f);
	CHECK_FALSE(d.want_socket);
	CHECK_FALSE(d.may_send);
	CHECK(d.status == Status::NotLinked);
}

TEST_CASE("R72: linked without a live output, no socket, waiting for the stream")
{
	const Decision d = decide(idle());
	CHECK_FALSE(d.want_socket);
	CHECK_FALSE(d.may_send);
	CHECK(d.status == Status::Waiting);
}

TEST_CASE("R73: a live output opens the socket, listening once the server takes the audio")
{
	Facts f = streaming();
	for (Sock sock : {Sock::Closed, Sock::Connecting}) {
		f.sock = sock;
		const Decision d = decide(f);
		CHECK(d.want_socket);
		CHECK(d.may_send);
		CHECK(d.status == Status::NoConnection);
	}
	f.sock = Sock::Listening;
	CHECK(decide(f).status == Status::Listening);
}

TEST_CASE("R74 R75 R76 R77: which outputs are live")
{
	const OutputFact stream{true, true, false, 1}, recording{false, true, false, 2}, camera{false, true, false, 0};
	const OutputFact delayed{true, true, true, 1}; // told to stop, still sending the delayed part
	const OutputFact idle_output{true, false, false, 4}, second{true, true, false, 8};

	// R77: an output that reconnects by itself stays active and is not stopping
	CHECK(live_state({stream}).live);
	CHECK_FALSE(live_state({}).live);
	// R75: a recording, a replay buffer or the virtual camera is not a stream
	CHECK_FALSE(live_state({recording, camera}).live);
	CHECK_FALSE(live_state({delayed, recording}).live); // R74
	CHECK(live_state({delayed}).tracks == 0);
	CHECK_FALSE(live_state({idle_output}).live);
	// R76: live while at least one is
	const LiveState two = live_state({stream, second, delayed, recording, idle_output});
	CHECK(two.live);
	CHECK(two.tracks == 9);
	CHECK(live_state({delayed, second}).live);
}

TEST_CASE("R79: the switch turned off during a stream stops at once")
{
	Facts f = streaming();
	f.enabled = false;
	const Decision d = decide(f);
	CHECK_FALSE(d.want_socket);
	CHECK_FALSE(d.may_send);
	CHECK(d.status == Status::Off);
	f.check_left_ms = kCheckMs;
	f.live = false;
	CHECK_FALSE(decide(f).may_send);
}

TEST_CASE("muted_is_silent_not_stopped: R78 the session stays, the dock says muted")
{
	Facts f = streaming();
	f.muted = true;
	Decision d = decide(f);
	CHECK(d.want_socket);
	CHECK(d.may_send);
	CHECK(d.status == Status::Muted);
	f.live = false;
	CHECK(decide(f).status == Status::Muted);

	CHECK(on_air_for_viewers(false, true, false, 1.0f, 1, 1));
	CHECK_FALSE(on_air_for_viewers(true, true, false, 1.0f, 1, 1));   // muted, push-to-talk
	CHECK_FALSE(on_air_for_viewers(false, false, false, 1.0f, 1, 1)); // not in the program
	CHECK_FALSE(on_air_for_viewers(false, true, true, 1.0f, 1, 1));   // monitor only
	CHECK_FALSE(on_air_for_viewers(false, true, false, 0.0f, 1, 1));  // fader at zero
}

TEST_CASE("recording_track_only_is_silent: R78 R86 only the tracks of the live outputs count")
{
	CHECK_FALSE(on_air_for_viewers(false, true, false, 1.0f, 2, 1));
	CHECK_FALSE(on_air_for_viewers(false, true, false, 1.0f, 0, 1));
	// the bits above the six tracks stay set in OBS
	CHECK_FALSE(on_air_for_viewers(false, true, false, 1.0f, 0xFFFFFFC0u, 1));
	CHECK(on_air_for_viewers(false, true, false, 1.0f, 0xFF, 1));
	CHECK(on_air_for_viewers(false, true, false, 1.0f, 2, 3));
	CHECK_FALSE(on_air_for_viewers(false, true, false, 1.0f, 0xFF, 0)); // a live output without audio
}

TEST_CASE("R81: a check listens without a stream, the track rule does not apply")
{
	Facts f = idle();
	f.check_left_ms = kCheckMs;
	f.sock = Sock::Listening;
	const Decision d = decide(f);
	CHECK(d.want_socket);
	CHECK(d.may_send);
	CHECK_FALSE(d.end_check);
	CHECK(d.status == Status::Checking);
	f.muted = true; // the words would never come: the reason is said, and the check goes on
	CHECK(decide(f).status == Status::Muted);
	CHECK(decide(f).may_send);

	CHECK(on_air_for_viewers(false, true, false, 1.0f, 2, kAnyTrack));
	CHECK(on_air_for_viewers(false, true, false, 1.0f, 0, kAnyTrack));
	// the mute and program rules do apply
	CHECK_FALSE(on_air_for_viewers(true, true, false, 1.0f, 2, kAnyTrack));
	CHECK_FALSE(on_air_for_viewers(false, false, false, 1.0f, 2, kAnyTrack));
}

TEST_CASE("check_expires: R81 R84 five minutes on a clock that runs through sleep")
{
	CHECK(check_left(std::nullopt, kNow) == 0);
	CHECK(check_left(kNow, kNow) == 300000);
	CHECK(check_left(kNow, kNow + 299999) == 1);
	CHECK(check_left(kNow, kNow + 300000) == 0);
	// R84: the computer slept through the end
	CHECK(check_left(kNow, kNow + 3600000) == 0);

	Facts f = idle();
	f.check_left_ms = check_left(kNow, kNow + 300000);
	CHECK_FALSE(decide(f).may_send);
}

TEST_CASE("check_ends_when_live_starts: R82 R83 the check is over once a stream runs")
{
	Facts f = streaming();
	f.check_left_ms = 1000;
	const Decision d = decide(f);
	CHECK(d.end_check);
	// R83: the live phrase, nothing to check
	CHECK(d.status == Status::Listening);
	f.linked = false;
	CHECK(decide(f).end_check);
	CHECK_FALSE(decide(streaming()).end_check);
}

TEST_CASE("stream_during_check_keeps_session: R82 no gap, then it ends with the stream")
{
	Facts f = idle();
	f.check_left_ms = 1000;
	f.sock = Sock::Listening;
	Decision d = decide(f);
	CHECK(d.may_send);
	f.live = true;
	d = decide(f);
	CHECK(d.want_socket);
	CHECK(d.may_send);
	CHECK(d.end_check);
	// what the owner of the check does with end_check, then the stream stops
	f.check_left_ms = 0;
	f.live = false;
	d = decide(f);
	CHECK_FALSE(d.want_socket);
	CHECK_FALSE(d.may_send);
}

TEST_CASE("R85: a lost source keeps the session for 30 s, and is said after 3 s")
{
	Facts f = streaming();
	f.source_found = false;
	f.source_lost_at_ms = kNow - 2999;
	Decision d = decide(f);
	CHECK(d.may_send);
	CHECK(d.status == Status::Listening);
	f.source_lost_at_ms = kNow - 3000;
	d = decide(f);
	CHECK(d.may_send);
	CHECK(d.status == Status::NoMicrophone);
	f.source_lost_at_ms = kNow - 29999;
	CHECK(decide(f).may_send);
	f.source_lost_at_ms = kNow - 30000;
	d = decide(f);
	CHECK_FALSE(d.want_socket);
	CHECK_FALSE(d.may_send);
	CHECK(d.status == Status::NoMicrophone);
	f.source_ambiguous = true;
	CHECK(decide(f).status == Status::NoMicrophone);
}

TEST_CASE("R89: several microphones and none chosen: nothing is sent")
{
	Facts f = streaming();
	f.source_found = false;
	f.source_ambiguous = true;
	const Decision d = decide(f);
	CHECK_FALSE(d.want_socket);
	CHECK_FALSE(d.may_send);
	CHECK(d.status == Status::ChooseMicrophone);
}

TEST_CASE("R90: a dropped socket keeps collecting, to send it after the reconnect")
{
	Facts f = streaming();
	f.sock = Sock::Down;
	const Decision d = decide(f);
	CHECK(d.want_socket);
	CHECK(d.may_send);
	CHECK(d.status == Status::NoConnection);
}

TEST_CASE("R95: recognition unavailable or a busy channel is retried")
{
	for (ServerError code : {ServerError::AsrUnavailable, ServerError::Unavailable, ServerError::Busy}) {
		const Decision d = decide(refused(code, 3600000));
		CHECK(d.want_socket);
		CHECK(d.may_send);
		CHECK(d.status == Status::Refused);
	}
}

TEST_CASE("R96 R97: no subscription or switched off: ten minutes without a new try")
{
	for (ServerError code : {ServerError::SubscriptionRequired, ServerError::Disabled}) {
		Facts f = refused(code, 599999);
		Decision d = decide(f);
		CHECK_FALSE(d.want_socket);
		CHECK_FALSE(d.may_send);
		CHECK(d.status == Status::Refused);
		f.live = false;
		CHECK(decide(f).status == Status::Refused);
		d = decide(refused(code, 600000));
		CHECK(d.want_socket);
		CHECK(d.status == Status::NoConnection);
	}
}

TEST_CASE("R98: an old plugin, a foreign account or a bad request are not tried again")
{
	for (ServerError code : {ServerError::UpdateRequired, ServerError::Forbidden, ServerError::Invalid}) {
		const Decision d = decide(refused(code, 3600000));
		CHECK_FALSE(d.want_socket);
		CHECK_FALSE(d.may_send);
		CHECK(d.status == Status::Refused);
	}
}

TEST_CASE("R112: a microphone taken over is left alone for 30 s")
{
	CHECK_FALSE(decide(refused(ServerError::TakenOver, 29999)).want_socket);
	const Decision d = decide(refused(ServerError::TakenOver, 30000));
	CHECK(d.want_socket);
	CHECK(d.status == Status::NoConnection);
}

TEST_CASE("status_order: R72 R78 one status, the earlier one wins")
{
	Facts f = refused(ServerError::Busy, 0);
	f.linked = false;
	f.source_found = false;
	f.enabled = false;
	f.muted = true;
	CHECK(decide(f).status == Status::NotLinked);
	f.linked = true;
	CHECK(decide(f).status == Status::NoMicrophone);
	f.source_found = true;
	CHECK(decide(f).status == Status::Refused);
	f.refusal.reset();
	CHECK(decide(f).status == Status::Off); // nothing is wanted, so nothing is missing
	f.enabled = true;
	CHECK(decide(f).status == Status::NoConnection);
	f.sock = Sock::Listening;
	f.live = false;
	f.check_left_ms = 1;
	CHECK(decide(f).status == Status::Muted);
	f.muted = false;
	CHECK(decide(f).status == Status::Checking);
	f.check_left_ms = 0;
	f.live = true;
	CHECK(decide(f).status == Status::Listening);
	f.live = false;
	CHECK(decide(f).status == Status::Waiting);
}
