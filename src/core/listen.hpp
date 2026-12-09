#pragma once

#include <cstddef>
#include <cstdint>

namespace jbm {

// One input's sound during a routing check (R58): mono, frame i is the sound at base_ns + i / rate. Written by the
// input's capture callback alone, so what is here takes no lock, allocates nothing and calls nothing else.
struct ListenBuffer {
	float *samples = nullptr; // `capacity` frames, zero where nothing came
	size_t capacity = 0;
	uint32_t rate = 0;
	uint64_t base_ns = 0;
};

// The most channels a chunk is read from.
inline constexpr size_t kListenMaxChannels = 8;
// A chunk stamped this far or farther from the end of the one before starts anew where its stamp falls; nearer, it is
// jitter. The same bound under which libobs puts a source's audio right after its last chunk (TS_SMOOTHING_THRESHOLD).
inline constexpr uint64_t kListenJumpNs = 70000000;

// Places one chunk of planar float audio (`channels` planes; a null plane is no channel) and returns the new end of
// what is final, or `written` when nothing of it could be placed.
// Where: right after the chunk before (timestamps jitter, by more than a chunk under load, which would smear the
// marker), except the first chunk and a chunk stamped kListenJumpNs or more away from there: that one goes where its
// timestamp falls. A loopback capture sends nothing while its device is silent, and a sound after such a gap would
// otherwise land early. The gap stays zero; what a chunk overlaps is not written again.
// What: the mean of the channels that carry sound in the chunk, so that a stereo route in a 5.1 or 7.1 mix, or a
// microphone upmixed to one channel, reads at its own level and not divided by the number of channels of the mix.
size_t listen_place(const ListenBuffer &b, size_t written, uint64_t timestamp_ns, const float *const *planes,
		    size_t channels, size_t frames);

} // namespace jbm
