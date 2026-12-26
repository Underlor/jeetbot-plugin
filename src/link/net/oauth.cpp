#include "link/net/oauth.hpp"

#include <algorithm>
#include <initializer_list>
#include <utility>

#include "link/core/backoff.hpp"
#include "link/core/errors.hpp"
#include "link/core/json.hpp"

namespace jbl {

namespace {

constexpr int64_t kDefaultIntervalS = 5;
constexpr int64_t kSlowDownMs = 5000;
constexpr const char *kDeviceGrant = "urn:ietf:params:oauth:grant-type:device_code";

struct Field {
	const char *name;
	std::string_view value;
};

std::string form(std::initializer_list<Field> fields)
{
	static constexpr char kHex[] = "0123456789ABCDEF";
	std::string out;
	for (const Field &field : fields) {
		if (!out.empty())
			out += '&';
		out.append(field.name).append("=");
		for (const char c : field.value) {
			const auto byte = static_cast<unsigned char>(c);
			if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' ||
			    c == '.' || c == '_') {
				out += c;
			} else {
				out += '%';
				out += kHex[byte >> 4];
				out += kHex[byte & 15];
			}
		}
	}
	return out;
}

std::string text_of(const HttpReply &reply, const char *key)
{
	return json_string(json_member(reply.body, key));
}

int64_t number_of(const HttpReply &reply, const char *key)
{
	return json_int(json_member(reply.body, key));
}

// "expires_in" in ms. No real one comes near the limit, which keeps the sums with it from overflowing.
int64_t lifetime_ms(const HttpReply &reply)
{
	constexpr int64_t kMaxS = 10LL * 365 * 24 * 3600;
	return std::clamp<int64_t>(number_of(reply, "expires_in"), 0, kMaxS) * 1000;
}

// How a call that gave nothing ended, for the log: no text of the server's in it.
std::string outcome_of(const HttpReply &reply)
{
	if (reply.outcome == WsClient::Open::Tls)
		return "the certificate check failed";
	if (reply.outcome != WsClient::Open::Ok)
		return "no answer";
	return "status " + std::to_string(reply.status);
}

} // namespace

Account::Account(AccountOwner owner, TokenStore store, Http http, std::function<int64_t()> now_ms)
	: owner_(std::move(owner)),
	  store_(std::move(store)),
	  http_(std::move(http)),
	  now_ms_(std::move(now_ms))
{
}

HttpReply Account::call(const char *path, std::string body, std::string bearer)
{
	HttpReply reply = http_({owner_.api() + path, std::move(body), std::move(bearer)});
	if (!reply.aborted)
		owner_.report(reply.outcome);
	return reply;
}

void Account::start()
{
	link_ = store_.load();
	if (!link_)
		return;
	drop_access(true);
	linked(true);
}

void Account::begin_link()
{
	if (link_)
		return;
	code_.reset();
	HttpReply reply;
	// R93: without an answer the other name gets its turn too, so that one press of the button is enough.
	for (int attempt = 0; attempt <= Hosts::kFailuresToSwitch; attempt++) {
		reply = call("/o/device-authorization/", form({{"client_id", kClientId}, {"scope", kScope}}));
		if (reply.aborted)
			return;
		if (reply.outcome == WsClient::Open::Ok)
			break;
	}
	const std::string device_code = text_of(reply, "device_code");
	const std::string user_code = text_of(reply, "user_code");
	const int64_t expires_ms = lifetime_ms(reply);
	if (reply.status != 200 || device_code.empty() || user_code.empty() || expires_ms == 0) {
		owner_.log("could not ask for a code: " + outcome_of(reply));
		link_failed(AccountEvent::Why::NoAnswer, reply.outcome);
		return;
	}
	const int64_t interval = number_of(reply, "interval");
	const int64_t interval_ms = (interval > 0 ? interval : kDefaultIntervalS) * 1000;
	const int64_t now = now_ms_();
	code_ = Code{device_code, interval_ms, now + interval_ms, now + expires_ms};
	owner_.log("linking: waiting for the user to allow the access");
	AccountEvent event{AccountEvent::Kind::Code};
	event.user_code = user_code;
	event.verification_uri_complete = owner_.link_page(user_code);
	event.interval_ms = interval_ms;
	event.expires_in_ms = expires_ms;
	owner_.event(event);
}

