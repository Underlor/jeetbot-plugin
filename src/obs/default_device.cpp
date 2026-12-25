#include "obs/default_device.hpp"

#include "shared/log.hpp"

#include <cstring>

#ifdef _WIN32
#include <windows.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <wchar.h>

#include <util/bmem.h>
#include <util/platform.h>

namespace {

// PKEY_Device_EnumeratorName, spelled out so that no extra import library is needed.
const PROPERTYKEY kEnumeratorName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}},
				     24};

IMMDeviceEnumerator *make_enumerator()
{
	IMMDeviceEnumerator *enumerator = nullptr;
	if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
				    reinterpret_cast<void **>(&enumerator))))
		return nullptr;
	return enumerator;
}

// COM is already initialised on the UI thread by libobs, so there is no CoInitializeEx here.
std::string default_endpoint(ERole role)
{
	std::string out;
	IMMDeviceEnumerator *enumerator = make_enumerator();
	IMMDevice *device = nullptr;
	LPWSTR wide = nullptr;

	HRESULT hr = enumerator ? enumerator->GetDefaultAudioEndpoint(eRender, role, &device) : E_FAIL;
	if (SUCCEEDED(hr))
		hr = device->GetId(&wide);
	if (SUCCEEDED(hr) && wide) {
		char *utf8 = nullptr;
		os_wcs_to_utf8_ptr(wide, 0, &utf8);
		if (utf8) {
			out = utf8;
			bfree(utf8);
		}
	}
	if (wide)
		CoTaskMemFree(wide);
	if (device)
		device->Release();
	if (enumerator)
		enumerator->Release();
	return out;
}

} // namespace

std::string default_render_device_id()
{
	return default_endpoint(eConsole);
}

std::string default_comms_device_id()
{
	return default_endpoint(eCommunications);
}

bool endpoint_is_bt_hf(const std::string &id)
{
	bool hf = false;
	wchar_t *wide = nullptr;
	if (id.empty() || !os_utf8_to_wcs_ptr(id.c_str(), id.size(), &wide) || !wide)
		return false;
	IMMDeviceEnumerator *enumerator = make_enumerator();
	IMMDevice *device = nullptr;
	IPropertyStore *store = nullptr;
	PROPVARIANT value;
	PropVariantInit(&value);

	HRESULT hr = enumerator ? enumerator->GetDevice(wide, &device) : E_FAIL;
	if (SUCCEEDED(hr))
		hr = device->OpenPropertyStore(STGM_READ, &store);
	if (SUCCEEDED(hr))
		hr = store->GetValue(kEnumeratorName, &value);
	if (SUCCEEDED(hr) && value.vt == VT_LPWSTR && value.pwszVal)
		hf = _wcsicmp(value.pwszVal, L"BTHHFENUM") == 0;

	PropVariantClear(&value);
	if (store)
		store->Release();
	if (device)
		device->Release();
	if (enumerator)
		enumerator->Release();
	bfree(wide);
	return hf;
}

const char *output_capture_kind()
{
	return "wasapi_output_capture";
}

// The release race is pulse-input's (default_device.hpp): nothing to do here.
void close_capture(obs_source_t *) {}

bool capture_copy_allowed(const char *kind)
{
	return std::strcmp(kind, "wasapi_input_capture") == 0 || std::strcmp(kind, "wasapi_output_capture") == 0;
}

std::string capture_id_of_endpoint(const std::string &endpoint_id)
{
	return endpoint_id;
}

std::string endpoint_of_capture_id(const std::string &device_id)
{
	return device_id;
}
#else
namespace {
constexpr const char *kMonitorSuffix = ".monitor";
constexpr size_t kMonitorSuffixLen = 8;
} // namespace

std::string default_render_device_id()
{
	return "";
}

std::string default_comms_device_id()
{
	return "";
}

bool endpoint_is_bt_hf(const std::string &)
{
	return false;
}

#ifdef __APPLE__
const char *output_capture_kind()
{
	return "";
}

void close_capture(obs_source_t *) {}

bool capture_copy_allowed(const char *)
{
	return false;
}
#else
const char *output_capture_kind()
{
	return "pulse_output_capture";
}

bool capture_copy_allowed(const char *kind)
{
	return std::strcmp(kind, "pulse_input_capture") == 0 || std::strcmp(kind, "pulse_output_capture") == 0;
}

// A device change stops the stream, then asks for the server info before it opens the new device: the round trip.
// No source is named "", so no new stream opens (pulse-input logs that as an error).
void close_capture(obs_source_t *capture)
{
	obs_data_t *old = obs_source_get_settings(capture);
	jb_log(LOG_INFO,
	       "closing the capture of \"%s\": the pulse-input error \"Unable to get source info\" is expected",
	       obs_data_get_string(old, "device_id"));
	obs_data_release(old);

	obs_data_t *settings = obs_data_create();
	obs_data_set_string(settings, "device_id", "");
	obs_source_update(capture, settings);
	obs_data_release(settings);
}
#endif

std::string capture_id_of_endpoint(const std::string &endpoint_id)
{
	return endpoint_id + kMonitorSuffix;
}

std::string endpoint_of_capture_id(const std::string &device_id)
{
	if (device_id.size() > kMonitorSuffixLen &&
	    device_id.compare(device_id.size() - kMonitorSuffixLen, kMonitorSuffixLen, kMonitorSuffix) == 0)
		return device_id.substr(0, device_id.size() - kMonitorSuffixLen);
	return device_id;
}
#endif

bool device_timed_capture(obs_source_t *capture)
{
	const char *kind = obs_source_get_id(capture);
	if (!kind || std::strncmp(kind, "wasapi_", 7) != 0)
		return false;
	if (std::strcmp(kind, "wasapi_process_output_capture") == 0)
		return true;
	obs_data_t *settings = obs_source_get_settings(capture); // with the kind's defaults
	const bool on = obs_data_get_bool(settings, "use_device_timing");
	obs_data_release(settings);
	return on;
}
