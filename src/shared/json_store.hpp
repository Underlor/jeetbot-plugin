#pragma once

#include <obs.h>

// A module's own json files in its config folder, written through a temporary file, with the previous one kept as .bak.
// The caller names its module (obs_current_module()). T-UI.

// Null when the file is missing or unreadable and there is no readable .bak either. The caller releases the result.
obs_data_t *json_store_load(obs_module_t *module, const char *file);

// Creates the folder first. False when the file could not be written.
bool json_store_save(obs_module_t *module, const char *file, obs_data_t *data);
