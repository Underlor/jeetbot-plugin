#include "doctest.h"

#include "link/core/backoff.hpp"
#include "link/net/oauth.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

using namespace jbl;
using Kind = AccountEvent::Kind;
using Why = AccountEvent::Why;

namespace {

bool has(const std::string &text, const std::string &part)
{
	return text.find(part) != std::string::npos;
}

// Everything around the account: a server that answers as the real one, the file, the clock, and what the account said.
struct World {
	// the server
	std::string code_state = "authorization_pending"; // "approved", or the error it answers with
	std::string refresh_error;                        // "": a renewal works
	std::string down;                                 // calls to a URL that holds this get no answer
	bool lose_answer = false;                         // the next call is carried out, its answer never arrives
	std::string channels =
		R"([{"id":7,"name":"other","is_owner":false},{"id":42,"name":"streamer","is_owner":true}])";
	bool me_answers = true;
	std::vector<HttpRequest> requests;
	int issued = 0;
	std::string code_lifetime = "1800", token_lifetime = "3600"; // expires_in, seconds

	// the file and the clock
	std::optional<Link> file;
	bool writable = true;
	int erased = 0;
	int64_t now = 1000000;

	// what the account said
	std::vector<AccountEvent> events;
	std::vector<std::string> log;

	Hosts hosts;
	Account account{{[this] { return hosts.api(); },
			 [this](const std::string &code) { return hosts.link_page(code); },
			 [this](WsClient::Open outcome) {
				 hosts.report(outcome == WsClient::Open::Transport || outcome == WsClient::Open::Tls);
			 },
			 [this](const AccountEvent &event) { events.push_back(event); },
			 [this](const std::string &line) {
				 log.push_back(line);
			 }},
			{[this] { return file; },
			 [this](const Link &link) {
				 if (writable)
					 file = link;
				 return writable;
			 },
			 [this] {
				 file.reset();
				 erased++;
			 }},
			[this](const HttpRequest &request) { return serve(request); },
			[this] {
				return now;
			}};

	HttpReply answer(long status, const std::string &body) { return {WsClient::Open::Ok, false, status, body}; }

	HttpReply tokens(const std::string &refresh)
	{
		return answer(200, R"({"access_token":"access-secret-)" + std::to_string(++issued) +
					   R"(","expires_in":)" + token_lifetime + R"(,"refresh_token":")" + refresh +
					   R"("})");
	}

	HttpReply serve(const HttpRequest &request)
	{
		requests.push_back(request);
		if (!down.empty() && has(request.url, down))
			return {};
		const HttpReply reply = route(request);
		if (lose_answer) {
			lose_answer = false;
			return {};
		}
		return reply;
	}

	HttpReply route(const HttpRequest &request)
	{
		if (has(request.url, "/o/device-authorization/"))
			return answer(
				200,
				R"({"device_code":"device-secret","user_code":"ABCD1234","expires_in":)" +
					code_lifetime +
					R"(,"interval":5,"verification_uri_complete":"https://jeetbot.cc/elsewhere"})");
		if (has(request.url, "/o/revoke_token/"))
			return answer(200, "");
		if (has(request.url, "/api/oauth/me/")) {
			if (!me_answers)
				return {};
			return answer(200, R"({"user_id":7,"login":"streamer","channels":)" + channels + "}");
		}
		if (has(request.form, "grant_type=refresh_token")) {
			if (!refresh_error.empty())
				return answer(400, R"({"error":")" + refresh_error + R"("})");
			return tokens("refresh-secret");
		}
		if (code_state != "approved")
			return answer(400, R"({"error":")" + code_state + R"("})");
		return tokens("refresh-secret");
	}

	int calls(const std::string &part) const
	{
		return static_cast<int>(std::count_if(requests.begin(), requests.end(), [&](const HttpRequest &r) {
			return has(r.url, part) || has(r.form, part);
		}));
	}

	// Runs the account as its thread does, up to the given time from now.
	void wait(int64_t ms)
	{
		const int64_t until = now + ms;
		for (int turn = 0; turn < 1000; turn++) {
			const std::optional<int64_t> next = account.run();
			if (!next || *next > until)
				break;
			now = std::max(now, *next);
		}
		now = until;
		account.run();
	}

	std::vector<Kind> kinds() const
	{
		std::vector<Kind> out;
		for (const AccountEvent &event : events)
			out.push_back(event.kind);
		return out;
	}

	const AccountEvent &last() const
	{
		REQUIRE_FALSE(events.empty());
		return events.back();
	}

	void already_linked()
	{
		file = Link{"refresh-secret", 42, "streamer"};
		account.start();
		account.run();
	}

	void link()
	{
		account.begin_link();
		code_state = "approved";
		wait(5000);
	}
};

} // namespace

