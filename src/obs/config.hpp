#pragma once

// The module's own file, config.json in the module's config directory. Not part of any scene collection.
struct ModuleConfig {
	int v = 1;
	bool dock_shown_once = false;
};

// T-UI. A missing or unreadable file gives the defaults.
ModuleConfig config_load();
// T-UI. Creates the directory first. False when the file could not be written.
bool config_save(const ModuleConfig &);
