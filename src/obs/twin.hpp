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

#pragma once

#include <obs.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

// The private twin source type that plays the "for me" level, and the tap
// that feeds it from the original's audio-capture callback.

void twin_register_source_type();

// T-UI. A private source of the twin type, at level mul, active and monitored by core: what OBS plays to the
// monitoring device. nullptr when libobs returns none. The tap's twin and the self-test's probe twin are made here.
obs_source_t *twin_create(const char *name, float mul);
// T-UI, or the destruction thread for a tap. Monitoring off, inactive, then the one strong reference released.
void twin_release(obs_source_t *twin);

struct TapStats {
	uint64_t forwarded;  // chunks passed to the twin
	uint64_t skipped;    // chunks dropped because forwarding was off
	uint64_t trimmed;    // chunks dropped because they made up for a break (see tap_cb.cpp)
	uint64_t max_cb_ns;  // longest callback
	uint64_t max_gap_ns; // longest gap between two forwarded chunks
};

// Always held through std::shared_ptr; owns the strong twin reference and
// keeps its original only as an address.
class Tap {
public:
	// T-UI. nullptr when libobs returns no twin. Forwarding starts off.
	static std::shared_ptr<Tap> attach(obs_source_t *original, float mul);
	~Tap();

	Tap(const Tap &) = delete;
	Tap &operator=(const Tap &) = delete;

	// Any thread. Compares the recorded address as an integer, never dereferences it.
	bool is_for(const obs_source_t *s) const;
	// Any thread. A second call does nothing. `original` is nullptr only when
	// it is already inside obs_source_destroy, which empties its own callback list.
	void detach(obs_source_t *original);
	// Any thread; atomic store, nothing remembered outside the tap.
	void set_forward(bool on);
	// T-UI. Does nothing when detached or when the level is the one already set.
	void set_gain(float mul);
	// T-UI. Twin monitoring off, then on. Does nothing when detached.
	void restart_monitor();
	// Any thread; returns the counters and starts them again from zero.
	TapStats take_stats();
	// Any thread. The loudest sample forwarded since the last call (linear, before the twin's volume), then 0.
	float take_peak() { return peak_.exchange(0.0f, std::memory_order_relaxed); }

private:
	Tap(obs_source_t *twin, uintptr_t original, std::string name, float mul);

	friend void tap_cb(void *tap, obs_source_t *src, const audio_data *ad, bool muted);

	obs_source_t *const twin_;
	const uintptr_t original_;
	const std::string name_;

	std::mutex mutex_; // guards detach, set_gain, restart_monitor
	bool detached_ = false;
	float last_mul_;

	// Written by the audio thread (and by forward_ from any thread).
	std::atomic<bool> forward_{false};
	std::atomic<uint64_t> forwarded_{0};
	std::atomic<uint64_t> skipped_{0};
	std::atomic<uint64_t> trimmed_{0};
	std::atomic<uint64_t> max_cb_ns_{0};
	std::atomic<uint64_t> max_gap_ns_{0};
	uint64_t last_fwd_ns_ = 0;  // owned by the audio thread, as are the three below
	uint64_t last_seen_ns_ = 0; // when the last chunk came, forwarded or not
	uint64_t trim_from_ns_ = 0; // start of the trim window after a break, 0 outside one
	uint64_t trim_sent_ns_ = 0; // audio forwarded since trim_from_ns_

	// The dock's meter, written by the audio thread; a store racing take_peak can lose one chunk's peak.
	std::atomic<float> peak_{0.0f};
};

// Registered with libobs as the capture callback; `tap` is the Tap it was added for.
void tap_cb(void *tap, obs_source_t *src, const audio_data *ad, bool muted);
