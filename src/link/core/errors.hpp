#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace jbl {

// The error codes of the server, in an answer or in a status event.
enum class ServerError {
	Invalid,
	TokenInvalid,
	Forbidden,
	UpdateRequired,
	Unavailable,
	AsrUnavailable,
	Busy,
	UpstreamClosed,
	TakenOver,
	Restart,
	Disabled,
	SubscriptionRequired,
	Unknown,
};

enum class Reaction {
	Retry,           // by the backoff
	StartAgain,      // start the recognition again at once
	RetryAfterPause, // wait, then as for a busy channel
	RefreshToken,    // refresh once and sign in again; a second refusal goes to the backoff
	NotBeforeLive,   // not before the next stream, a check, or a long pause
	NotUntilUser,    // not until the user does something or OBS restarts
};

ServerError server_error(std::string_view code); // a code this version does not know -> Unknown
const char *server_error_name(ServerError);      // the code back, for the log
Reaction reaction(ServerError);

inline constexpr int64_t kAckTimeoutMs = 15000;
// R95: an answer that does not come in time counts as `unavailable`; the socket is then closed and opened again.
std::optional<ServerError> ack_overdue(int64_t sent_ms, int64_t now_ms);

// What the server says while the plugin waits for the user to allow the access (R108).
enum class DeviceAnswer {
	Pending,
	SlowDown,
	Denied,
	Expired,
	Retry, // no answer, or one that says nothing about the code
};
DeviceAnswer device_answer(std::string_view oauth_error);

// R111: a refresh unlinks the account only when the server says the refresh token is no good. A network failure or a
// lost answer (an empty string here) is retried with the same token.
bool refresh_unlinks(std::string_view oauth_error);

inline constexpr int64_t kRefreshMarginMs = 10 * 60 * 1000;
// R109: asked before a connection, never during a session.
bool needs_refresh(int64_t expires_at_ms, int64_t now_ms);

} // namespace jbl
