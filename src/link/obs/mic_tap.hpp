#pragma once

#include <obs.h>

#include <atomic>
#include <cstdint>
#include <mutex>

#include "link/core/ring.hpp"

namespace jbl {

// The capture callback on the microphone, and the facts it needs to decide whether viewers hear it (R78). At most one
// source at a time, so that the ring has one writer. It holds no reference to the source: a removed source must die as
// it would without us.
class MicTap {
public:
	explicit MicTap(SpscRing &ring) : ring_(ring) {}
	~MicTap() { detach(); }

	MicTap(const MicTap &) = delete;
	MicTap &operator=(const MicTap &) = delete;

	// The rate of the samples in the ring: the OBS mix rate.
	static uint32_t sample_rate();

	// T-UI, with a reference to `source` held. The callback leaves the source it was on first.
	void attach(obs_source_t *source);
	// Any thread. When it returns no callback of ours is running or will run.
	void detach();
	// The source_destroy handler, on whichever thread destroys: leaves `source` while it is still there.
	void source_destroyed(obs_source_t *source);
	// Whether the callback is on `source`, or with no argument on any source.
	bool attached_to(const obs_source_t *source) const;
	bool attached() const;

	// What the callback cannot ask libobs: set by the UI thread, read by the audio thread. «Monitor Only» is also set
	// by the source's signal while the callback is on it, without waiting for the next look.
	void set_monitor_only(bool on) { monitor_only_.store(on, std::memory_order_relaxed); }
	// The audio tracks viewers hear; kAnyTrack during a check, 0 when neither.
	void set_tracks(uint32_t tracks) { tracks_.store(tracks, std::memory_order_relaxed); }

	// Whether the newest chunk went into the ring as silence because viewers do not hear the microphone. False while the
	// device has delivered nothing.
	bool silent() const { return silent_.load(std::memory_order_relaxed); }

private:
	// The capture callback, on the thread that delivers the source's audio. It lives alone in tap_cb.cpp.
	static void capture_cb(void *param, obs_source_t *source, const audio_data *data, bool muted);
	// "audio_monitoring" of the tapped source, on the thread that changes it. It takes no mutex: detach_held, which
	// holds mutex_, waits for it.
	static void monitoring_cb(void *param, calldata_t *data);
	void detach_held(); // mutex_ held

	SpscRing &ring_;
	// T-UI and the destroying thread; never the audio thread. The source_destroy handler waits for it, so the raw
	// pointer is valid for as long as it is held.
	mutable std::mutex mutex_;
	obs_source_t *source_ = nullptr;
	uint32_t channels_ = 0; // written before the callback is added, read by it
	std::atomic<bool> monitor_only_{false};
	std::atomic<uint32_t> tracks_{0};
	std::atomic<bool> silent_{false};
};

} // namespace jbl
