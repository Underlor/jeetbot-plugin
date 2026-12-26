#include "link/session.hpp"

#include <obs-module.h>
#include <obs.hpp>
#include <plugin-support.h>
#include <util/platform.h>

#include <algorithm>
#include <cstdlib>

#include "link/net/token_store.hpp"
#include "shared/json_store.hpp"
#include "shared/log.hpp"

namespace jbl {

namespace {

constexpr int kTickMs = 1000;
constexpr const char *kConfigFile = "config.json";

std::string new_uuid()
{
	char *text = os_generate_uuid();
	std::string uuid = text ? text : "";
	bfree(text);
	return uuid;
}

std::string link_path()
{
	char *text = obs_module_config_path("link.json");
	std::string path = text ? text : "";
	bfree(text);
	return path;
}

RawConfig raw_config(obs_data_t *data)
{
	RawConfig raw;
	raw.v = obs_data_get_int(data, "v");
	raw.has_listen = obs_data_has_user_value(data, "listen");
	raw.listen = obs_data_get_bool(data, "listen");
	raw.host = obs_data_get_int(data, "host");
	raw.dock_shown_once = obs_data_get_bool(data, "dock_shown_once");
	raw.latest_seen = obs_data_get_string(data, "latest_seen");
	OBSDataArrayAutoRelease mics = obs_data_get_array(data, "mics");
	for (size_t i = 0; i < obs_data_array_count(mics); i++) {
		OBSDataAutoRelease mic = obs_data_array_item(mics, i);
		raw.mics.push_back({obs_data_get_string(mic, "uuid"), obs_data_get_string(mic, "name")});
	}
	return raw;
}

OBSDataAutoRelease config_data(const Config &config)
{
	OBSDataAutoRelease data = obs_data_create();
	obs_data_set_int(data, "v", kStoreVersion);
	obs_data_set_bool(data, "listen", config.listen);
	obs_data_set_int(data, "host", config.host);
	OBSDataArrayAutoRelease mics = obs_data_array_create();
	for (const SavedMic &mic : config.mics) {
		OBSDataAutoRelease item = obs_data_create();
		obs_data_set_string(item, "uuid", mic.uuid.c_str());
		obs_data_set_string(item, "name", mic.name.c_str());
		obs_data_array_push_back(mics, item);
	}
	obs_data_set_array(data, "mics", mics);
	obs_data_set_bool(data, "dock_shown_once", config.dock_shown_once);
	obs_data_set_string(data, "latest_seen", config.latest_seen.c_str());
	return data;
}

// The status line as the log says it.
const char *describe(Status status)
{
	switch (status) {
	case Status::NotLinked:
		return "not linked to an account";
	case Status::NoMicrophone:
		return "no microphone found";
	case Status::ChooseMicrophone:
		return "there are several microphones, one has to be chosen";
	case Status::Refused:
		return "the server refused";
	case Status::NoConnection:
		return "not connected to the server yet";
	case Status::Off:
		return "listening is switched off";
	case Status::Checking:
		return "checking the microphone without a stream";
	case Status::Listening:
		return "listening to the microphone";
	case Status::Muted:
		return "viewers do not hear the microphone, silence is sent";
	case Status::Waiting:
		return "waiting for a stream";
	}
	return "";
}

} // namespace

Session::Session()
	: events_(ui_, {[this] { look(); }, [this] { mic_.suspend(now_ms()); }, [this] { mic_.resume(now_ms()); },
			[this] { shutdown(); },
			[this](obs_source_t *source) {
				mic_.source_destroyed(source);
			}}),
	  gate_(flag_, [this] { events_.request_look(); })
{
#ifdef JBM_BENCH_HOOKS
	if (const char *server = std::getenv("JBL_BENCH_SERVER"))
		bench_.server = server;
#endif
	run_id_ = new_uuid();
	load_config();
	events_.start();
	account_ = std::make_unique<AccountThread>(account_owner(), token_store(link_path()));
	QObject::connect(&tick_, &QTimer::timeout, &ui_, [this] { look(); });
	tick_.start(kTickMs);
}

Session::~Session()
{
	shutdown();
	events_.stop();
}

// OBS is closing, or the module is being unloaded.
void Session::shutdown()
{
	if (closing_)
		return;
	closing_ = true;
	tick_.stop();
	flag_.cut();
	mic_.listen(false);
	gate_.stop();
	// R80: both threads are asked to end before either is waited for, so that together they take no longer than one
	account_->request_stop();
	close_socket();
	retired_.clear();
	account_.reset();
}

// ---- what the user does --------------------------------------------------------------------------------------------

void Session::link()
{
	if (closing_ || state_.linked)
		return;
	refusal_.reset();
	unlinking_ = false;
	state_.linking = true;
	state_.link_failed.reset();
	state_.disconnected = false;
	state_.user_code.clear();
	state_.link_page.clear();
	account_->begin_link();
	look();
}

void Session::cancel_link()
{
	if (closing_ || !state_.linking)
		return;
	state_.linking = false;
	state_.user_code.clear();
	state_.link_page.clear();
	account_->cancel_link();
	look();
}

void Session::unlink()
{
	if (closing_ || !state_.linked)
		return;
	flag_.cut(); // nothing leaves from this moment
	unlinking_ = true;
	account_->unlink();
	forget_account();
	look();
}

void Session::set_listen(bool on)
{
	if (closing_)
		return;
	refusal_.reset();
	config_.listen = on;
	if (!on) {
		flag_.cut(); // R79
		check_since_.reset();
	}
	look();
}

void Session::check()
{
	if (closing_ || state_.live || !(state_.linked || offline())) // R83
		return;
	refusal_.reset();
	if (check_left(check_since_, now_ms()) > 0) {
		flag_.cut();
		check_since_.reset();
	} else if (config_.listen) {
		check_since_ = now_ms();
	}
	look();
}

bool Session::choose_mic(const std::string &uuid)
{
	if (closing_ || !mic_.choose(uuid))
		return false;
	refusal_.reset();
	look();
	return true;
}

float Session::take_level()
{
	return socket_ ? socket_->take_peak() : 0.0f;
}

void Session::dock_shown()
{
	config_.dock_shown_once = true;
	save_config();
}

// ---- one look ------------------------------------------------------------------------------------------------------

void Session::look()
{
	if (closing_)
		return;
#ifdef JBM_BENCH_HOOKS
	if (bench_.frozen) { // what was decided last still stands
		flag_.set(bench_.may_send, bench_.cuts);
		return;
	}
#endif
	const uint64_t cuts = flag_.cuts(); // before the facts: see SendFlag
	const LiveState live = gate_.poll();
	const int64_t now = now_ms();
	if (live.live && !state_.live && refusal_ && reaction(refusal_->code) == Reaction::NotBeforeLive)
		refusal_.reset(); // R96, R97: a new stream asks again
	state_.live = live.live;
	mic_.refresh(now);
	reap_sockets();

	const Decision decision = decide(facts(now));
	if (decision.end_check)
		check_since_.reset(); // R82
	flag_.set(decision.may_send, cuts);
	apply(decision, live.tracks, now);
#ifdef JBM_BENCH_HOOKS
	bench_.may_send = decision.may_send;
	bench_.cuts = cuts;
	bench_.tracks = live.tracks;
#endif

	state_.status = decision.status;
	state_.refusal = decision.status == Status::Refused && refusal_ ? std::optional(refusal_->code) : std::nullopt;
	state_.listen = config_.listen;
	state_.check_left_ms = check_left(check_since_, now);
	state_.newer_version = newer_version(config_.latest_seen, PLUGIN_VERSION) ? config_.latest_seen : "";
	state_.mic = mic_.state();
	state_.site = site();
	save_config();
	announce();
}

Facts Session::facts(int64_t now) const
{
	Facts f;
	f.linked = state_.linked || offline();
	f.enabled = config_.listen;
	f.source_found = mic_.state().found;
	f.source_ambiguous = mic_.state().ambiguous;
	f.live = state_.live;
	f.muted = mic_.tap().attached() && mic_.tap().silent();
	f.source_lost_at_ms = mic_.state().lost_at_ms;
	f.check_left_ms = check_left(check_since_, now);
	f.sock = offline() ? Sock::Listening : socket_ ? sock_ : Sock::Closed;
	f.refusal = refusal_;
	f.now_ms = now;
	return f;
}

void Session::apply(const Decision &decision, uint32_t tracks, int64_t now)
{
	if (!decision.want_socket)
		close_socket();
	else if (!socket_ && !offline())
		open_socket();

	const int64_t check = check_left(check_since_, now);
	// R81: without a stream the track rule does not apply
	mic_.tap().set_tracks(state_.live ? tracks : check > 0 ? kAnyTrack : 0);
	// a tap without a reader would fill the ring with sound that is old by the time it is sent
	mic_.listen(decision.want_socket && (socket_ || offline()));
	if (check > 0) // the end of a check is not left to the tick
		ui_.post_after(static_cast<int>(check), [this] { look(); });
}

void Session::open_socket()
{
	// one reader of the ring at a time: the one before has to be over
	if (!retired_.empty())
		return;
	// R109: renewed first, so that the socket signs in with a token that lasts
	if (account_->access_token(false).empty())
		return;
	// R74: nothing heard before this moment is sent
	for (Frame frame; ring_.pop(frame);) {
	}
	sock_ = Sock::Connecting;
	socket_ = std::make_unique<SioClient>(LinkSetup{run_id_, std::string("obs-link/") + PLUGIN_VERSION,
							MicTap::sample_rate()},
					      ring_, flag_, socket_owner(++generation_));
}

// The thread says goodbye by itself; the UI thread does not wait for it.
void Session::close_socket()
{
	if (!socket_)
		return;
	socket_->request_stop();
	retired_.push_back(std::move(socket_));
	++generation_;
	sock_ = Sock::Closed;
	state_.phrase.clear();
	state_.unreachable = false;
	// a refusal that was about to be asked again says nothing about the next session
	if (refusal_ && reaction(refusal_->code) == Reaction::Retry)
		refusal_.reset();
}

void Session::reap_sockets()
{
	retired_.erase(std::remove_if(retired_.begin(), retired_.end(),
				      [](const std::unique_ptr<SioClient> &socket) { return socket->done(); }),
		       retired_.end());
}

// One log line for every change of the status line, and the change told to whoever shows it.
void Session::announce()
{
	if (state_.status != logged_status_ || state_.refusal != logged_refusal_) {
		if (state_.refusal)
			jb_log(LOG_INFO, "status: %s (%s)", describe(state_.status),
			       server_error_name(*state_.refusal));
		else
			jb_log(LOG_INFO, "status: %s", describe(state_.status));
		logged_status_ = state_.status;
		logged_refusal_ = state_.refusal;
	}
	changed();
}

void Session::changed()
{
	if (changed_)
		changed_();
}

// ---- the account ---------------------------------------------------------------------------------------------------

AccountOwner Session::account_owner()
{
	AccountOwner owner;
	owner.api = [this] {
		return api_url();
	};
	owner.link_page = [this](const std::string &user_code) {
		const std::lock_guard<std::mutex> lock(hosts_mutex_);
		return hosts_.link_page(user_code);
	};
	owner.report = [this](WsClient::Open outcome) {
		report_host(outcome);
		ui_.post([this, outcome] {
			state_.insecure = outcome == WsClient::Open::Tls;
			state_.unreachable = outcome != WsClient::Open::Ok;
		});
	};
	owner.event = [this](const AccountEvent &event) {
		ui_.post([this, event] { on_account(event); });
	};
	owner.log = [](const std::string &line) {
		jb_log(LOG_INFO, "%s", line.c_str());
	};
	return owner;
}

void Session::on_account(const AccountEvent &event)
{
	if (closing_)
		return;
	switch (event.kind) {
	case AccountEvent::Kind::Code:
		if (!state_.linking)
			return; // cancelled meanwhile
		state_.user_code = event.user_code;
		state_.link_page = event.verification_uri_complete;
		break;
	case AccountEvent::Kind::Linked: // also again, when the channel is learned
		if (unlinking_)
			return;
		if (!state_.linked)
			refusal_.reset();
		state_.linked = true;
		state_.linking = false;
		state_.user_code.clear();
		state_.link_page.clear();
		state_.link_failed.reset();
		state_.disconnected = false;
		state_.saved = event.saved;
		state_.channel_id = event.channel_id;
		state_.channel_name = event.channel_name;
		break;
	case AccountEvent::Kind::LinkFailed: // R113: also for a link that was there already
		forget_account();
		state_.link_failed = event.why;
		state_.link_failure = event.outcome;
		break;
	case AccountEvent::Kind::Unlinked: // shown by unlink() already, and a new linking may have begun since
		unlinking_ = false;
		return;
	case AccountEvent::Kind::Disconnected:
		forget_account();
		state_.disconnected = true;
		break;
	}
	look();
}

void Session::forget_account()
{
	state_.linked = false;
	state_.linking = false;
	state_.user_code.clear();
	state_.link_page.clear();
	state_.saved = true;
	state_.channel_id = 0;
	state_.channel_name.clear();
	check_since_.reset();
	refusal_.reset();
}

// ---- the socket ----------------------------------------------------------------------------------------------------

LinkOwner Session::socket_owner(uint64_t generation)
{
	LinkOwner owner;
	owner.url = [this] {
		return socket_url();
	};
	owner.token = [this](bool refused) {
		return account_->access_token(refused);
	};
	owner.event = [this, generation](const LinkEvent &event) {
		// at once, so that the next attempt already uses the other name
		if (event.kind == LinkEvent::Kind::Connected)
			report_host(WsClient::Open::Ok);
		else if (event.kind == LinkEvent::Kind::ConnectFailed)
			report_host(event.open);
		ui_.post([this, generation, event] {
			if (generation == generation_)
				on_link(event);
		});
	};
	return owner;
}

void Session::on_link(const LinkEvent &event)
{
	if (closing_)
		return;
	switch (event.kind) {
	case LinkEvent::Kind::Connecting:
		sock_ = Sock::Connecting;
		break;
	case LinkEvent::Kind::Connected:
		state_.insecure = false;
		break;
	case LinkEvent::Kind::ConnectFailed:
		sock_ = Sock::Down;
		state_.insecure = event.open == WsClient::Open::Tls;
		state_.unreachable = true;
		jb_log(LOG_INFO, "could not connect: %s; again in %.1f s", event.text.c_str(),
		       static_cast<double>(event.retry_ms) / 1000.0);
		break;
	case LinkEvent::Kind::SignedIn:
		config_.latest_seen = event.latest_version;
		jb_log(LOG_INFO, "signed in to channel %lld", static_cast<long long>(event.channel_id));
		break;
	case LinkEvent::Kind::Listening:
		sock_ = Sock::Listening;
		refusal_.reset();
		state_.unreachable = false;
		break;
	case LinkEvent::Kind::Refused:
		on_refused(event.error);
		break;
	case LinkEvent::Kind::Lost:
		sock_ = Sock::Down;
		state_.unreachable = true;
		jb_log(LOG_INFO, "the connection is over: %s; again in %.1f s", event.text.c_str(),
		       static_cast<double>(event.retry_ms) / 1000.0);
		break;
	case LinkEvent::Kind::Partial:
		state_.phrase = event.text;
		changed();
		return;
	case LinkEvent::Kind::Segment:
		state_.phrase = event.text;
		jb_log(LOG_DEBUG, "recognised a phrase of %zu bytes", event.text.size());
		changed();
		return;
	}
	look();
}

void Session::on_refused(ServerError error)
{
	jb_log(LOG_INFO, "the server refused: %s", server_error_name(error));
	const Reaction r = reaction(error);
	sock_ = r == Reaction::StartAgain ? Sock::Connecting : Sock::Down;
	// those two are over by themselves: the recognition starts again, or the sign-in is renewed
	if (r != Reaction::StartAgain && r != Reaction::RefreshToken)
		refusal_ = Refusal{error, now_ms()};
}

// ---- the names, the settings, the clock ----------------------------------------------------------------------------

void Session::report_host(WsClient::Open outcome)
{
	const std::lock_guard<std::mutex> lock(hosts_mutex_);
	hosts_.report(outcome == WsClient::Open::Transport || outcome == WsClient::Open::Tls);
}

std::string Session::site()
{
	const std::lock_guard<std::mutex> lock(hosts_mutex_);
	return hosts_.site();
}

std::string Session::api_url()
{
#ifdef JBM_BENCH_HOOKS
	if (!bench_.server.empty())
		return "https://" + bench_.server;
#endif
	const std::lock_guard<std::mutex> lock(hosts_mutex_);
	return hosts_.api();
}

std::string Session::socket_url()
{
#ifdef JBM_BENCH_HOOKS
	if (!bench_.server.empty())
		return "wss://" + bench_.server;
#endif
	const std::lock_guard<std::mutex> lock(hosts_mutex_);
	return hosts_.socket();
}

void Session::load_config()
{
	OBSDataAutoRelease data = json_store_load(obs_current_module(), kConfigFile);
	if (data)
		config_ = read_config(raw_config(data));
	hosts_ = Hosts(config_.host);
	mic_.set_saved(config_.mics);
	state_.listen = config_.listen;
	state_.site = hosts_.site();
	written_ = obs_data_get_json(config_data(config_));
}

// Writes config.json when something it holds has changed.
void Session::save_config()
{
	config_.mics = mic_.saved();
	{
		const std::lock_guard<std::mutex> lock(hosts_mutex_);
		config_.host = hosts_.index();
	}
	OBSDataAutoRelease data = config_data(config_);
	const std::string json = obs_data_get_json(data);
	if (json == written_)
		return;
	json_store_save(obs_current_module(), kConfigFile, data);
	written_ = json; // a failed write is not tried again every second
}

int64_t Session::now_ms() const
{
	const int64_t now = static_cast<int64_t>(os_gettime_ns() / 1000000);
#ifdef JBM_BENCH_HOOKS
	return now + bench_.skew_ms;
#else
	return now;
#endif
}

bool Session::offline() const
{
#ifdef JBM_BENCH_HOOKS
	return bench_.offline;
#else
	return false;
#endif
}

} // namespace jbl