TEST_CASE("the code is shown, asked about once per interval, and links the account")
{
	World w;
	w.account.start();
	CHECK(w.events.empty());
	CHECK_FALSE(w.account.run().has_value());

	w.account.begin_link();
	REQUIRE(w.last().kind == Kind::Code);
	CHECK(w.last().user_code == "ABCD1234");
	CHECK(w.last().verification_uri_complete == "https://jeetbot.cc/oauth/device?user_code=ABCD1234");
	CHECK(w.last().interval_ms == 5000);
	CHECK(w.last().expires_in_ms == 1800000);
	CHECK(w.requests.back().url == "https://apiv2.jeetbot.cc/o/device-authorization/");
	CHECK(w.requests.back().form ==
	      "client_id=izMYykICzrWKKUCyv2RreNXcqPd5xkFsm4eeZ2Ll&scope=profile%3Aread%20microphone%3Astream");

	w.wait(4999);
	CHECK(w.calls("/o/token/") == 0);
	w.wait(1);
	CHECK(w.calls("/o/token/") == 1);
	CHECK(has(w.requests.back().form, "grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code&"));
	CHECK(has(w.requests.back().form, "&device_code=device-secret"));
	w.wait(5000);
	CHECK(w.calls("/o/token/") == 2);

	w.code_state = "approved";
	w.wait(5000);
	REQUIRE(w.last().kind == Kind::Linked);
	CHECK(w.last().channel_id == 42);
	CHECK(w.last().channel_name == "streamer");
	CHECK(w.last().saved);
	CHECK(w.requests.back().bearer == "access-secret-1");
	REQUIRE(w.file.has_value());
	CHECK(w.file->refresh == "refresh-secret");
	CHECK(w.account.access_token(false) == "access-secret-1");
	CHECK_FALSE(w.account.run().has_value());

	// a linked account does not ask for another code
	const size_t before = w.requests.size();
	w.account.begin_link();
	CHECK(w.requests.size() == before);
}

TEST_CASE("an absurd lifetime from the server is cut to ten years, not overflowed")
{
	World w;
	// more seconds than fit into 64 bits as milliseconds
	w.code_lifetime = w.token_lifetime = "9300000000000000";
	w.account.begin_link();
	REQUIRE(w.last().kind == Kind::Code);
	CHECK(w.last().expires_in_ms == 10LL * 365 * 24 * 3600 * 1000);
	w.code_state = "approved";
	w.wait(5000);
	CHECK(w.account.access_token(false) == "access-secret-1");
}

TEST_CASE("R108: a refused code ends the linking")
{
	World w;
	w.account.begin_link();
	w.code_state = "access_denied";
	w.wait(5000);
	REQUIRE(w.last().kind == Kind::LinkFailed);
	CHECK(w.last().why == Why::Denied);
	w.wait(60000);
	CHECK(w.calls("/o/token/") == 1);
	CHECK_FALSE(w.file.has_value());
}

TEST_CASE("R108: a code that expired is not asked about any more")
{
	World w;
	w.account.begin_link();
	w.wait(1800000);
	REQUIRE(w.last().kind == Kind::LinkFailed);
	CHECK(w.last().why == Why::Expired);
	const int asked = w.calls("/o/token/");
	CHECK(asked == 359); // every 5 s of the half hour, not at its end
	CHECK_FALSE(w.account.run().has_value());

	// the server's own word about it ends the linking too
	World other;
	other.account.begin_link();
	other.code_state = "expired_token";
	other.wait(5000);
	CHECK(other.last().why == Why::Expired);
	other.wait(60000);
	CHECK(other.calls("/o/token/") == 1);
}

TEST_CASE("a server that says slow_down is asked less often, and «Cancel» stops the asking")
{
	World w;
	w.account.begin_link();
	w.code_state = "slow_down";
	w.wait(5000);
	w.wait(9999);
	CHECK(w.calls("/o/token/") == 1);
	w.wait(1);
	CHECK(w.calls("/o/token/") == 2);
	w.account.cancel_link();
	CHECK_FALSE(w.account.run().has_value());
	w.wait(600000);
	CHECK(w.calls("/o/token/") == 2);
}

TEST_CASE("link_page_uses_the_current_host: R93 the code is asked on the other name when the first gives no answer")
{
	World w;
	w.down = "jeetbot.cc";
	w.account.begin_link();
	REQUIRE(w.last().kind == Kind::Code);
	CHECK(w.last().verification_uri_complete == "https://jeetbot.app/oauth/device?user_code=ABCD1234");
	CHECK(w.calls("apiv2.jeetbot.cc") == 3);
	CHECK(w.calls("apiv2.jeetbot.app") == 1);

	// with neither name answering it gives up and says so
	World none;
	none.down = "jeetbot";
	none.account.begin_link();
	REQUIRE(none.last().kind == Kind::LinkFailed);
	CHECK(none.last().why == Why::NoAnswer);
	CHECK(none.requests.size() == 4);
	CHECK_FALSE(none.account.run().has_value());

	// a refusal is an answer: asked once, on the same name
	World refused;
	refused.account.begin_link();
	CHECK(refused.requests.size() == 1);
}

