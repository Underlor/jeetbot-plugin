#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#include "link/net/oauth.hpp"

namespace jbl {

// The thread of the account: its HTTPS calls run here, so that a slow one never delays audio. It runs from construction
// to stop(); the calls of AccountOwner and TokenStore come on it. The methods are for any thread and return at once.
class AccountThread {
public:
	AccountThread(AccountOwner owner, TokenStore store);
	~AccountThread();
	AccountThread(const AccountThread &) = delete;
	AccountThread &operator=(const AccountThread &) = delete;

	void begin_link() { post(Command::BeginLink); }
	void cancel_link() { post(Command::CancelLink); }
	void unlink() { post(Command::Unlink); }
	std::string access_token(bool refused); // see Account

	// Asks the thread to end; a call in flight is given up. Returns at once.
	void request_stop();
	// request_stop() and wait for the thread, which takes less than two seconds whatever the network does. Not from a
	// call of AccountOwner.
	void stop();

private:
	enum class Command { BeginLink, CancelLink, Unlink };

	void run();
	void post(Command command);
	void wake();

	std::atomic<bool> stop_{false};
	std::atomic<bool> interrupt_{false}; // the call in flight is not wanted any more

	std::mutex mutex_; // guards the two below
	std::condition_variable woken_;
	std::deque<Command> commands_;
	bool look_ = false; // something changed: run the account

	Account account_;
	std::thread thread_; // last: it uses everything above
};

} // namespace jbl
