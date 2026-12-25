#include "shared/json_store.hpp"

#include <util/bmem.h>
#include <util/platform.h>

#include "shared/log.hpp"

namespace {

struct BString {
	char *p;
	explicit BString(char *s) : p(s) {}
	~BString() { bfree(p); }
	BString(const BString &) = delete;
	BString &operator=(const BString &) = delete;
};

} // namespace

obs_data_t *json_store_load(obs_module_t *module, const char *file)
{
	BString path(obs_module_get_config_path(module, file));
	return path.p ? obs_data_create_from_json_file_safe(path.p, "bak") : nullptr;
}

bool json_store_save(obs_module_t *module, const char *file, obs_data_t *data)
{
	BString dir(obs_module_get_config_path(module, ""));
	BString path(obs_module_get_config_path(module, file));
	if (!dir.p || !path.p)
		return false;
	os_mkdirs(dir.p);

	const bool ok = obs_data_save_json_safe(data, path.p, "tmp", "bak");
	if (!ok)
		jb_log(LOG_WARNING, "could not write %s", path.p);
	return ok;
}
