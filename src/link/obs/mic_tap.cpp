#include "link/obs/mic_tap.hpp"

#include "shared/mon_api.hpp"

namespace jbl {

uint32_t MicTap::sample_rate()
{
	audio_t *audio = obs_get_audio();
	return audio ? audio_output_get_sample_rate(audio) : 0;
}

void MicTap::attach(obs_source_t *source)
{
	audio_t *audio = obs_get_audio();
	const bool monitor_only = mon_api_get(source) == jbm::CoreMon::MonitorOnly;

	std::lock_guard<std::mutex> lock(mutex_);
	detach_held();
	if (!audio)
		return;
	channels_ = static_cast<uint32_t>(audio_output_get_channels(audio));
	set_monitor_only(monitor_only);
	silent_.store(false, std::memory_order_relaxed);
	source_ = source;
	obs_source_add_audio_capture_callback(source, capture_cb, this);
}

void MicTap::detach()
{
	std::lock_guard<std::mutex> lock(mutex_);
	detach_held();
}

void MicTap::source_destroyed(obs_source_t *source)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (source_ == source)
		detach_held();
}

bool MicTap::attached_to(const obs_source_t *source) const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return source && source_ == source;
}

bool MicTap::attached() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return source_ != nullptr;
}

void MicTap::detach_held()
{
	if (!source_)
		return;
	// libobs runs the callbacks of a source under a mutex of its own, which this call takes: none runs after it
	obs_source_remove_audio_capture_callback(source_, capture_cb, this);
	source_ = nullptr;
	silent_.store(false, std::memory_order_relaxed);
}

} // namespace jbl
