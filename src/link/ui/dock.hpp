#pragma once

#include <obs.h>

#include <string>

namespace jbl {

class Session;

// The «JeetBot» dock; T-UI. dock_create registers it with OBS (it must happen in obs_module_load, before OBS restores
// its dock layout) and shows it once after the installation. dock_destroy runs before the session goes.
void dock_create(Session &session);
void dock_destroy();

// Opens a page of the service in the browser; nothing else is opened.
void open_page(const std::string &url);

#ifdef JBM_BENCH_HOOKS
// Test code: shows or closes the dock, and says what is on it and where.
void dock_bench_show(bool show);
void dock_bench_info(obs_data_t *answer);
#endif

} // namespace jbl
