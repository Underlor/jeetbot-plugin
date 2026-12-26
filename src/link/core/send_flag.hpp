#pragma once

#include <atomic>
#include <cstdint>

namespace jbl {

// Whether microphone audio may leave the computer. The UI thread opens and closes it; the signal handler of the last
// stream output that stops takes it away at once (R74). The UI thread decides from facts it read a moment earlier, so
// a decision taken before a cut does not open the flag again. No lock: any thread.
class SendFlag {
public:
	// T-UI, before it reads the facts it is going to decide from.
	uint64_t cuts() const { return word_.load() >> 1; }

	// T-UI. No effect when the flag was cut since `seen_cuts` was read.
	void set(bool open, uint64_t seen_cuts)
	{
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

	bool open() const { return (word_.load() & 1) != 0; }

private:
	std::atomic<uint64_t> word_{0}; // the number of cuts so far, and in the lowest bit whether it is open
};

} // namespace jbl
