#include "obs/load_probe.hpp"

#include <string>

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/bmem.h>
#include <util/platform.h>

#include <QLabel>
#include <QSlider>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

#ifdef _WIN32
#include <windows.h>
#include <mmdeviceapi.h>
#endif

#include "obs/log.hpp"

namespace {

// Id of the default render endpoint, the way libobs reads it.
std::string default_render_id()
{
#ifdef _WIN32
	std::string out = "-";
	IMMDeviceEnumerator *enumerator = nullptr;
	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
				      reinterpret_cast<void **>(&enumerator));
	if (FAILED(hr) || !enumerator)
		return out;
	IMMDevice *device = nullptr;
	if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) && device) {
		LPWSTR wid = nullptr;
		if (SUCCEEDED(device->GetId(&wid)) && wid) {
			char *utf8 = nullptr;
			os_wcs_to_utf8_ptr(wid, 0, &utf8);
			if (utf8)
				out = utf8;
			bfree(utf8);
			CoTaskMemFree(wid);
		}
		device->Release();
	}
	enumerator->Release();
	return out;
#else
	return "-";
#endif
}

bool log_source(void *, obs_source_t *source)
{
	if (!(obs_source_get_output_flags(source) & OBS_SOURCE_DO_NOT_SELF_MONITOR))
		return true;
	obs_data_t *settings = obs_source_get_settings(source);
	jb_log(LOG_INFO, "source '%s' device_id '%s'", obs_source_get_name(source),
	       obs_data_get_string(settings, "device_id"));
	obs_data_release(settings);
	return true;
}

void log_audio_ids(void *)
{
	obs_enum_sources(log_source, nullptr);
	const char *name = nullptr;
	const char *id = nullptr;
	obs_get_audio_monitoring_device(&name, &id);
	jb_log(LOG_INFO, "monitoring device '%s' id '%s'", name ? name : "-", id ? id : "-");
	jb_log(LOG_INFO, "default render endpoint id '%s'", default_render_id().c_str());
}

// The first-start flag is a file in the module config directory.
std::string shown_flag_path()
{
	char *dir = obs_module_config_path("");
	std::string path = std::string(dir ? dir : "") + "dock_shown";
	if (dir)
		os_mkdirs(dir);
	bfree(dir);
	return path;
}

QWidget *dock_widget = nullptr;

void on_frontend_event(enum obs_frontend_event event, void *)
{
	if (event != OBS_FRONTEND_EVENT_FINISHED_LOADING || !dock_widget)
		return;
	std::string flag = shown_flag_path();
	if (os_file_exists(flag.c_str()))
		return;
	if (QWidget *dock = dock_widget->parentWidget())
		dock->show();
	os_quick_write_utf8_file(flag.c_str(), "1", 1, false);
}

} // namespace

void probe_log_load_info()
{
	char *cfg = obs_module_config_path("");
	jb_log(LOG_INFO, "obs %s, qt built %s, qt running %s", obs_get_version_string(), QT_VERSION_STR, qVersion());
	jb_log(LOG_INFO, "config path '%s'", cfg ? cfg : "-");
	jb_log(LOG_INFO, "module path '%s'", obs_get_module_binary_path(obs_current_module()));
	bfree(cfg);
}

void probe_register_ui()
{
	auto *body = new QWidget();
	auto *layout = new QVBoxLayout(body);
	auto *label = new QLabel(obs_module_text("ProbeLabel"), body);
	auto *slider = new QSlider(Qt::Horizontal, body);
	slider->setRange(-600, 0);
	slider->setValue(-120);
	layout->addWidget(label);
	layout->addWidget(slider);
	layout->addStretch();
	QObject::connect(slider, &QSlider::valueChanged, label,
			 [label](int v) { label->setText(QString::number(v / 10.0, 'f', 1) + " dB"); });
	dock_widget = body;
	obs_frontend_add_dock_by_id("jeetbot-probe", obs_module_text("ProbeDockTitle"), body);
	obs_frontend_add_tools_menu_item(obs_module_text("LogAudioIds"), log_audio_ids, nullptr);
	obs_frontend_add_event_callback(on_frontend_event, nullptr);
}
