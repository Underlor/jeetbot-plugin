#pragma once

#include "core/settings.hpp"

#include <obs.h>

// T-UI (any thread that may call libobs). Both take the source for one call only.
jbm::SourceSettings settings_read(obs_source_t *source);
void settings_write(obs_source_t *source, const jbm::SourceSettings &s); // touches only our keys
