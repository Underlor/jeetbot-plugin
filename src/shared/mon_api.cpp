#include "shared/mon_api.hpp"

#include "shared/log.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

// Same values as enum obs_monitoring_type.
constexpr int kTypeNone = 0;
constexpr int kTypeMonitorOnly = 1;
constexpr int kTypeMonitorAndOutput = 2;

using set_enabled_fn = void (*)(obs_source_t *, bool);
using get_enabled_fn = bool (*)(const obs_source_t *);
using set_type_fn = void (*)(obs_source_t *, int);
using get_type_fn = int (*)(const obs_source_t *);

set_enabled_fn g_set_enabled = nullptr;
get_enabled_fn g_get_enabled = nullptr;
set_type_fn g_set_type = nullptr;
get_type_fn g_get_type = nullptr;

void *find_symbol(const char *name)
{
#ifdef _WIN32
	HMODULE obs = GetModuleHandleW(L"obs.dll");
	return obs ? reinterpret_cast<void *>(GetProcAddress(obs, name)) : nullptr;
#else
	return dlsym(RTLD_DEFAULT, name);
#endif
}

// For the type getter and for the "audio_monitoring" payload, which carries a type on OBS 33 too.
jbm::CoreMon core_of_type(int type)
{
	switch (type) {
	case kTypeMonitorOnly:
		return jbm::CoreMon::MonitorOnly;
	case kTypeMonitorAndOutput:
		return jbm::CoreMon::On;
	default:
		return jbm::CoreMon::Off;
	}
}

} // namespace

void mon_api_init()
{
	g_set_enabled = reinterpret_cast<set_enabled_fn>(find_symbol("obs_source_set_monitoring_enabled"));
	g_get_enabled = reinterpret_cast<get_enabled_fn>(find_symbol("obs_source_get_monitoring_enabled"));
	if (g_set_enabled && g_get_enabled) {
		jb_log(LOG_INFO, "monitoring api: bool");
		return;
	}
	g_set_enabled = nullptr;
	g_get_enabled = nullptr;

	g_set_type = reinterpret_cast<set_type_fn>(find_symbol("obs_source_set_monitoring_type"));
	g_get_type = reinterpret_cast<get_type_fn>(find_symbol("obs_source_get_monitoring_type"));
	if (g_set_type && g_get_type) {
		jb_log(LOG_INFO, "monitoring api: type");
		return;
	}
	g_set_type = nullptr;
	g_get_type = nullptr;
	jb_log(LOG_ERROR, "monitoring api: none found");
}

const char *mon_api_family()
{
	if (g_get_enabled)
		return "bool";
	return g_get_type ? "type" : "none";
}

jbm::CoreMon mon_api_get(obs_source_t *source)
{
	if (g_get_enabled)
		return g_get_enabled(source) ? jbm::CoreMon::On : jbm::CoreMon::Off;
	if (g_get_type)
		return core_of_type(g_get_type(source));
	return jbm::CoreMon::Off;
}

void mon_api_set_user(obs_source_t *source, bool on)
{
	if (g_set_enabled)
		g_set_enabled(source, on);
	else if (g_set_type)
		g_set_type(source, on ? kTypeMonitorAndOutput : kTypeNone);
}

void mon_api_set_twin(obs_source_t *source, bool on)
{
	if (g_set_enabled)
		g_set_enabled(source, on);
	else if (g_set_type)
		g_set_type(source, on ? kTypeMonitorOnly : kTypeNone);
}

jbm::CoreMon mon_api_signal_value(calldata_t *data)
{
	return core_of_type(static_cast<int>(calldata_int(data, "type")));
}
