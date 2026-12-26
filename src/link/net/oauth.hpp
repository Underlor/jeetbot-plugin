#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>

#include "link/core/store_model.hpp"
#include "link/net/ws_client.hpp"

namespace jbl {

// The plugin's application at the server. Not a secret: a device that shows a code to the user has none.
inline constexpr std::string_view kClientId = "izMYykICzrWKKUCyv2RreNXcqPd5xkFsm4eeZ2Ll";
inline constexpr std::string_view kScope = "profile:read microphone:stream";

struct HttpRequest {
	std::string url;
	std::string form;   // application/x-www-form-urlencoded; empty: a GET
	std::string bearer; // empty: no Authorization header
};

struct HttpReply {
	WsClient::Open outcome = WsClient::Open::Transport; // Ok: a whole answer came
	bool aborted = false;                               // given up on purpose: says nothing about the network
	long status = 0;
	std::string body{};
};

using Http = std::function<HttpReply(const HttpRequest &)>;

// What keeps the sign-in from one start to the next. Here Link::refresh is the token itself.
struct TokenStore {
	std::function<std::optional<Link>()> load; // nothing: not linked
	std::function<bool(const Link &)> save;    // false: it could not be written
	std::function<void()> erase;
};

// What happened to the account, for the owner. It never carries a token.
struct AccountEvent {
	enum class Kind {
		Code,         // linking: show user_code and open verification_uri_complete
		Linked,       // at the start, after linking, and again when the channel is learned
		LinkFailed,   // why; not linked
		Unlinked,     // the user disconnected the account (R114)
		Disconnected, // the server no longer takes the sign-in (R110)
	};
	enum class Why {
		Denied,
		Expired,
		NoChannel, // the account owns no channel
		NoAnswer, // no usable answer to the request for a code; `outcome` tells a failed certificate check apart
	};

	Kind kind;
	Why why = Why::NoAnswer;
	WsClient::Open outcome = WsClient::Open::Ok;
	std::string user_code{};
	std::string verification_uri_complete{}; // the linking page on the name in use (R93), the code included
	int64_t interval_ms = 0;                 // between two questions to the server
	int64_t expires_in_ms = 0;               // of the code
	int64_t channel_id = 0;                  // 0: not known yet
	std::string channel_name{};
	bool saved = true; // false: the link lasts until OBS closes (R115)
};

// What the account asks of its owner. Every call comes on the thread that runs the account.
struct AccountOwner {
	std::function<std::string()> api; // "https://host", asked before each call
	std::function<std::string(const std::string &user_code)> link_page;
	std::function<void(bool transport_failure)> report; // how each call ended, for the choice of the name (R93)
	std::function<void(const AccountEvent &)> event;
	std::function<void(const std::string &line)> log;
};

// The sign-in of the plugin: linking by a code, renewing, the channel it owns, disconnecting. It does nothing by itself:
// the caller runs one command at a time and calls run() when that says. Only access_token() may come from another thread.
class Account {
public:
	Account(AccountOwner owner, TokenStore store, Http http, std::function<int64_t()> now_ms);

	void start();      // reads the saved sign-in; a linked account renews it once (R72)
	void begin_link(); // asks for a code, unless the account is linked already
	void cancel_link();
	void unlink(); // R114

	// Does what is due. -> when to call again, on the clock of now_ms; nothing: not before a command or access_token().
	std::optional<int64_t> run();

	// The access token to connect with; "" when there is none that lasts long enough, and then run() gets one. `refused`:
	// the server did not take the one given last.
	std::string access_token(bool refused);

private:
	struct Code {
		std::string device_code;
		int64_t interval_ms, poll_at_ms, expires_at_ms;
	};
	// The channel the account owns, id 0 when it owns none.
	struct Owned {
		int64_t id = 0;
		std::string name{};
	};

	HttpReply call(const char *path, std::string form, std::string bearer = {});
	void poll();
	void signed_in(const std::string &refresh);
	void renew();
	void renewal_refused(const std::string &refresh);
	bool take_access(const HttpReply &reply);
	std::optional<Owned> ask_channel(); // nothing: no answer, ask again later
	void read_channel();
	void no_channel(const std::string &refresh);
	void revoke(const std::string &refresh);
	void forget();
	void link_failed(AccountEvent::Why why, WsClient::Open outcome = WsClient::Open::Ok);
	void linked(bool saved);
	int64_t later(int &failures);
	std::string current_access() const;
	void drop_access(bool want_another);
	bool access_wanted() const;

	AccountOwner owner_;
	TokenStore store_;
	Http http_;
	std::function<int64_t()> now_ms_;
	std::minstd_rand random_{std::random_device{}()};

	std::optional<Link> link_;
	std::optional<Code> code_; // while linking
	int64_t renew_at_ms_ = 0;
	int renew_failures_ = 0;
	int64_t channel_at_ms_ = 0;
	int channel_failures_ = 0;

	// shared with access_token()
	mutable std::mutex mutex_;
	std::string access_, given_;
	int64_t expires_at_ms_ = 0;
	bool wanted_ = false; // a new access token is needed
};

} // namespace jbl
