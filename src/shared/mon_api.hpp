#pragma once

#include <obs.h>

#include "shared/core_mon.hpp"

// The only place that touches OBS monitoring. OBS 31.1 and 32 have the
// monitoring-type calls, OBS 33 has the monitoring-enabled calls; both are
// looked up by name at load, so one binary runs on all of them.

void mon_api_init();                            // runtime symbol lookup; logs "monitoring api: bool|type"
jbm::CoreMon mon_api_get(obs_source_t *);       // type family: Off/MonitorOnly/On; bool family: Off/On
void mon_api_set_user(obs_source_t *, bool on); // on = monitor and output (type) / true (bool)
void mon_api_set_twin(obs_source_t *, bool on); // on = monitor only (type) / true (bool)
const char *mon_api_family();                   // "bool", "type" or "none"
// The "audio_monitoring" payload: the new value, which libobs stores only after the signal.
jbm::CoreMon mon_api_signal_value(calldata_t *);
