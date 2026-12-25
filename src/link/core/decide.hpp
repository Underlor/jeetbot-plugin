#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "link/core/errors.hpp"

namespace jbl {

inline constexpr int64_t kCheckMs = 5 * 60 * 1000;         // R81
inline constexpr int64_t kSourceMissingSaidMs = 3000;      // R85
inline constexpr int64_t kSourceMissingStopMs = 30000;     // R85
inline constexpr int64_t kRefusalPauseMs = 10 * 60 * 1000; // R96, R97
inline constexpr int64_t kTakenOverPauseMs = 30000;

enum class Sock {
	Closed,
	Connecting, // until the server has accepted the recognition
	Listening,  // the server takes the audio
	Down,       // lost, waiting for the backoff
};

// The last refusal of the server, kept while it applies. The owner drops it when the user acts, and also at the start of
// a stream or of a check when the reaction is NotBeforeLive.
struct Refusal {
	ServerError code;
	int64_t at_ms;
};

struct Facts {
	bool linked = false;
	bool enabled = false; // the switch «listen to the microphone»
	bool source_found = false;
	bool source_ambiguous = false;            // several microphones and none chosen (R89)
	bool live = false;                        // a live output is active
	bool muted = false;                       // viewers do not hear the microphone (R78)
	std::optional<int64_t> source_lost_at_ms; // set when the source that was in use went away (R85)
	int64_t check_left_ms = 0;
	Sock sock = Sock::Closed;
	std::optional<Refusal> refusal;
	int64_t now_ms = 0; // a monotonic clock that runs through sleep
};

// The status line, one at a time; the earlier one wins.
enum class Status {
	NotLinked,
	NoMicrophone,
	ChooseMicrophone,
	Refused, // the text is the one of Facts::refusal
	NoConnection,
	Off,
	Checking,
	Listening,
	Muted,
	Waiting,
};

struct Decision {
	bool want_socket = false;
	bool may_send = false;  // the send flag: microphone audio may leave the computer
	bool end_check = false; // R82: a stream started, the check is over
	Status status = Status::NotLinked;
};

Decision decide(const Facts &);

// R84: what is left of a check, on the clock of Facts::now_ms. A check is never stored.
int64_t check_left(std::optional<int64_t> started_ms, int64_t now_ms);

struct OutputFact {
	bool service; // sends to a streaming service; a recording or a virtual camera does not (R75)
	bool active;
	bool stopping;  // told to stop: with a stream delay it stays active long after (R74)
	uint32_t track; // the bit of the audio track the viewers hear
};

struct LiveState {
	bool live = false;
	uint32_t tracks = 0;
};

// R76: live while at least one output is.
LiveState live_state(const std::vector<OutputFact> &outputs);

// live_tracks of a check without a stream: the track rule does not apply (R81).
inline constexpr uint32_t kAnyTrack = UINT32_MAX;

// R78: false means that zeroes are sent in place of the microphone. No lock, no allocation: the audio thread may ask.
bool on_air_for_viewers(bool obs_muted, bool active, bool monitor_only, float volume, uint32_t source_mixers,
			uint32_t live_tracks);

} // namespace jbl
