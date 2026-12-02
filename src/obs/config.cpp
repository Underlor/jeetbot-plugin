#include "obs/config.hpp"

#include <obs-module.h>
#include <util/bmem.h>
#include <util/platform.h>

#include <string>

#include "obs/log.hpp"

namespace {

constexpr int kConfigVersion = 1;

struct BString {
	char *p;
	explicit BString(char *s) : p(s) {}
	~BString() { bfree(p); }
	BString(const BString &) = delete;
	BString &operator=(const BString &) = delete;
};

} // namespace

ModuleConfig config_load()
{
	ModuleConfig cfg;
	BString path(obs_module_config_path("config.json"));
	if (!path.p)
		return cfg;
	obs_data_t *data = obs_data_create_from_json_file_safe(path.p, "bak");
	if (!data)
		return cfg;
	cfg.dock_shown_once = obs_data_get_bool(data, "dock_shown_once");
	obs_data_release(data);
	return cfg;
}

bool config_save(const ModuleConfig &cfg)
{
	BString dir(obs_module_config_path(""));
	BString path(obs_module_config_path("config.json"));
	if (!dir.p || !path.p)
		return false;
	os_mkdirs(dir.p);

	obs_data_t *data = obs_data_create();
	obs_data_set_int(data, "v", kConfigVersion);
	obs_data_set_bool(data, "dock_shown_once", cfg.dock_shown_once);
	const bool ok = obs_data_save_json_safe(data, path.p, "tmp", "bak");
	obs_data_release(data);
	if (!ok)
		jb_log(LOG_WARNING, "could not write %s", path.p);
	return ok;
}
