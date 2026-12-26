// usage: account_probe <link.json> <api url> [<second api url>]
// The account code of the «JeetBot» module without OBS, for test_account.py: the real HTTPS calls, the real file.
// Every event and log line is one line on stdout. Commands on stdin:
//   link | cancel | unlink   what the dock's buttons do
//   token | refused          what the socket asks: the access token to sign in with, after a refused one
//   quit                     stop the thread as OBS closing does, print how long it took, exit

#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

#include "link/core/backoff.hpp"
#include "link/net/account_thread.hpp"
#include "link/net/token_store.hpp"
#include "shared/log.hpp"

const char jb_log_name[] = "account-probe";

namespace {

void print(const jbl::AccountEvent &event)
{
	static const char *const kinds[] = {"code", "linked", "link-failed", "unlinked", "disconnected"};
	static const char *const whys[] = {"denied", "expired", "no-channel", "no-answer"};
	std::printf("%s why=%s outcome=%d user_code=%s page=%s interval=%lld expires=%lld channel=%lld saved=%d "
		    "name=%s\n",
		    kinds[static_cast<int>(event.kind)], whys[static_cast<int>(event.why)],
		    static_cast<int>(event.outcome), event.user_code.c_str(), event.verification_uri_complete.c_str(),
		    static_cast<long long>(event.interval_ms), static_cast<long long>(event.expires_in_ms),
		    static_cast<long long>(event.channel_id), event.saved ? 1 : 0, event.channel_name.c_str());
	std::fflush(stdout);
}

} // namespace

int main(int argc, char **argv)
{
	if (argc < 3) {
		std::fprintf(stderr, "usage: account_probe <link.json> <api url> [<second api url>]\n");
		return 2;
	}
	const std::vector<std::string> urls(argv + 2, argv + argc);
	jbl::Hosts hosts; // used by the account's thread only

	jbl::AccountOwner owner;
	owner.api = [&] {
		return urls[static_cast<size_t>(hosts.index()) % urls.size()];
	};
	owner.link_page = [&](const std::string &user_code) {
		return hosts.link_page(user_code);
	};
	owner.report = [&](jbl::WsClient::Open outcome) {
		hosts.report(outcome == jbl::WsClient::Open::Transport || outcome == jbl::WsClient::Open::Tls);
	};
	owner.event = print;
	owner.log = [](const std::string &line) {
		std::printf("log %s\n", line.c_str());
		std::fflush(stdout);
	};

	jbl::AccountThread account(owner, jbl::token_store(argv[1]));
	std::string line;
	while (std::getline(std::cin, line) && line != "quit") {
		if (line == "link") {
			account.begin_link();
		} else if (line == "cancel") {
			account.cancel_link();
		} else if (line == "unlink") {
			account.unlink();
		} else if (line == "token" || line == "refused") {
			std::printf("token=%s\n", account.access_token(line == "refused").c_str());
			std::fflush(stdout);
		}
	}
	const auto start = std::chrono::steady_clock::now();
	account.stop();
	const auto took =
		std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
	std::printf("stopped ms=%lld\n", static_cast<long long>(took.count()));
	std::fflush(stdout);
	return 0;
}
