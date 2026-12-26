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

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>

#include <QtCore/QtGlobal>

#include <memory>

#include "core/version.hpp"
#ifdef JBM_BENCH_HOOKS
#include "obs/bench_api.hpp"
#endif
#include "obs/bench_hooks.hpp"
#include "obs/controller.hpp"
#include "obs/events.hpp"
#include "obs/router.hpp"
#include "obs/twin.hpp"
#include "shared/log.hpp"
#include "shared/mon_api.hpp"
#include "ui/dock.hpp"
#include "ui/reconcile_dispatcher_qt.hpp"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

const char jb_log_name[] = "jeetbot";

// What OBS's plugin list shows in place of the file name.
const char *obs_module_name(void)
{
	return "Jeetbot Volume";
}

const char *obs_module_description(void)
{
	return obs_module_text("Plugin.Description");
}

namespace {

// Destroyed in obs_module_unload: the dispatcher first, while the controller and the router that its pending calls
// capture still exist, then the events, the router, then the controller.
std::unique_ptr<QtReconcileDispatcher> g_ui;
std::unique_ptr<Controller> g_controller;
std::unique_ptr<Router> g_router;
std::unique_ptr<Events> g_events;

void log_banner()
{
	jb_log(LOG_INFO, "loaded %s from %s", PLUGIN_VERSION, obs_get_module_binary_path(obs_current_module()));
	jb_log(LOG_INFO, "OBS built %d.%d.%d, running %s; Qt built %s, running %s", LIBOBS_API_MAJOR_VER,
	       LIBOBS_API_MINOR_VER, LIBOBS_API_PATCH_VER, obs_get_version_string(), QT_VERSION_STR, qVersion());

	const char *dev_name = nullptr;
	const char *dev_id = nullptr;
	obs_get_audio_monitoring_device(&dev_name, &dev_id);
	audio_t *audio = obs_get_audio();
	jb_log(LOG_INFO, "monitoring api %s, device \"%s\" (%s), %u Hz, %u channels", mon_api_family(),
	       dev_name ? dev_name : "", dev_id ? dev_id : "", audio ? audio_output_get_sample_rate(audio) : 0,
	       audio ? static_cast<unsigned>(audio_output_get_channels(audio)) : 0u);

#ifdef JBM_BENCH_HOOKS
	jb_log(LOG_WARNING, "bench hooks compiled in");
	if (bench_ignore_conflict())
		jb_log(LOG_WARNING, "conflict detection IGNORED (bench)");
#endif
}

} // namespace

bool obs_module_load(void)
{
	if (!jbm::obs_version_supported(obs_get_version())) {
		obs_log(LOG_ERROR, "OBS %s is too old, 31.1.0 or newer is needed", obs_get_version_string());
		return false;
	}
	mon_api_init();
	twin_register_source_type();
	log_banner();

	// Dispatcher, controller, dock: in this order, on T-UI.
	g_ui = std::make_unique<QtReconcileDispatcher>(
		[] {
			if (g_controller)
				g_controller->reconcile_all();
			if (g_router)
				g_router->tick();
		},
		[] { obs_frontend_save(); });
	g_controller = std::make_unique<Controller>(*g_ui, [] { dock_changed(); }, [] { g_ui->request_save(); });
	g_router = std::make_unique<Router>(*g_ui, *g_controller);
	dock_create(*g_controller, *g_router);

	g_controller->conflict_watch().start([] {
		if (g_ui)
			g_ui->post_reconcile_all();
	});
	g_events = std::make_unique<Events>(*g_controller, *g_ui);
	g_events->start();
	g_router->start();
	return true;
}

#ifdef JBM_BENCH_HOOKS
// obs-websocket wants vendors registered here, after every module has loaded.
void obs_module_post_load(void)
{
	if (g_controller && g_ui && g_router)
		bench_api_register(*g_controller, *g_router, *g_ui);
}
#endif

void obs_module_unload(void)
{
#ifdef JBM_BENCH_HOOKS
	bench_api_unregister();
#endif
	// No source, frontend or capture handler of ours runs or posts after these two return; the audio_monitoring
	// handlers stop in shutdown(). All of that happens before the dispatcher goes.
	if (g_events)
		g_events->stop();
	if (g_controller)
		g_controller->conflict_watch().stop();
	dock_destroy();
	// A test under way stops here and the monitoring device goes back if a move was under way.
	if (g_router)
		g_router->stop();

	if (g_controller) {
		g_controller->shutdown();
		if (const size_t left = g_controller->tap_count())
			jb_log(LOG_ERROR, "%zu taps still registered at unload", left);
	}
	g_ui.reset();
	g_events.reset();
	g_router.reset();
	g_controller.reset();
	obs_log(LOG_INFO, "unloaded");
}
