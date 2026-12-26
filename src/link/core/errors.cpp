#include "link/core/errors.hpp"

namespace jbl {

namespace {

struct Code {
	const char *text;
	ServerError error;
};

constexpr Code kCodes[] = {
	{"invalid", ServerError::Invalid},
	{"token_invalid", ServerError::TokenInvalid},
	{"forbidden", ServerError::Forbidden},
	{"update_required", ServerError::UpdateRequired},
	{"unavailable", ServerError::Unavailable},
	{"asr_unavailable", ServerError::AsrUnavailable},
	{"busy", ServerError::Busy},
	{"upstream_closed", ServerError::UpstreamClosed},
	{"taken_over", ServerError::TakenOver},
	{"restart", ServerError::Restart},
	{"disabled", ServerError::Disabled},
	{"subscription_required", ServerError::SubscriptionRequired},
};

} // namespace

ServerError server_error(std::string_view code)
{
	for (const Code &c : kCodes)
		if (code == c.text)
			return c.error;
	return ServerError::Unknown;
}

const char *server_error_name(ServerError error)
{
	for (const Code &c : kCodes)
		if (c.error == error)
			return c.text;
	return "unknown";
}

Reaction reaction(ServerError error)
{
	switch (error) {
	case ServerError::Restart:
		return Reaction::StartAgain;
	case ServerError::TakenOver:
		return Reaction::RetryAfterPause;
	case ServerError::TokenInvalid:
		return Reaction::RefreshToken;
	case ServerError::Disabled:
	case ServerError::SubscriptionRequired:
		return Reaction::NotBeforeLive;
	case ServerError::Invalid:
	case ServerError::Forbidden:
	case ServerError::UpdateRequired:
		return Reaction::NotUntilUser;
	case ServerError::Unavailable:
	case ServerError::AsrUnavailable:
	case ServerError::Busy:
	case ServerError::UpstreamClosed:
	case ServerError::Unknown:
		break;
	}
	return Reaction::Retry;
}

std::optional<ServerError> ack_overdue(int64_t sent_ms, int64_t now_ms)
{
	if (now_ms - sent_ms < kAckTimeoutMs)
		return std::nullopt;
	return ServerError::Unavailable;
}

DeviceAnswer device_answer(std::string_view oauth_error)
{
	if (oauth_error == "authorization_pending")
		return DeviceAnswer::Pending;
	if (oauth_error == "slow_down")
		return DeviceAnswer::SlowDown;
	if (oauth_error == "access_denied")
		return DeviceAnswer::Denied;
	if (oauth_error == "expired_token")
		return DeviceAnswer::Expired;
	return DeviceAnswer::Retry;
}

bool refresh_unlinks(std::string_view oauth_error)
{
	return oauth_error == "invalid_grant";
}

bool needs_refresh(int64_t expires_at_ms, int64_t now_ms)
{
	return expires_at_ms - now_ms < kRefreshMarginMs;
}

} // namespace jbl