TEST_CASE("R72: a linked account renews its sign-in once at the start")
{
	World w;
	w.already_linked();
	REQUIRE(w.events.size() == 1);
	CHECK(w.last().kind == Kind::Linked);
	CHECK(w.last().channel_name == "streamer");
	REQUIRE(w.requests.size() == 1);
	CHECK(w.requests[0].url == "https://apiv2.jeetbot.cc/o/token/");
	CHECK(w.requests[0].form == "grant_type=refresh_token&client_id=izMYykICzrWKKUCyv2RreNXcqPd5xkFsm4eeZ2Ll"
				    "&refresh_token=refresh-secret");
	CHECK_FALSE(w.account.run().has_value());
	w.wait(24 * 3600 * 1000);
	CHECK(w.requests.size() == 1);
}

TEST_CASE("R109: a token with less than ten minutes left is renewed before it is given out")
{
	World w;
	w.already_linked();
	CHECK(w.account.access_token(false) == "access-secret-1");
	w.now += 3000000; // ten minutes left
	CHECK(w.account.access_token(false) == "access-secret-1");
	w.now += 1;
	CHECK(w.account.access_token(false).empty());
	CHECK(w.account.run() == std::nullopt);
	CHECK(w.account.access_token(false) == "access-secret-2");
	CHECK(w.calls("grant_type=refresh_token") == 2);
}

TEST_CASE("R110: a token the server refused is renewed, one that came since is tried first")
{
	World w;
	w.already_linked();
	CHECK(w.account.access_token(false) == "access-secret-1");
	CHECK(w.account.access_token(true).empty());
	w.account.run();
	CHECK(w.calls("grant_type=refresh_token") == 2);
	// still the answer to the refused one: the new token has not been handed out yet
	CHECK(w.account.access_token(true) == "access-secret-2");
	w.account.run();
	CHECK(w.calls("grant_type=refresh_token") == 2);
}

TEST_CASE("invalid_grant_unlinks: R110 an account disconnected on the site is forgotten")
{
	World w;
	w.refresh_error = "invalid_grant";
	w.already_linked();
	CHECK(w.last().kind == Kind::Disconnected);
	CHECK(w.erased == 1);
	CHECK_FALSE(w.file.has_value());
	CHECK(w.account.access_token(false).empty());
	w.wait(600000);
	CHECK(w.requests.size() == 1);
}

TEST_CASE("R112: a sign-in another copy of OBS saved meanwhile is not erased")
{
	World w;
	w.already_linked();
	w.file = Link{"refresh-newer", 42, "streamer"}; // the other copy disconnected and linked again
	w.refresh_error = "invalid_grant";
	CHECK(w.account.access_token(false) == "access-secret-1");
	w.now += 3600000;
	CHECK(w.account.access_token(false).empty());
	const size_t before = w.requests.size();
	w.account.run();
	CHECK(w.erased == 0);
	CHECK(w.last().kind == Kind::Linked);
	w.refresh_error.clear();
	w.account.run();
	REQUIRE(w.requests.size() == before + 2);
	CHECK(has(w.requests.back().form, "refresh_token=refresh-newer"));
	CHECK_FALSE(w.account.access_token(false).empty());
}

TEST_CASE("network_error_is_not_unlink: R111 a renewal without an answer is tried again by the backoff")
{
	World w;
	w.down = "jeetbot";
	w.already_linked();
	CHECK(w.kinds() == std::vector<Kind>{Kind::Linked});
	CHECK(w.erased == 0);
	const std::optional<int64_t> again = w.account.run();
	REQUIRE(again.has_value());
	CHECK(*again >= w.now + 800);
	CHECK(*again <= w.now + 1200);
	w.wait(799);
	CHECK(w.requests.size() == 1);
	// asking for a token meanwhile does not bring the next attempt forward
	CHECK(w.account.access_token(false).empty());
	w.account.run();
	CHECK(w.requests.size() == 1);
	w.wait(600000);
	CHECK(w.requests.size() > 10);
	CHECK(w.requests.size() < 30);
	CHECK(w.erased == 0);
	// R93: the other name had its turn meanwhile
	CHECK(w.calls("jeetbot.app") > 0);
	w.down.clear();
	w.wait(36000);
	CHECK_FALSE(w.account.access_token(false).empty());
}

TEST_CASE("R111: a server that answers with anything but invalid_grant does not unlink")
{
	World w;
	w.refresh_error = "invalid_client";
	w.already_linked();
	w.wait(5000);
	CHECK(w.erased == 0);
	CHECK(w.requests.size() > 1);
}

