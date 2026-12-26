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

// The second module, «JeetBot» (jeetbot-link), built and installed apart from the volume module.

#include <obs-module.h>
#include <plugin-support.h>

#include <memory>

#include "core/version.hpp"
#include "link/net/curl_global.hpp"
#ifdef JBM_BENCH_HOOKS
#include "link/bench_api.hpp"
#endif
#include "link/session.hpp"
#include "link/ui/dock.hpp"
#include "shared/log.hpp"
#include "shared/mon_api.hpp"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("jeetbot-link", "en-US")

const char jb_log_name[] = "jeetbot-link";

namespace {

std::unique_ptr<jbl::Session> g_session;

} // namespace

// What OBS's plugin list shows in place of the file name.
const char *obs_module_name(void)
{
	return "JeetBot";
}

const char *obs_module_description(void)
{
	return obs_module_text("Plugin.Description");
}

bool obs_module_load(void)
{
	// R120: the same rule as the volume module.
	if (!jbm::obs_version_supported(obs_get_version())) {
		jb_log(LOG_ERROR, "OBS %s is too old, 31.1.0 or newer is needed", obs_get_version_string());
		return false;
	}
	mon_api_init();
	jb_log(LOG_INFO, "loaded %s from %s", PLUGIN_VERSION, obs_get_module_binary_path(obs_current_module()));
	jb_log(LOG_INFO, "network: %s", jbl::curl_library().c_str());
	g_session = std::make_unique<jbl::Session>();
	jbl::dock_create(*g_session);
#ifdef JBM_BENCH_HOOKS
	jb_log(LOG_WARNING, "bench hooks compiled in");
	jbl::bench_load(*g_session);
#endif
	return true;
}

#ifdef JBM_BENCH_HOOKS
// obs-websocket wants vendors registered here, after every module has loaded.
void obs_module_post_load(void)
{
	jbl::bench_register();
}
#endif

void obs_module_unload(void)
{
#ifdef JBM_BENCH_HOOKS
	jbl::bench_unload();
#endif
	jbl::dock_destroy();
	g_session.reset();
	jb_log(LOG_INFO, "unloaded");
}
