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
#include <util/util_uint64.h>

namespace {

// The twin's chunks are stamped this far ahead of now. On OBS 33 a private
// source's audio is queued for the mix like any source's, although the twin is
// never mixed, and OBS adds audio buffering for every source, the stream and
// the recording included, whenever one source's queued audio starts before the
// mix position; that buffering stays until OBS restarts. OBS treats a stamp
// within 70 ms of where the previous chunk ended as continuing it and moves it
// there, so after a short break a chunk stamped now can be moved up to 70 ms
// into the past. Stamped further ahead than that, it never starts before the
// mix position. Monitoring reads no timestamp of a source without video, so
// what is heard does not move.
constexpr uint64_t kAheadNs = 100000000;

// When the source's audio stops coming for a while and its producer keeps it queued meanwhile (the browser's audio
// thread held up, or OBS stopped while the browser's audio service runs on), the queued chunks come back to back
// after the break. Monitoring writes whatever it is given and drops nothing: the Pulse stream keeps the extra queued
// and WASAPI's buffer does too, so a burst like this stays as delay until the monitor is started again. After a
// break of at least kBreakNs, for kTrimWindowNs, the twin is given no more than the time since the break plus
// kTrimSlackNs; the rest of the burst is old sound and is dropped. Between breaks nothing is dropped, so a source
// that delivers in uneven chunks is fed as it comes.
constexpr uint64_t kBreakNs = 100000000;
constexpr uint64_t kTrimWindowNs = 1000000000;
constexpr uint64_t kTrimSlackNs = 30000000;

} // namespace

void tap_cb(void *param, obs_source_t *src, const audio_data *ad,
	    bool /* muted: the level is ours, the source's mute is not */)
{
	Tap *tap = static_cast<Tap *>(param);
	const uint64_t now = os_gettime_ns();

	if (!tap->forward_.load(std::memory_order_relaxed)) {
		tap->skipped_.fetch_add(1, std::memory_order_relaxed);
		tap->last_fwd_ns_ = 0;
		tap->last_seen_ns_ = 0;
		return;
	}
	if (!obs_source_active(src)) {
		tap->last_fwd_ns_ = 0;
		tap->last_seen_ns_ = 0;
		return;
	}

	obs_audio_info oai;
	if (!obs_get_audio_info(&oai))
		return;

	const uint64_t seen = tap->last_seen_ns_;
	tap->last_seen_ns_ = now;
	if (seen && now - seen >= kBreakNs) {
		tap->trim_from_ns_ = now;
		tap->trim_sent_ns_ = 0;
	}
	if (tap->trim_from_ns_) {
		const uint64_t since = now - tap->trim_from_ns_;
		const uint64_t chunk = util_mul_div64(ad->frames, 1000000000ULL, oai.samples_per_sec);
		if (since >= kTrimWindowNs) {
			tap->trim_from_ns_ = 0;
		} else if (tap->trim_sent_ns_ && tap->trim_sent_ns_ + chunk > since + kTrimSlackNs) {
			tap->trimmed_.fetch_add(1, std::memory_order_relaxed);
			return;
		} else {
			tap->trim_sent_ns_ += chunk;
		}
	}

	obs_source_audio out = {};
	for (size_t c = 0; c < MAX_AV_PLANES; c++)
		out.data[c] = ad->data[c];
	out.frames = ad->frames;
	out.speakers = oai.speakers;
	out.format = AUDIO_FORMAT_FLOAT_PLANAR;
	out.samples_per_sec = oai.samples_per_sec;
	out.timestamp = now + kAheadNs;
	obs_source_output_audio(tap->twin_, &out);

	// The dock's meter: the loudest sample of the chunk, a compare per sample and one relaxed store at most.
	float peak = tap->peak_.load(std::memory_order_relaxed);
	const float before = peak;
	const size_t channels = get_audio_channels(oai.speakers);
	for (size_t c = 0; c < channels && c < MAX_AV_PLANES; c++) {
		const float *samples = reinterpret_cast<const float *>(ad->data[c]);
		if (!samples)
			continue;
		for (uint32_t i = 0; i < ad->frames; i++) {
			const float v = samples[i] < 0 ? -samples[i] : samples[i];
			if (v > peak)
				peak = v;
		}
	}
	if (peak > before)
		tap->peak_.store(peak, std::memory_order_relaxed);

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
