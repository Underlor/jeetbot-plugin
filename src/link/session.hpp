#pragma once

#include <QtCore/QTimer>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "link/core/backoff.hpp"
#include "link/core/decide.hpp"
#include "link/core/ring.hpp"
#include "link/core/send_flag.hpp"
#include "link/core/store_model.hpp"
#include "link/net/account_thread.hpp"
#include "link/net/sio_client.hpp"
#include "link/obs/events.hpp"
#include "link/obs/live_gate.hpp"
#include "link/obs/sources.hpp"
#include "shared/dispatcher_qt.hpp"

namespace jbl {

// What there is to show about the account and the listening.
struct SessionState {
	// the account
	bool linked = false;
	bool linking = false;  // a code is being asked for, or waits for the user
	std::string user_code; // while linking, with the page to open
	std::string link_page;
	std::optional<AccountEvent::Why> link_failed;     // why the last linking ended without a link (R108, R113)
	WsClient::Open link_failure = WsClient::Open::Ok; // for Why::NoAnswer
	bool disconnected = false;                        // the server no longer takes the sign-in (R110)
	bool saved = true;                                // false: the link lasts until OBS closes (R115)
	int64_t channel_id = 0;                           // 0 and "": not known yet
	std::string channel_name;

	// listening
	Status status = Status::NotLinked;
	std::optional<ServerError> refusal; // the one Status::Refused stands for
	bool insecure = false;              // the last certificate check failed (R94)
	bool unreachable = false;           // the last try to reach the server failed
	bool listen = true;                 // the switch
	bool live = false;                  // a stream is on: there is nothing to check (R83)
	int64_t check_left_ms = 0;          // 0: no check is running
	std::string phrase;                 // the last words recognised, "" while not connected
	std::string newer_version;          // R99; "" when none is known
	std::string site;                   // "https://" and the name in use: where the dock's links lead (R93)

	MicState mic;
};

// The module's one object. It lives on the UI thread: it collects the facts, asks decide() and applies the difference to
// the tap, the socket thread and the account thread. Events, what the threads report and a 1 s tick only say "look
// again". Every method is for the UI thread.
class Session {
public:
	Session();  // obs_module_load: connects the signals, reads the settings, starts the account thread
	~Session(); // obs_module_unload: nothing of ours runs after it

	Session(const Session &) = delete;
	Session &operator=(const Session &) = delete;

	const SessionState &state() const { return state_; }
	// Called after every look and every change, to show state() again.
	void on_change(std::function<void()> changed) { changed_ = std::move(changed); }

	// What the user does. Each one also forgets the server's last refusal, so that it is asked again.
	void link();        // asks for a code; nothing when linked already
	void cancel_link(); // while the code waits
	void unlink();      // disconnects the account (R114)
	void set_listen(bool on);
	void check();                             // starts a check, or ends the one running (R81)
	bool choose_mic(const std::string &uuid); // false when there is no such source

	// The sources with sound to choose the microphone from, in the order of the list. Asked when the list is opened.
	std::vector<SourceEntry> sources() const { return list_sources(); }
	// The loudest sample sent to the server since the last call, 0 to 1.
	float take_level();
	// Whether the dock has been shown by itself, which happens once after the installation.
	bool dock_shown_once() const { return config_.dock_shown_once; }
	void dock_shown();

private:
	void look();
	Facts facts(int64_t now) const;
	void apply(const Decision &decision, uint32_t tracks, int64_t now);
	void open_socket();
	void close_socket();
	void reap_sockets();
	void announce();
	void changed();
	void shutdown();

	AccountOwner account_owner();
	LinkOwner socket_owner(uint64_t generation);
	void on_account(const AccountEvent &event);
	void forget_account();
	void on_link(const LinkEvent &event);
	void on_refused(ServerError error);

	// any thread
	void report_host(WsClient::Open outcome);
	std::string site();
	std::string api_url();
	std::string socket_url();

	void load_config();
	void save_config();
	int64_t now_ms() const; // the clock of Facts::now_ms
	bool offline() const;

	SpscRing ring_;
	SendFlag flag_;
	QtDispatcher ui_;
	Events events_;
	Mic mic_{ring_};
	LiveGate gate_;

	std::mutex hosts_mutex_; // the socket thread and the account thread both ask and report
	Hosts hosts_;

	Config config_;
	std::string written_; // config.json as it is on disk
	std::string run_id_;  // this OBS process, for the server
	SessionState state_;
	std::optional<int64_t> check_since_; // never stored (R84)
	std::optional<Refusal> refusal_;
	Sock sock_ = Sock::Closed; // of socket_
	bool unlinking_ = false;   // what the account still says about the link just given up does not count
	bool closing_ = false;
	std::optional<Status> logged_status_;
	std::optional<ServerError> logged_refusal_;
	std::function<void()> changed_;

	std::unique_ptr<AccountThread> account_;
	std::unique_ptr<SioClient> socket_;               // the reader of the ring while there is one
	std::vector<std::unique_ptr<SioClient>> retired_; // told to stop, their threads not over yet
	uint64_t generation_ = 0;                         // of socket_: what an earlier one reports does not count
	QTimer tick_;

#ifdef JBM_BENCH_HOOKS
	friend struct BenchAccess;
	// What the tests change, see bench_api.cpp.
	struct Bench {
		std::string server;   // host:port of the test's server, in place of the service's names
		bool offline = false; // the tap and the gate without an account and a server: the test reads the ring
		bool frozen = false;  // the window is alive and looks at nothing
		int64_t skew_ms = 0;  // added to the clock
		bool may_send = false;
		uint64_t cuts = 0; // of the last look, for frozen
		uint32_t tracks = 0;
	} bench_;
#endif
};

} // namespace jbl
