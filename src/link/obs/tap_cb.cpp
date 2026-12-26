// The capture callback of the microphone: the OBS mix format to mono, into the ring. It runs on an audio thread, so it
// only reads plain values of the source and our atomics, and writes to memory that already exists.

#include "link/obs/mic_tap.hpp"

#include <algorithm>

#include "link/core/decide.hpp"

namespace jbl {

// `muted` covers the mute button, push-to-mute and push-to-talk.
void MicTap::capture_cb(void *param, obs_source_t *source, const audio_data *data, bool muted)
{
	MicTap &tap = *static_cast<MicTap *>(param);
	// R78: the fader is not applied to these samples, and «Monitor Only» does not set `muted`
	const bool silent = !on_air_for_viewers(muted, obs_source_active(source),
						tap.monitor_only_.load(std::memory_order_relaxed),
						obs_source_get_volume(source), obs_source_get_audio_mixers(source),
						tap.tracks_.load(std::memory_order_relaxed));

	float mono[kFrameSamples];
	for (uint32_t at = 0; at < data->frames;) {
		const uint32_t n = std::min<uint32_t>(data->frames - at, kFrameSamples);
		std::fill(mono, mono + n, 0.0f);
		uint32_t mixed = 0;
		for (uint32_t c = 0; c < tap.channels_ && c < MAX_AV_PLANES; c++) {
			const float *plane = reinterpret_cast<const float *>(data->data[c]);
			if (!plane)
				continue;
			for (uint32_t i = 0; i < n; i++)
				mono[i] += plane[at + i];
			mixed++;
		}
		for (uint32_t i = 0; mixed > 1 && i < n; i++)
			mono[i] /= static_cast<float>(mixed);
		tap.ring_.push(mono, n, silent);
		at += n;
	}
	tap.silent_.store(silent, std::memory_order_relaxed);
}

} // namespace jbl
