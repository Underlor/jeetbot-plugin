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

#include "obs/controller.hpp"
#include "obs/router.hpp"

// Bench builds only (JBM_BENCH_HOOKS). Registers the obs-websocket vendor the bench tests drive the plugin
// through. Call it from obs_module_post_load; the objects must outlive the websocket server.
void bench_api_register(Controller &controller, Router &router, ReconcileDispatcher &ui);
// Drops the pointers: handlers answer "unloaded" afterwards. First step of unload; the requests went at OBS's exit.
void bench_api_unregister();
