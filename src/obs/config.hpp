#pragma once

#include <vector>

#include "core/routing.hpp"

// The module's own file, config.json in the module's config directory. Not part of any scene collection.
struct ModuleConfig {
	int v = 1;
	bool dock_shown_once = false;
	bool heard_only = false;                // the dock's menu: show only the sources I hear
	bool needs_open = false;                // the dock's list: the not connected sources shown, not only their line
	std::vector<jbm::StoredResult> results; // the routing check's results, oldest first (R60)
};

// T-UI. A missing or unreadable file gives the defaults; a result it cannot read is left out.
ModuleConfig config_load();
// T-UI. Creates the directory first. False when the file could not be written.
bool config_save(const ModuleConfig &);
