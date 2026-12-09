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

// Test-only switches. With JBM_BENCH_HOOKS these are real; in every release
// artifact they are inline no-ops.

#ifdef JBM_BENCH_HOOKS

// JEETBOT_BENCH_IGNORE_CONFLICT=1, read once.
bool bench_ignore_conflict();
// Sleeps the milliseconds last set for this point name; a sleep ends early when the point is set to 0 meanwhile.
void bench_pause(const char *point);
// Sets the sleep for a point; false when the point is unknown.
bool bench_set_pause(const char *point, int ms);
// Whether a point is set above 0: a switch rather than a sleep.
bool bench_flag(const char *point);

#else

inline bool bench_ignore_conflict()
{
	return false;
}
inline void bench_pause(const char *) {}
inline bool bench_flag(const char *)
{
	return false;
}

#endif
