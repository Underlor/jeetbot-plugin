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

const char *class_text(jbm::InputClass c)
{
	switch (c) {
	case jbm::InputClass::Hears:
		return "hears";
	case jbm::InputClass::Clean:
		return "clean";
	case jbm::InputClass::Silent:
		return "silent";
	case jbm::InputClass::Noisy:
		return "noisy";
	}
	return "";
}

bool class_from(const std::string &s, jbm::InputClass &out)
{
	for (jbm::InputClass c :
	     {jbm::InputClass::Hears, jbm::InputClass::Clean, jbm::InputClass::Silent, jbm::InputClass::Noisy})
		if (s == class_text(c)) {
			out = c;
			return true;
		}
	return false;
}

std::vector<jbm::StoredResult> read_results(obs_data_t *data)
{
	std::vector<jbm::StoredResult> out;
	obs_data_array_t *arr = obs_data_get_array(data, "results");
	const size_t n = arr ? obs_data_array_count(arr) : 0;
	for (size_t i = 0; i < n; i++) {
		obs_data_t *item = obs_data_array_item(arr, i);
		jbm::StoredResult r;
		r.mon.id = obs_data_get_string(item, "mon");
		r.mon.resolved_default = obs_data_get_string(item, "mon_default");
		r.input.uuid = obs_data_get_string(item, "uuid");
		r.input.kind = obs_data_get_string(item, "kind");
		r.input.device_or_window = obs_data_get_string(item, "device");
		r.input.resolved_default = obs_data_get_string(item, "device_default");
		r.collection = obs_data_get_string(item, "collection");
		if (class_from(obs_data_get_string(item, "class"), r.cls) && !r.input.uuid.empty())
			out.push_back(std::move(r));
		obs_data_release(item);
	}
	obs_data_array_release(arr);
	return out;
}

void write_results(obs_data_t *data, const std::vector<jbm::StoredResult> &results)
{
	obs_data_array_t *arr = obs_data_array_create();
	for (const jbm::StoredResult &r : results) {
		obs_data_t *item = obs_data_create();
		obs_data_set_string(item, "mon", r.mon.id.c_str());
		obs_data_set_string(item, "mon_default", r.mon.resolved_default.c_str());
		obs_data_set_string(item, "uuid", r.input.uuid.c_str());
		obs_data_set_string(item, "kind", r.input.kind.c_str());
		obs_data_set_string(item, "device", r.input.device_or_window.c_str());
		obs_data_set_string(item, "device_default", r.input.resolved_default.c_str());
		obs_data_set_string(item, "class", class_text(r.cls));
		obs_data_set_string(item, "collection", r.collection.c_str());
		obs_data_array_push_back(arr, item);
		obs_data_release(item);
	}
	obs_data_set_array(data, "results", arr);
	obs_data_array_release(arr);
}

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
	cfg.heard_only = obs_data_get_bool(data, "heard_only");
	cfg.needs_open = obs_data_get_bool(data, "needs_open");
	cfg.results = read_results(data);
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
	obs_data_set_bool(data, "heard_only", cfg.heard_only);
	obs_data_set_bool(data, "needs_open", cfg.needs_open);
	write_results(data, cfg.results);
	const bool ok = obs_data_save_json_safe(data, path.p, "tmp", "bak");
	obs_data_release(data);
	if (!ok)
		jb_log(LOG_WARNING, "could not write %s", path.p);
	return ok;
}
