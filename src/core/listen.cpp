#include "core/listen.hpp"

namespace jbm {

size_t listen_place(const ListenBuffer &b, size_t written, uint64_t timestamp_ns, const float *const *planes,
		    size_t channels, size_t frames, size_t *first)
{
	if (!b.samples || b.rate == 0 || frames == 0)
		return written;
	if (channels > kListenMaxChannels)
		channels = kListenMaxChannels;

	// Frames from base_ns to the chunk's stamp; negative when the chunk starts before base_ns.
	const int64_t delta_us = (int64_t(timestamp_ns) - int64_t(b.base_ns)) / 1000;
	const int64_t stamped = delta_us * int64_t(b.rate) / 1000000;
	const int64_t after = int64_t(written);
	const int64_t off = stamped > after ? stamped - after : after - stamped;
	const int64_t jump = int64_t(kListenJumpNs / 1000) * int64_t(b.rate) / 1000000;
	const int64_t start = written == 0 || (b.device_timed && off >= jump) ? stamped : after;

	int64_t from = start < after ? after : start;
	if (from < 0)
		from = 0;
	const int64_t end = start + int64_t(frames);
	const int64_t to = end > int64_t(b.capacity) ? int64_t(b.capacity) : end;
	if (from >= to)
		return written;
	if (first && written == 0)
		*first = size_t(from);

	bool used[kListenMaxChannels] = {};
	size_t n = 0;
	for (size_t c = 0; c < channels; c++) {
		if (!planes[c])
			continue;
		for (int64_t i = from; i < to && !used[c]; i++)
			used[c] = planes[c][i - start] != 0.0f;
		n += used[c] ? 1 : 0;
	}
	const float scale = n ? 1.0f / float(n) : 0.0f;
	for (int64_t i = from; i < to; i++) {
		float sum = 0;
		for (size_t c = 0; c < channels; c++)
			if (used[c])
				sum += planes[c][i - start];
		b.samples[i] = sum * scale;
	}
	return size_t(to);
}

} // namespace jbm
