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

#include "obs/bench_hooks.hpp"

#include "shared/log.hpp"

#include <util/platform.h>

#include <atomic>
#include <cstdlib>
#include <cstring>

namespace {

struct PausePoint {
	const char *name;
	std::atomic<int> ms;
};

PausePoint g_points[] = {{"resync", 0},        {"reconcile_apply", 0}, {"destroy_detach", 0},    {"source_destroy", 0},
			 {"source_remove", 0}, {"check_marker", 0},    {"check_copy_unheard", 0}};

PausePoint *find_point(const char *name)
{
	for (PausePoint &p : g_points)
		if (std::strcmp(p.name, name) == 0)
			return &p;
	return nullptr;
}

} // namespace

bool bench_ignore_conflict()
{
	static const bool on = [] {
		const char *v = std::getenv("JEETBOT_BENCH_IGNORE_CONFLICT");
		return v && std::strcmp(v, "1") == 0;
	}();
	return on;
}

void bench_pause(const char *point)
{
	PausePoint *p = find_point(point);
	if (!p)
		return;
	const int ms = p->ms.load(std::memory_order_relaxed);
	if (ms <= 0)
		return;
	jb_log(LOG_INFO, "bench pause %s begin", point);
	for (int left = ms; left > 0 && p->ms.load(std::memory_order_relaxed) > 0; left -= 10)
		os_sleep_ms(10);
	jb_log(LOG_INFO, "bench pause %s end", point);
}

bool bench_flag(const char *point)
{
	const PausePoint *p = find_point(point);
	return p && p->ms.load(std::memory_order_relaxed) > 0;
}

bool bench_set_pause(const char *point, int ms)
{
	PausePoint *p = find_point(point);
	if (!p)
		return false;
	p->ms.store(ms, std::memory_order_relaxed);
	return true;
}
