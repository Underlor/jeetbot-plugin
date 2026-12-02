#include "obs/settings_io.hpp"

#include "core/settings.hpp"

jbm::SourceSettings settings_read(obs_source_t *source)
{
	jbm::RawSettings raw;
	obs_data_t *priv = obs_source_get_private_settings(source);
	obs_data_t *obj = priv ? obs_data_get_obj(priv, jbm::kSettingsKey) : nullptr;
	if (obj) {
		raw.present = true;
		raw.v = obs_data_get_int(obj, "v");
		raw.mode = obs_data_get_string(obj, "mode");
		raw.has_db = obs_data_has_user_value(obj, "db");
		raw.db = obs_data_get_double(obj, "db");
		raw.muted = obs_data_get_bool(obj, "muted");
	}
	obs_data_release(obj);
	obs_data_release(priv);
	return jbm::normalize(raw);
}

void settings_write(obs_source_t *source, const jbm::SourceSettings &s)
{
	obs_data_t *priv = obs_source_get_private_settings(source);
	if (!priv)
		return;
	// get-or-create: keys we do not know stay in the object
	obs_data_t *obj = obs_data_get_obj(priv, jbm::kSettingsKey);
	if (!obj)
		obj = obs_data_create();
	obs_data_set_int(obj, "v", jbm::kSchemaVersion);
	obs_data_set_string(obj, "mode", jbm::mode_name(s.mode));
	if (s.has_db)
		obs_data_set_double(obj, "db", double(s.db));
	else
		obs_data_unset_user_value(obj, "db");
	obs_data_set_bool(obj, "muted", s.muted);
	obs_data_set_obj(priv, jbm::kSettingsKey, obj);
	obs_data_release(obj);
	obs_data_release(priv);
}
