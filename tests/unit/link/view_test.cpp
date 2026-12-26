#include "doctest.h"

#include "link/core/decide.hpp"
#include "link/core/view.hpp"

#include <fstream>
#include <initializer_list>
#include <set>
#include <string>

using namespace jbl;

namespace {

const ServerError kCodes[] = {
	ServerError::Invalid,        ServerError::TokenInvalid,   ServerError::Forbidden,
	ServerError::UpdateRequired, ServerError::Unavailable,    ServerError::AsrUnavailable,
	ServerError::Busy,           ServerError::UpstreamClosed, ServerError::TakenOver,
	ServerError::Restart,        ServerError::Disabled,       ServerError::SubscriptionRequired,
	ServerError::Unknown,
};

const Status kStatuses[] = {
	Status::NotLinked, Status::NoMicrophone, Status::ChooseMicrophone, Status::Refused, Status::NoConnection,
	Status::Off,       Status::Checking,     Status::Listening,        Status::Muted,   Status::Waiting,
};

// The keys a locale file of the module defines, with a value.
std::set<std::string> keys_of(const char *language)
{
	std::ifstream file(std::string(JB_REPO_DIR) + "/data-link/locale/" + language + ".ini");
	std::set<std::string> keys;
	for (std::string line; std::getline(file, line);) {
		const size_t at = line.find("=\"");
		if (at != std::string::npos && line.size() > at + 3)
			keys.insert(line.substr(0, at));
	}
	return keys;
}

std::string key_of(Status status, std::optional<ServerError> refusal = std::nullopt)
{
	StatusFacts facts;
	facts.status = status;
	facts.refusal = refusal;
	return status_text(facts).key;
}

} // namespace

TEST_CASE("every status and every refusal has its words in both languages")
{
	std::set<std::string> wanted;
	for (Status status : kStatuses) {
		for (const bool flag : {false, true}) {
			StatusFacts facts;
			facts.status = status;
			facts.insecure = facts.unreachable = facts.mic_lost = flag;
			wanted.insert(status_text(facts).key);
			facts.unreachable = false;
			wanted.insert(status_text(facts).key);
		}
	}
	for (ServerError code : kCodes)
		wanted.insert(key_of(Status::Refused, code));
	for (Page page : {Page::Plans, Page::Download})
		wanted.insert(page_link_key(page));

	for (const char *language : {"ru-RU", "en-US"}) {
		const std::set<std::string> have = keys_of(language);
		REQUIRE_FALSE(have.empty());
		for (const std::string &key : wanted) {
			CAPTURE(language);
			CAPTURE(key);
			CHECK(have.count(key) == 1);
		}
	}
}

TEST_CASE("status_priority: R78 R85 R89 R94 R95 the line says the first thing that holds")
{
	// everything at once, then the causes taken away one by one, in the order of the line
	Facts f;
	f.linked = true;
	f.source_ambiguous = true;
	f.refusal = Refusal{ServerError::Busy, 1000};
	f.muted = true;
	f.live = true;
	f.now_ms = 1000;
	const auto line = [&f] {
		const Decision d = decide(f);
		return key_of(d.status, d.status == Status::Refused ? std::optional(f.refusal->code) : std::nullopt);
	};
	CHECK(line() == "Status.ChooseMicrophone");
	f.source_ambiguous = false;
	CHECK(line() == "Status.NoMicrophone");
	f.source_found = true;
	CHECK(line() == "Refused.Busy");
	f.refusal.reset();
	CHECK(line() == "Status.Off");
	f.enabled = true;
	CHECK(line() == "Status.Connecting");
	f.sock = Sock::Listening;
	f.live = false;
	f.check_left_ms = 60000;
	CHECK(line() == "Status.Muted");
	f.muted = false;
	CHECK(line() == "Status.Checking");
	f.check_left_ms = 0;
	f.live = true;
	CHECK(line() == "Status.Listening");
	f.live = false;
	CHECK(line() == "Status.Waiting");
}

TEST_CASE("R85: a microphone that went away is not said as one that was never there")
{
	StatusFacts facts;
	facts.status = Status::NoMicrophone;
	CHECK(std::string(status_text(facts).key) == "Status.NoMicrophone");
	facts.mic_lost = true;
	CHECK(std::string(status_text(facts).key) == "Status.LostMicrophone");
}

