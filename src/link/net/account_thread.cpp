#include "link/net/account_thread.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

#include "link/net/curl_global.hpp"
#include "link/net/http.hpp"

namespace jbl {

namespace {

int64_t now_ms()
{
	using namespace std::chrono;
	return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

} // namespace

AccountThread::AccountThread(AccountOwner owner, TokenStore store)
	: account_(
		  std::move(owner), std::move(store),
		  [this](const HttpRequest &request) {
			  return http_call(request, [this] { return stop_ || interrupt_; });
		  },
		  now_ms)
{
	curl_global_once();
	thread_ = std::thread([this] { run(); });
}

AccountThread::~AccountThread()
{
	stop();
}

void AccountThread::post(Command command)
{
	{
		const std::lock_guard<std::mutex> lock(mutex_);
		commands_.push_back(command);
		// A cancelled or disconnected account must not wait for the call that is under way.
		if (command != Command::BeginLink)
			interrupt_ = true;
	}
	woken_.notify_one();
}

void AccountThread::wake()
{
	{
		const std::lock_guard<std::mutex> lock(mutex_);
		look_ = true;
	}
	woken_.notify_one();
}

std::string AccountThread::access_token(bool refused)
{
	std::string token = account_.access_token(refused);
	if (token.empty())
		wake();
	return token;
}

void AccountThread::request_stop()
{
	stop_ = true;
	wake();
}

void AccountThread::stop()
{
	request_stop();
	if (thread_.joinable())
		thread_.join();
}

void AccountThread::run()
{
	account_.start();
	std::optional<int64_t> next = 0;
	for (;;) {
		std::deque<Command> commands;
		{
			std::unique_lock<std::mutex> lock(mutex_);
			const auto awake = [this] {
				return stop_ || look_ || !commands_.empty();
			};
			if (next)
				woken_.wait_for(lock, std::chrono::milliseconds(std::max<int64_t>(*next - now_ms(), 0)),
						awake);
			else
				woken_.wait(lock, awake);
			look_ = false;
			commands.swap(commands_);
			interrupt_ = false;
		}
		// also when stopping: a disconnect asked for just before OBS closes still deletes the file
		for (const Command command : commands) {
			if (command == Command::BeginLink)
				account_.begin_link();
			else if (command == Command::CancelLink)
				account_.cancel_link();
			else
				account_.unlink();
		}
		if (stop_)
			return;
		next = account_.run();
	}
}

} // namespace jbl
