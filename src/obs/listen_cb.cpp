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
// listener's fields and calls nothing but the placement of core/listen.hpp, which neither waits nor allocates.
// The release store publishes the frames, and where the first of them landed, to the worker, which reads only below
// the index; `delivered` tells it that the input sent something at all, placed or not.
void listen_cb(void *param, obs_source_t *, const audio_data *ad, bool)
{
	Listener *l = static_cast<Listener *>(param);
	if (l->channels == 0 || l->buf.rate == 0)
		return;
	l->delivered.store(true, std::memory_order_relaxed);

	const float *planes[MAX_AV_PLANES] = {};
	const size_t channels = l->channels < MAX_AV_PLANES ? l->channels : MAX_AV_PLANES;
	for (size_t c = 0; c < channels; c++)
		planes[c] = reinterpret_cast<const float *>(ad->data[c]);

	const size_t written = l->written.load(std::memory_order_relaxed); // the only writer
	size_t first = SIZE_MAX;
	const size_t end = jbm::listen_place(l->buf, written, ad->timestamp, planes, channels, ad->frames, &first);
	if (end == written)
		return;
	if (written == 0)
		l->first.store(first, std::memory_order_relaxed);
	l->written.store(end, std::memory_order_release);
}