TEST_CASE("R90 R94: a connection says that it tries again only after a try failed, or that it is not safe")
{
	StatusFacts facts;
	facts.status = Status::NoConnection;
	CHECK(std::string(status_text(facts).key) == "Status.Connecting");
	facts.unreachable = true;
	CHECK(std::string(status_text(facts).key) == "Status.NoConnection");
	facts.insecure = true;
	CHECK(std::string(status_text(facts).key) == "Status.Insecure");
}

TEST_CASE("R94: a certificate that does not pass is said before the stream, not only when it starts")
{
	StatusFacts facts;
	facts.status = Status::Waiting;
	facts.unreachable = true;
	CHECK(std::string(status_text(facts).key) == "Status.Waiting");
	facts.insecure = true;
	CHECK(std::string(status_text(facts).key) == "Status.Insecure");
}

TEST_CASE("R95 R96 R97 R98 R104 R113: what the server refuses, and the page that helps")
{
	const auto line = [](ServerError code) {
		StatusFacts facts;
		facts.status = Status::Refused;
		facts.refusal = code;
		return status_text(facts);
	};
	CHECK(std::string(line(ServerError::SubscriptionRequired).key) == "Refused.Subscription");
	CHECK(line(ServerError::SubscriptionRequired).page == Page::Plans);
	CHECK(std::string(line(ServerError::Disabled).key) == "Refused.Disabled");
	CHECK(line(ServerError::Disabled).page == Page::None);
	CHECK(std::string(line(ServerError::UpdateRequired).key) == "Refused.UpdateRequired");
	CHECK(line(ServerError::UpdateRequired).page == Page::Download);
	CHECK(std::string(line(ServerError::Busy).key) == "Refused.Busy");
	CHECK(std::string(line(ServerError::TakenOver).key) == "Refused.Busy");
	CHECK(std::string(line(ServerError::Forbidden).key) == "Link.NoChannel");
	CHECK(std::string(line(ServerError::Invalid).key) == "Refused.Invalid");
	for (ServerError code :
	     {ServerError::Unavailable, ServerError::AsrUnavailable, ServerError::UpstreamClosed, ServerError::Unknown})
		CHECK(std::string(line(code).key) == "Refused.Unavailable");
}

TEST_CASE("the red dot: only while the server takes the sound")
{
	for (Status status : kStatuses) {
		CAPTURE(static_cast<int>(status));
		CHECK(takes_sound(status) == (status == Status::Listening || status == Status::Checking));
	}
}

TEST_CASE("R79 R81 R83: the check button")
{
	// not during a stream: the phrase is shown in its place
	CHECK_FALSE(check_button(true, true, 0).shown);
	CHECK_FALSE(check_button(true, true, 0).enabled);
	// no stream: a check can be started while the switch is on, and ended while one runs
	CHECK(check_button(false, true, 0).shown);
	CHECK(check_button(false, true, 0).enabled);
	CHECK_FALSE(check_button(false, true, 0).stops);
	CHECK(check_button(false, true, 1).stops);
	CHECK_FALSE(check_button(false, false, 0).enabled);
}

TEST_CASE("R81: the minutes left are counted up, so that the last one is not shown as none")
{
	CHECK(minutes_left(5 * 60 * 1000) == 5);
	CHECK(minutes_left(4 * 60 * 1000 + 1) == 5);
	CHECK(minutes_left(4 * 60 * 1000) == 4);
	CHECK(minutes_left(1) == 1);
	CHECK(minutes_left(0) == 0);
}

TEST_CASE("R96 R98 R99: the pages the dock links to are on the service's own two names")
{
	CHECK(page_url(Page::Plans, "https://jeetbot.cc") == "https://jeetbot.cc/dashboard/subscription");
	CHECK(page_url(Page::Download, "https://jeetbot.app") == "https://jeetbot.app/dashboard/widgets/subtitles");
	for (const char *url :
	     {"https://jeetbot.cc/oauth/device?user_code=AB12CD34", "https://jeetbot.app/dashboard"}) {
		CAPTURE(url);
		CHECK(site_page(url));
	}
	for (const char *url : {"", "http://jeetbot.cc/", "https://jeetbot.cc", "https://jeetbot.cc.example.com/",
				"https://jeetbot.cc@example.com/", "https://apiv2.jeetbot.cc/o/token/",
				"file:///etc/passwd", "https://example.com/?https://jeetbot.cc/"}) {
		CAPTURE(url);
		CHECK_FALSE(site_page(url));
	}
}
