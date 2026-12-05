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

#include "obs/selftest.hpp"

// The routing check's capture callback. Same gates as tap_cb.cpp, stricter: it reads the audio it is given and the
// listener's fields and calls nothing. It mixes the chunk down to mono and appends it to the listener's buffer; the
// first chunk goes where its timestamp falls, every later one right after the one before (timestamps jitter by a
// few milliseconds, which would smear the marker). The release store publishes the frames to the worker, which
// reads only below the index.
void listen_cb(void *param, obs_source_t *, const audio_data *ad, bool)
{
	Listener *l = static_cast<Listener *>(param);
	if (l->channels == 0 || l->rate == 0)
		return;

	const size_t written = l->written.load(std::memory_order_relaxed); // the only writer
	int64_t start = int64_t(written);
	if (written == 0) {
		// Frames from base_ns to the chunk's stamp; negative when the chunk starts before base_ns.
		const int64_t delta_us = (int64_t(ad->timestamp) - int64_t(l->base_ns)) / 1000;
		start = delta_us * int64_t(l->rate) / 1000000;
	}
	const int64_t end = start + int64_t(ad->frames);
	const int64_t from = start < 0 ? 0 : start;
	const int64_t to = end > int64_t(l->capacity) ? int64_t(l->capacity) : end;
	if (from >= to)
		return;

	const float scale = 1.0f / float(l->channels);
	for (int64_t i = from; i < to; i++) {
		const size_t at = size_t(i - start);
		float sum = 0;
		for (size_t c = 0; c < l->channels && c < MAX_AV_PLANES; c++)
			if (ad->data[c])
				sum += reinterpret_cast<const float *>(ad->data[c])[at];
		l->samples[i] = sum * scale;
	}
	l->written.store(size_t(to), std::memory_order_release);
}
