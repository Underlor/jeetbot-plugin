#pragma once

// Test code, compiled only with JBM_BENCH_HOOKS. The tap, the sources and the live gate of this module, driven by the
// bench through obs-websocket (vendor "jeetbot_link_bench").

namespace jbl {

void bench_load();     // T-UI, obs_module_load
void bench_register(); // T-UI, obs_module_post_load
void bench_unload();   // T-UI, obs_module_unload

} // namespace jbl
