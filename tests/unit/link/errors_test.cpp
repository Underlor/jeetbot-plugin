#include "doctest.h"

#include "link/core/errors.hpp"

using namespace jbl;

TEST_CASE("every_code_has_a_reaction: R95 R96 R97 R98 the table of the server's codes")
{
	struct Row {
		const char *code;
		ServerError error;
		Reaction reaction;
	};
	const Row rows[] = {
		{"asr_unavailable", ServerError::AsrUnavailable, Reaction::Retry},
		{"busy", ServerError::Busy, Reaction::Retry},
		{"unavailable", ServerError::Unavailable, Reaction::Retry},
		{"upstream_closed", ServerError::UpstreamClosed, Reaction::Retry},
		{"restart", ServerError::Restart, Reaction::StartAgain},
		{"taken_over", ServerError::TakenOver, Reaction::RetryAfterPause},
		{"token_invalid", ServerError::TokenInvalid, Reaction::RefreshToken},
		{"subscription_required", ServerError::SubscriptionRequired, Reaction::NotBeforeLive},
		{"disabled", ServerError::Disabled, Reaction::NotBeforeLive},
		{"forbidden", ServerError::Forbidden, Reaction::NotUntilUser},
		{"update_required", ServerError::UpdateRequired, Reaction::NotUntilUser},
		{"invalid", ServerError::Invalid, Reaction::NotUntilUser},
		{"plugin_active", ServerError::Unknown, Reaction::Retry},
		{"a_code_of_tomorrow", ServerError::Unknown, Reaction::Retry},
		{"", ServerError::Unknown, Reaction::Retry},
	};
	for (const Row &row : rows) {
		INFO(row.code);
		CHECK(server_error(row.code) == row.error);
		CHECK(reaction(row.error) == row.reaction);
		if (row.error != ServerError::Unknown) // and back, for the log
			CHECK(server_error_name(row.error) == std::string_view(row.code));
	}
}

TEST_CASE("R112: a token another copy replaced costs one refresh, not the link")
{
	CHECK(reaction(server_error("token_invalid")) == Reaction::RefreshToken);
}

TEST_CASE("no_ack_in_time_is_unavailable: R95 after 15 s without an answer")
{
	CHECK_FALSE(ack_overdue(1000, 1000).has_value());
	CHECK_FALSE(ack_overdue(1000, 15999).has_value());
	const auto late = ack_overdue(1000, 16000);
	REQUIRE(late.has_value());
	CHECK(*late == ServerError::Unavailable);
	CHECK(reaction(*late) == Reaction::Retry);
}

TEST_CASE("R108: a refused and an expired code are told apart")
{
	CHECK(device_answer("authorization_pending") == DeviceAnswer::Pending);
	CHECK(device_answer("slow_down") == DeviceAnswer::SlowDown);
	CHECK(device_answer("access_denied") == DeviceAnswer::Denied);
	CHECK(device_answer("expired_token") == DeviceAnswer::Expired);
	CHECK(device_answer("") == DeviceAnswer::Retry);
	CHECK(device_answer("server_error") == DeviceAnswer::Retry);
}

TEST_CASE("R111: only invalid_grant unlinks, a network failure or a lost answer does not")
{
	CHECK(refresh_unlinks("invalid_grant"));
	for (const char *other : {"", "invalid_client", "invalid_scope", "server_error", "temporarily_unavailable"}) {
		INFO(other);
		CHECK_FALSE(refresh_unlinks(other));
	}
}

TEST_CASE("R109: a connection refreshes first when the token has less than ten minutes left")
{
	CHECK_FALSE(needs_refresh(600000, 0));
	CHECK(needs_refresh(599999, 0));
	CHECK(needs_refresh(0, 5000)); // expired
}
