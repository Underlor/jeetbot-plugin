#include "obs/default_device.hpp"

#ifdef _WIN32
#include <windows.h>
#include <mmdeviceapi.h>

#include <util/bmem.h>
#include <util/platform.h>

// COM is already initialised on the UI thread by libobs, so there is no CoInitializeEx here.
std::string default_render_device_id()
{
	std::string out;
	IMMDeviceEnumerator *enumerator = nullptr;
	IMMDevice *device = nullptr;
	LPWSTR wide = nullptr;

	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
				      reinterpret_cast<void **>(&enumerator));
	if (SUCCEEDED(hr))
		hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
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

const char *output_capture_kind()
{
	return "wasapi_output_capture";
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

#ifdef __APPLE__
const char *output_capture_kind()
{
	return "";
}
#else
const char *output_capture_kind()
{
	return "pulse_output_capture";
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
