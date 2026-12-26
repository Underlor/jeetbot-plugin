#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace jbl {

// Whether microphone audio may leave the computer: the one gate between the tap and the network. The UI thread opens and
// closes it with every look, and a word it has not repeated for kHold no longer holds, so a window that hangs or dies
// stops the sound. The signal handler of the last stream output that stops takes it away at once (R74). The UI thread
// decides from facts it read a moment earlier, so a decision taken before a cut does not open the flag again. No lock:
// any thread.
class SendFlag {
public:
	using Clock = std::chrono::steady_clock;
	static constexpr std::chrono::milliseconds kHold{3000};

	// T-UI, before it reads the facts it is going to decide from.
	uint64_t cuts() const { return word_.load() >> 1; }

	// T-UI. No effect when the flag was cut since `seen_cuts` was read.
	void set(bool open, uint64_t seen_cuts, Clock::time_point now = Clock::now())
	{
		if (open)
			until_.store((now + kHold).time_since_epoch().count());
		uint64_t word = word_.load();
		while ((word >> 1) == seen_cuts &&
		       !word_.compare_exchange_weak(word, (seen_cuts << 1) | uint64_t(open))) {
		}
	}

	// Any thread.
	void cut()
	{
		uint64_t word = word_.load();
		while (!word_.compare_exchange_weak(word, ((word >> 1) + 1) << 1)) {
		}
	}

	bool open(Clock::time_point now = Clock::now()) const
	{
		return (word_.load() & 1) != 0 && now.time_since_epoch().count() < until_.load();
	}

private:
	std::atomic<uint64_t> word_{0}; // the number of cuts so far, and in the lowest bit whether it is open
	std::atomic<Clock::rep> until_{0};
};

} // namespace jbl