TEST_CASE("lost_answer_retries_with_the_same_token: R111 the refresh token does not change")
{
	World w;
	w.lose_answer = true;
	w.already_linked();
	CHECK(w.account.access_token(false).empty());
	w.wait(1200);
	CHECK(w.account.access_token(false) == "access-secret-2");
	REQUIRE(w.requests.size() == 2);
	CHECK(w.requests[1].form == w.requests[0].form);
	CHECK(w.erased == 0);
}

TEST_CASE("R113: an account that owns no channel is not linked")
{
	World w;
	w.channels = R"([{"id":7,"name":"other","is_owner":false}])";
	w.link();
	REQUIRE(w.last().kind == Kind::LinkFailed);
	CHECK(w.last().why == Why::NoChannel);
	CHECK_FALSE(w.file.has_value());
	CHECK(w.erased == 0); // nothing was written, so whatever another copy wrote is left alone
	CHECK(has(w.requests.back().url, "/o/revoke_token/"));
	CHECK(has(w.requests.back().form, "token=refresh-secret"));
	CHECK(w.account.access_token(false).empty());
}

TEST_CASE("R80: a link the server has given is written although the question about the channel got no answer")
{
	World w;
	w.me_answers = false;
	w.account.begin_link();
	w.code_state = "approved";
	w.now += 5000;
	w.account.run();
	REQUIRE(w.file.has_value());
	CHECK(w.file->refresh == "refresh-secret");
	CHECK(w.file->channel_id == 0);
	CHECK(w.last().kind == Kind::Linked);
	CHECK(w.last().channel_id == 0);
	// asked again later, not at once
	CHECK(w.calls("/api/oauth/me/") == 1);
	w.me_answers = true;
	w.wait(1200);
	CHECK(w.calls("/api/oauth/me/") == 2);
	CHECK(w.last().channel_id == 42);
	CHECK(w.file->channel_id == 42);
}

TEST_CASE("file_that_cannot_be_written: R115 the link works until OBS closes and says that it was not saved")
{
	World w;
	w.writable = false;
	w.link();
	REQUIRE(w.last().kind == Kind::Linked);
	CHECK_FALSE(w.last().saved);
	CHECK_FALSE(w.file.has_value());
	CHECK(w.account.access_token(false) == "access-secret-1");
	w.now += 3600000;
	CHECK(w.account.access_token(false).empty());
	w.account.run();
	CHECK(w.account.access_token(false) == "access-secret-2");
}

TEST_CASE("R114: disconnecting deletes the file and revokes the refresh token, also without an answer")
{
	for (const bool down : {false, true}) {
		INFO(down);
		World w;
		w.already_linked();
		if (down)
			w.down = "jeetbot";
		w.account.unlink();
		CHECK(w.last().kind == Kind::Unlinked);
		CHECK_FALSE(w.file.has_value());
		CHECK(w.erased == 1);
		CHECK(has(w.requests.back().url, "/o/revoke_token/"));
		CHECK(w.requests.back().form ==
		      "client_id=izMYykICzrWKKUCyv2RreNXcqPd5xkFsm4eeZ2Ll&token=refresh-secret");
		CHECK(w.account.access_token(false).empty());
		CHECK_FALSE(w.account.run().has_value());
	}
}

TEST_CASE("no token reaches a log line or an event: a whole linking, renewal and revocation, failures included")
{
	World w;
	w.account.begin_link();
	w.wait(5000);
	w.code_state = "approved";
	w.wait(5000);
	CHECK(w.account.access_token(false) != "");
	w.now += 3600000;
	CHECK(w.account.access_token(false).empty());
	w.down = "jeetbot";
	w.wait(5000);
	w.down.clear();
	w.wait(60000);
	w.down = "jeetbot";
	w.account.unlink();
	w.down.clear();
	w.file = Link{"refresh-secret", 0, ""};
	w.writable = false;
	w.account.start();
	w.wait(1000);
	w.refresh_error = "invalid_grant";
	CHECK(w.account.access_token(false) != "");
	w.now += 3600000;
	CHECK(w.account.access_token(false).empty());
	w.wait(1000);
	CHECK(w.last().kind == Kind::Disconnected);

	CHECK(w.log.size() > 5);
	std::vector<std::string> said = w.log;
	for (const AccountEvent &event : w.events)
		said.push_back(event.channel_name + " " + event.user_code + " " + event.verification_uri_complete);
	for (const std::string &line : said) {
		INFO(line);
		for (const char *secret : {"access-secret", "refresh-secret", "device-secret"})
			CHECK_FALSE(has(line, secret));
	}
	for (const std::string &line : w.log)
		CHECK_FALSE(has(line, "ABCD1234"));
}
