#pragma once

// Test code, compiled only with JBM_BENCH_HOOKS. The module's session, driven by the bench through obs-websocket
// (vendor "jeetbot_link_bench").

namespace jbl {

class Session;

void bench_load(Session &session); // T-UI, obs_module_load
void bench_register();             // T-UI, obs_module_post_load
void bench_unload();               // T-UI, obs_module_unload, before the session goes

} // namespace jbl
