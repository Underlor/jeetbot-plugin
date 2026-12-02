#pragma once

// Load-time diagnostics: version line, a small test dock and an audio id logger.
void probe_log_load_info();
void probe_register_ui(); // registers the dock and the Tools menu action; call from obs_module_load
