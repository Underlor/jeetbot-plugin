#include "link/core/ring.hpp"

namespace jbl {

SpscRing::SpscRing() : samples_(kCapacity), silent_(kCapacity) {}

bool SpscRing::push(const float *mono, uint32_t n, bool silent)
{
	const uint64_t head = head_.load(std::memory_order_relaxed);
	const uint64_t tail = tail_.load(std::memory_order_acquire);
	if (n > kCapacity - size_t(head - tail)) {
		dropped_.fetch_add(n, std::memory_order_relaxed);
		return false;
	}
	for (uint32_t i = 0; i < n; i++) {
		const size_t at = size_t((head + i) % kCapacity);
		samples_[at] = silent ? 0.0f : mono[i];
		silent_[at] = silent ? 1 : 0;
	}
	head_.store(head + n, std::memory_order_release);
	return true;
}

bool SpscRing::pop(Frame &out)
{
	const uint64_t tail = tail_.load(std::memory_order_relaxed);
	const uint64_t head = head_.load(std::memory_order_acquire);
	if (tail == head)
		return false;
	const uint8_t silent = silent_[size_t(tail % kCapacity)];
	uint16_t n = 0;
	for (; n < kFrameSamples && tail + n < head; n++) {
		const size_t at = size_t((tail + n) % kCapacity);
		if (silent_[at] != silent)
			break;
		out.s[n] = samples_[at];
	}
	out.n = n;
	out.silent = silent != 0;
	tail_.store(tail + n, std::memory_order_release);
	return true;
}

uint64_t SpscRing::dropped() const
{
	return dropped_.load(std::memory_order_relaxed);
}

} // namespace jbl
