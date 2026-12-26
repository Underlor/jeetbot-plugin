#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace jbl {

// Whether microphone audio may leave the computer. The UI thread says so again with every tick; a word it has not
// repeated for three seconds no longer holds, so a UI that hangs or dies stops the sound. Any thread may close it.
class SendGate {
public:
	static constexpr int64_t kHoldMs = 3000;

	void set(bool may_send) { until_ms_.store(may_send ? now_ms() + kHoldMs : 0); }
	bool open() const { return now_ms() < until_ms_.load(); }

private:
	static int64_t now_ms()
	{
		using namespace std::chrono;
		return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
	}

	std::atomic<int64_t> until_ms_{0};
};

} // namespace jbl
