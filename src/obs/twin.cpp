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

#include "shared/log.hpp"
#include "shared/mon_api.hpp"

#include <util/bmem.h>

namespace {

constexpr const char *kTwinId = "jeetbot_monitor_twin";

const char *twin_get_name(void *)
{
	return "Jeetbot monitor twin";
}

void *twin_data_create(obs_data_t *, obs_source_t *)
{
	return bzalloc(1);
}

void twin_data_destroy(void *data)
{
	bfree(data);
}

} // namespace

void twin_register_source_type()
{
	static obs_source_info info = {};
	info.id = kTwinId;
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_CAP_DISABLED;
	info.get_name = twin_get_name;
	info.create = twin_data_create;
	info.destroy = twin_data_destroy;
	obs_register_source(&info);
}

obs_source_t *twin_create(const char *name, float mul)
{
	obs_source_t *twin = obs_source_create_private(kTwinId, name, nullptr);
	if (!twin)
		return nullptr;
	obs_source_set_volume(twin, mul);
	obs_source_inc_active(twin);
	mon_api_set_twin(twin, true);
	return twin;
}

void twin_release(obs_source_t *twin)
{
	mon_api_set_twin(twin, false);
	obs_source_dec_active(twin);
	obs_source_release(twin);
}

Tap::Tap(obs_source_t *twin, uintptr_t original, std::string name, float mul)
	: twin_(twin),
	  original_(original),
	  name_(std::move(name)),
	  last_mul_(mul)
{
}

Tap::~Tap()
{
	if (!detached_)
		jb_log(LOG_ERROR, "tap for \"%s\" dropped without detach", name_.c_str());
}

std::shared_ptr<Tap> Tap::attach(obs_source_t *original, float mul)
{
	const char *src_name = obs_source_get_name(original);
	std::string name = std::string(src_name ? src_name : "") + " (Jeetbot)";

	obs_source_t *twin = twin_create(name.c_str(), mul);
	if (!twin)
		return nullptr;

	std::shared_ptr<Tap> tap(new Tap(twin, reinterpret_cast<uintptr_t>(original), name, mul));
	obs_source_add_audio_capture_callback(original, tap_cb, tap.get());
	jb_log(LOG_INFO, "twin created \"%s\"", tap->name_.c_str());
	return tap;
}

bool Tap::is_for(const obs_source_t *s) const
{
	return reinterpret_cast<uintptr_t>(s) == original_;
}

void Tap::detach(obs_source_t *original)
{
	std::lock_guard<std::mutex> guard(mutex_);
	if (detached_)
		return;
	detached_ = true;

	// Removing the callback waits for one that is running, so nothing
	// reaches the twin after this line.
	if (original)
		obs_source_remove_audio_capture_callback(original, tap_cb, this);
	twin_release(twin_);
	jb_log(LOG_INFO, "twin released \"%s\"", name_.c_str());
}

void Tap::set_forward(bool on)
{
	forward_.store(on, std::memory_order_relaxed);
}

void Tap::set_gain(float mul)
{
	std::lock_guard<std::mutex> guard(mutex_);
	if (detached_ || mul == last_mul_)
		return;
	last_mul_ = mul;
	obs_source_set_volume(twin_, mul);
}

void Tap::restart_monitor()
{
	std::lock_guard<std::mutex> guard(mutex_);
	if (detached_)
		return;
	mon_api_set_twin(twin_, false);
	mon_api_set_twin(twin_, true);
}

TapStats Tap::take_stats()
{
	TapStats s;
	s.forwarded = forwarded_.exchange(0, std::memory_order_relaxed);
	s.skipped = skipped_.exchange(0, std::memory_order_relaxed);
	s.trimmed = trimmed_.exchange(0, std::memory_order_relaxed);
	s.max_cb_ns = max_cb_ns_.exchange(0, std::memory_order_relaxed);
	s.max_gap_ns = max_gap_ns_.exchange(0, std::memory_order_relaxed);
	return s;
}