void Account::cancel_link()
{
	code_.reset();
}

void Account::poll()
{
	const HttpReply reply = call(
		"/o/token/",
		form({{"grant_type", kDeviceGrant}, {"client_id", kClientId}, {"device_code", code_->device_code}}));
	if (reply.aborted)
		return;
	const std::string refresh = text_of(reply, "refresh_token");
	if (reply.status == 200 && !refresh.empty() && take_access(reply)) {
		code_.reset();
		signed_in(refresh);
		return;
	}
	switch (device_answer(text_of(reply, "error"))) {
	case DeviceAnswer::Denied:
		code_.reset();
		link_failed(AccountEvent::Why::Denied);
		return;
	case DeviceAnswer::Expired:
		code_.reset();
		link_failed(AccountEvent::Why::Expired);
		return;
	case DeviceAnswer::SlowDown:
		code_->interval_ms += kSlowDownMs;
		break;
	case DeviceAnswer::Pending:
	case DeviceAnswer::Retry:
		break;
	}
	code_->poll_at_ms = now_ms_() + code_->interval_ms;
}

// The answer that links has arrived: it is written whatever happens to the question about the channel, OBS closing
// included, because the code gives the tokens only once.
void Account::signed_in(const std::string &refresh)
{
	const std::optional<Owned> owned = ask_channel();
	if (owned && owned->id == 0) {
		no_channel(refresh);
		return;
	}
	link_ = Link{refresh, owned ? owned->id : 0, owned ? owned->name : std::string()};
	const bool saved = store_.save(*link_);
	if (!saved)
		owner_.log("the sign-in could not be written: it lasts until OBS closes");
	if (!owned)
		channel_at_ms_ = later(channel_failures_);
	linked(saved);
}

// The access token and its age from an answer of /o/token/; false when it holds none.
bool Account::take_access(const HttpReply &reply)
{
	std::string access = reply.status == 200 ? text_of(reply, "access_token") : std::string();
	if (access.empty())
		return false;
	const int64_t expires_at = now_ms_() + lifetime_ms(reply);
	const std::lock_guard<std::mutex> lock(mutex_);
	access_ = std::move(access);
	expires_at_ms_ = expires_at;
	wanted_ = false;
	return true;
}

// R111: the refresh token stays, so a renewal that failed or whose answer was lost is simply asked again.
void Account::renew()
{
	const std::string refresh = link_->refresh;
	const HttpReply reply =
		call("/o/token/",
		     form({{"grant_type", "refresh_token"}, {"client_id", kClientId}, {"refresh_token", refresh}}));
	if (take_access(reply)) {
		renew_failures_ = 0;
		renew_at_ms_ = 0;
		owner_.log("the sign-in was renewed");
		return;
	}
	if (refresh_unlinks(text_of(reply, "error"))) {
		renewal_refused(refresh);
		return;
	}
	renew_at_ms_ = later(renew_failures_);
	owner_.log("the sign-in could not be renewed: " + outcome_of(reply));
}

void Account::renewal_refused(const std::string &refresh)
{
	// R112: another copy of OBS may have linked anew since this one read the file; its sign-in is not to be erased.
	std::optional<Link> saved = store_.load();
	if (saved && saved->refresh != refresh) {
		link_ = std::move(saved);
		renew_at_ms_ = 0;
		linked(true);
		return;
	}
	forget();
	owner_.log("the account was disconnected by the server");
	owner_.event({AccountEvent::Kind::Disconnected});
}

std::optional<Account::Owned> Account::ask_channel()
{
	const HttpReply reply = call("/api/oauth/me/", {}, current_access());
	if (reply.status == 401)
		drop_access(true);
	const std::string_view channels = json_member(reply.body, "channels");
	if (reply.status != 200 || !json_is(channels, '['))
		return std::nullopt;
	for (const std::string_view channel : json_items(channels)) {
		if (json_member(channel, "is_owner") == "true")
			return Owned{json_int(json_member(channel, "id")), json_string(json_member(channel, "name"))};
	}
	return Owned{};
}

