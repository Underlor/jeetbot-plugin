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
#else
std::string default_render_device_id()
{
	return "";
}
#endif
