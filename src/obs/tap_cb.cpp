/*
Jeetbot plugin for OBS Studio
Copyright (C) 2026 Underlor

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#include "obs/twin.hpp"

#include <util/platform.h>

void tap_cb(void *param, obs_source_t *src, const audio_data *ad,
	    bool /* muted: the level is ours, the source's mute is not */)
{
	Tap *tap = static_cast<Tap *>(param);
	const uint64_t now = os_gettime_ns();

	if (!tap->forward_.load(std::memory_order_relaxed)) {
		tap->skipped_.fetch_add(1, std::memory_order_relaxed);
		tap->last_fwd_ns_ = 0;
		return;
	}
	if (!obs_source_active(src)) {
		tap->last_fwd_ns_ = 0;
		return;
	}

	obs_audio_info oai;
	if (!obs_get_audio_info(&oai))
		return;

	obs_source_audio out = {};
	for (size_t c = 0; c < MAX_AV_PLANES; c++)
		out.data[c] = ad->data[c];
	out.frames = ad->frames;
	out.speakers = oai.speakers;
	out.format = AUDIO_FORMAT_FLOAT_PLANAR;
	out.samples_per_sec = oai.samples_per_sec;
	out.timestamp = now;
	obs_source_output_audio(tap->twin_, &out);

	// One writer (this thread), so a plain load and store is enough.
	const uint64_t spent = os_gettime_ns() - now;
	if (spent > tap->max_cb_ns_.load(std::memory_order_relaxed))
		tap->max_cb_ns_.store(spent, std::memory_order_relaxed);
	if (tap->last_fwd_ns_) {
		const uint64_t gap = now - tap->last_fwd_ns_;
		if (gap > tap->max_gap_ns_.load(std::memory_order_relaxed))
			tap->max_gap_ns_.store(gap, std::memory_order_relaxed);
	}
	tap->last_fwd_ns_ = now;
	tap->forwarded_.fetch_add(1, std::memory_order_relaxed);
}