// The channel was not known when the account was linked.
void Account::read_channel()
{
	const std::optional<Owned> owned = ask_channel();
	if (!owned) {
		channel_at_ms_ = later(channel_failures_);
		return;
	}
	if (owned->id == 0) {
		const std::string refresh = link_->refresh;
		no_channel(refresh);
		return;
	}
	link_->channel_id = owned->id;
	link_->channel_name = owned->name;
	linked(store_.save(*link_));
}

void Account::no_channel(const std::string &refresh)
{
	if (link_)
		forget();
	else
		drop_access(false); // nothing of this link was written
	revoke(refresh);
	owner_.log("the account has no channel");
	link_failed(AccountEvent::Why::NoChannel);
}

// The refresh token, not an access token: another copy may have replaced the access token, and then the server would
// match nothing and keep the account linked. Best effort.
void Account::revoke(const std::string &refresh)
{
	const HttpReply reply = call("/o/revoke_token/", form({{"client_id", kClientId}, {"token", refresh}}));
	if (reply.status != 200)
		owner_.log("the server was not told to revoke the sign-in: " + outcome_of(reply));
}

void Account::forget()
{
	store_.erase();
	link_.reset();
	drop_access(false);
	renew_at_ms_ = channel_at_ms_ = 0;
	renew_failures_ = channel_failures_ = 0;
}

void Account::unlink()
{
	code_.reset();
	if (!link_)
		return;
	const std::string refresh = link_->refresh;
	forget(); // first: the file goes also when the server does not answer
	owner_.log("the account was disconnected by the user");
	owner_.event({AccountEvent::Kind::Unlinked});
	revoke(refresh);
}

void Account::link_failed(AccountEvent::Why why, WsClient::Open outcome)
{
	if (why == AccountEvent::Why::Denied)
		owner_.log("linking: the user refused");
	else if (why == AccountEvent::Why::Expired)
		owner_.log("linking: the code expired");
	AccountEvent event{AccountEvent::Kind::LinkFailed};
	event.why = why;
	event.outcome = outcome;
	owner_.event(event);
}

void Account::linked(bool saved)
{
	owner_.log("linked to channel " + std::to_string(link_->channel_id));
	AccountEvent event{AccountEvent::Kind::Linked};
	event.channel_id = link_->channel_id;
	event.channel_name = link_->channel_name;
	event.saved = saved;
	owner_.event(event);
}

int64_t Account::later(int &failures)
{
	return now_ms_() + Backoff::next(++failures, static_cast<uint32_t>(random_()));
}

std::optional<int64_t> Account::run()
{
	if (code_) {
		if (now_ms_() >= code_->expires_at_ms) { // R108: nothing is asked about a code that is over
			code_.reset();
			link_failed(AccountEvent::Why::Expired);
		} else if (now_ms_() >= code_->poll_at_ms) {
			poll();
		}
	}
	if (link_ && access_wanted() && now_ms_() >= renew_at_ms_)
		renew();
	if (link_ && link_->channel_id == 0 && !current_access().empty() && now_ms_() >= channel_at_ms_)
		read_channel();

	std::optional<int64_t> next;
	const auto sooner = [&](int64_t at) {
		next = next ? std::min(*next, at) : at;
	};
	if (code_)
		sooner(std::min(code_->poll_at_ms, code_->expires_at_ms));
	if (link_ && access_wanted())
		sooner(renew_at_ms_);
	if (link_ && link_->channel_id == 0 && !current_access().empty())
		sooner(channel_at_ms_);
	return next;
}

std::string Account::access_token(bool refused)
{
	const std::lock_guard<std::mutex> lock(mutex_);
	// Only the token that was handed out can have been refused: one that came since is tried first.
	if (refused && access_ == given_)
		access_.clear();
	if (access_.empty() || needs_refresh(expires_at_ms_, now_ms_())) {
		wanted_ = true;
		return {};
	}
	given_ = access_;
	return access_;
}

std::string Account::current_access() const
{
	const std::lock_guard<std::mutex> lock(mutex_);
	return access_;
}

void Account::drop_access(bool want_another)
{
	const std::lock_guard<std::mutex> lock(mutex_);
	access_.clear();
	wanted_ = want_another;
}

bool Account::access_wanted() const
{
	const std::lock_guard<std::mutex> lock(mutex_);
	return wanted_;
}

} // namespace jbl
