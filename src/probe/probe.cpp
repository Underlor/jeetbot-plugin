/*
Jeetbot plugin for OBS Studio
Copyright (C) 2026 Underlor

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

// Probe: capture every process except OBS's own process tree with WASAPI process loopback in exclude mode.
// Activation, format and timestamps follow the Application Audio Capture source of OBS (plugins/win-wasapi).
// No settings, no UI beyond the source; everything it learns goes to the log with the [jeetbot-probe] prefix.

#include <obs-module.h>
#include <util/platform.h>
#include <util/threading.h>

#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <avrt.h>
#include <ksmedia.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <cmath>
#include <cstdint>
#include <vector>

OBS_DECLARE_MODULE()

#define PLOG(level, fmt, ...) blog(level, "[jeetbot-probe] " fmt, ##__VA_ARGS__)
#define HRU(hr) static_cast<unsigned long>(hr)

using Microsoft::WRL::ComPtr;

namespace {

constexpr REFERENCE_TIME kBufferTime100ns = 5 * 10000000; // as win-wasapi
constexpr DWORD kWaitMs = 10;                             // win-wasapi polls loopback every 10 ms as well

typedef HRESULT(STDAPICALLTYPE *PFN_ActivateAudioInterfaceAsync)(LPCWSTR, REFIID, PROPVARIANT *,
								 IActivateAudioInterfaceCompletionHandler *,
								 IActivateAudioInterfaceAsyncOperation **);

class ActivationHandler
	: public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
					      Microsoft::WRL::FtmBase, IActivateAudioInterfaceCompletionHandler> {
public:
	HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	HRESULT result = E_PENDING;
	ComPtr<IUnknown> unknown;

	~ActivationHandler() { CloseHandle(done); }

	STDMETHOD(ActivateCompleted)(IActivateAudioInterfaceAsyncOperation *op) override
	{
		HRESULT activate_hr = E_FAIL;
		HRESULT hr = op->GetActivateResult(&activate_hr, unknown.ReleaseAndGetAddressOf());
		result = SUCCEEDED(hr) ? activate_hr : hr;
		SetEvent(done);
		return S_OK;
	}
};

DWORD channel_mask(speaker_layout layout)
{
	switch (layout) {
	case SPEAKERS_STEREO:
		return KSAUDIO_SPEAKER_STEREO;
	case SPEAKERS_2POINT1:
		return KSAUDIO_SPEAKER_2POINT1;
	case SPEAKERS_4POINT0:
		return KSAUDIO_SPEAKER_SURROUND;
	case SPEAKERS_4POINT1:
		return KSAUDIO_SPEAKER_SURROUND | SPEAKER_LOW_FREQUENCY;
	case SPEAKERS_5POINT1:
		return KSAUDIO_SPEAKER_5POINT1_SURROUND;
	case SPEAKERS_7POINT1:
		return KSAUDIO_SPEAKER_7POINT1_SURROUND;
	default:
		return static_cast<DWORD>(layout);
	}
}

void log_windows_version()
{
	typedef LONG(WINAPI * PFN_RtlGetVersion)(RTL_OSVERSIONINFOW *);
	auto rtl_get_version = reinterpret_cast<PFN_RtlGetVersion>(
		reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
	RTL_OSVERSIONINFOW v = {};
	v.dwOSVersionInfoSize = sizeof(v);
	if (!rtl_get_version || rtl_get_version(&v) != 0) {
		PLOG(LOG_WARNING, "RtlGetVersion unavailable");
		return;
	}

	DWORD ubr = 0;
	DWORD size = sizeof(ubr);
	RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR", RRF_RT_REG_DWORD,
		     nullptr, &ubr, &size);
	wchar_t display[64] = L"-";
	size = sizeof(display);
	RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion",
		     RRF_RT_REG_SZ, nullptr, display, &size);
	char display_utf8[64] = "-";
	os_wcs_to_utf8(display, 0, display_utf8, sizeof(display_utf8));

	PLOG(LOG_INFO, "Windows %lu.%lu build %lu.%lu (%s)%s", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber, ubr,
	     display_utf8, v.dwBuildNumber >= 22000 ? ", Windows 11" : ", Windows 10");
}

struct Probe {
	obs_source_t *source = nullptr;
	HANDLE stop = nullptr;
	HANDLE ready = nullptr;
	HANDLE thread = nullptr;
	speaker_layout speakers = SPEAKERS_UNKNOWN;

	// statistics, touched only by the capture thread
	uint64_t start_ns = 0;
	uint64_t next_report_ns = 0;
	uint64_t window_start_ns = 0;
	uint32_t packets = 0, silent = 0, discont = 0, ts_errors = 0;
	uint64_t frames = 0, total_packets = 0;
	float peak = 0.0f;
	int64_t last_lag_ns = 0;
	bool got_first = false;
};

bool activate(Probe *p, IAudioClient **out, WAVEFORMATEXTENSIBLE &wfx)
{
	HMODULE mmdevapi = LoadLibraryW(L"Mmdevapi");
	auto activate_async = mmdevapi ? reinterpret_cast<PFN_ActivateAudioInterfaceAsync>(reinterpret_cast<void *>(
						 GetProcAddress(mmdevapi, "ActivateAudioInterfaceAsync")))
				       : nullptr;
	if (!activate_async) {
		PLOG(LOG_ERROR, "ActivateAudioInterfaceAsync is not exported by Mmdevapi.dll (error %lu)",
		     GetLastError());
		return false;
	}

	// format: what OBS itself requests for Application Audio Capture, float32 at the OBS mix rate and layout
	obs_audio_info oai = {};
	obs_get_audio_info(&oai);
	const WORD channels = static_cast<WORD>(get_audio_channels(oai.speakers));
	const WORD block_align = static_cast<WORD>(channels * 4);
	wfx = {};
	wfx.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
	wfx.Format.nChannels = channels;
	wfx.Format.nSamplesPerSec = oai.samples_per_sec;
	wfx.Format.nAvgBytesPerSec = oai.samples_per_sec * block_align;
	wfx.Format.nBlockAlign = block_align;
	wfx.Format.wBitsPerSample = 32;
	wfx.Format.cbSize = sizeof(wfx) - sizeof(wfx.Format);
	wfx.Samples.wValidBitsPerSample = 32;
	wfx.dwChannelMask = channel_mask(oai.speakers);
	p->speakers = oai.speakers;
	wfx.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

	AUDIOCLIENT_ACTIVATION_PARAMS params = {};
	params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
	params.ProcessLoopbackParams.TargetProcessId = GetCurrentProcessId();
	params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE;
	PROPVARIANT prop = {};
	prop.vt = VT_BLOB;
	prop.blob.cbSize = sizeof(params);
	prop.blob.pBlobData = reinterpret_cast<BYTE *>(&params);

	ComPtr<ActivationHandler> handler = Microsoft::WRL::Make<ActivationHandler>();
	ComPtr<IActivateAudioInterfaceAsyncOperation> op;
	HRESULT hr = activate_async(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &prop, handler.Get(),
				    op.GetAddressOf());
	PLOG(LOG_INFO, "ActivateAudioInterfaceAsync(exclude tree of pid %lu): hr=0x%08lX", GetCurrentProcessId(),
	     HRU(hr));
	if (FAILED(hr))
		return false;

	const HANDLE waits[] = {p->stop, handler->done};
	if (WaitForMultipleObjects(2, waits, FALSE, 10000) != WAIT_OBJECT_0 + 1) {
		PLOG(LOG_ERROR, "activation did not complete within 10 s (or the source was removed)");
		return false;
	}
	PLOG(LOG_INFO, "activation result: hr=0x%08lX", HRU(handler->result));
	if (FAILED(handler->result) || !handler->unknown)
		return false;

	hr = handler->unknown.CopyTo(out);
	if (FAILED(hr)) {
		PLOG(LOG_ERROR, "QueryInterface(IAudioClient): hr=0x%08lX", HRU(hr));
		return false;
	}
	return true;
}

void log_format(IAudioClient *client, const WAVEFORMATEXTENSIBLE &wfx)
{
	PLOG(LOG_INFO, "requested format: float32, %u ch, %lu Hz, channel mask 0x%lX (the OBS mix format)",
	     wfx.Format.nChannels, wfx.Format.nSamplesPerSec, wfx.dwChannelMask);

	WAVEFORMATEX *mix = nullptr;
	HRESULT hr = client->GetMixFormat(&mix);
	if (FAILED(hr) || !mix) {
		PLOG(LOG_INFO, "GetMixFormat: hr=0x%08lX (process loopback has no mix format of its own)", HRU(hr));
		return;
	}
	PLOG(LOG_INFO, "GetMixFormat: tag 0x%X, %u ch, %lu Hz, %u bit", mix->wFormatTag, mix->nChannels,
	     mix->nSamplesPerSec, mix->wBitsPerSample);
	CoTaskMemFree(mix);
}

void report(Probe *p, uint64_t now)
{
	const double secs = (now - p->window_start_ns) / 1e9;
	const double peak_db = p->peak > 0.0f ? 20.0 * std::log10(p->peak) : -999.0;
	PLOG(LOG_INFO,
	     "t=%llus packets=%u (%.1f/s) frames=%llu silent-flag=%u discontinuity=%u ts-error=%u peak=%.1f dBFS "
	     "lag=%.1f ms",
	     static_cast<unsigned long long>((now - p->start_ns) / 1000000000ULL), p->packets,
	     secs > 0 ? p->packets / secs : 0.0, static_cast<unsigned long long>(p->frames), p->silent, p->discont,
	     p->ts_errors, peak_db, p->last_lag_ns / 1e6);

	p->packets = p->silent = p->discont = p->ts_errors = 0;
	p->frames = 0;
	p->peak = 0.0f;
	p->window_start_ns = now;
	const uint64_t elapsed = now - p->start_ns;
	p->next_report_ns += elapsed < 10000000000ULL ? 1000000000ULL : 10000000000ULL;
	if (p->next_report_ns <= now)
		p->next_report_ns = now + 1000000000ULL;
}

// Drains every packet that is ready. Returns false on an error that ends the capture.
bool drain(Probe *p, IAudioCaptureClient *capture, const WAVEFORMATEXTENSIBLE &wfx, std::vector<float> &silence)
{
	const uint32_t channels = wfx.Format.nChannels;
	for (;;) {
		UINT32 next = 0;
		HRESULT hr = capture->GetNextPacketSize(&next);
		if (FAILED(hr)) {
			PLOG(LOG_ERROR, "GetNextPacketSize: hr=0x%08lX", HRU(hr));
			return false;
		}
		if (!next)
			return true;

		BYTE *buffer = nullptr;
		UINT32 frames = 0;
		DWORD flags = 0;
		UINT64 pos = 0, ts = 0;
		hr = capture->GetBuffer(&buffer, &frames, &flags, &pos, &ts);
		if (FAILED(hr)) {
			PLOG(LOG_ERROR, "GetBuffer: hr=0x%08lX", HRU(hr));
			return false;
		}

		const uint64_t now = os_gettime_ns();
		if (!p->got_first) {
			p->got_first = true;
			PLOG(LOG_INFO, "first packet %.1f ms after Start: %u frames, flags 0x%lX",
			     (now - p->start_ns) / 1e6, frames, flags);
		}

		if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
			p->silent++;
			if (silence.size() < static_cast<size_t>(frames) * channels)
				silence.resize(static_cast<size_t>(frames) * channels);
			buffer = reinterpret_cast<BYTE *>(silence.data());
		} else {
			const float *s = reinterpret_cast<const float *>(buffer);
			for (size_t i = 0; i < static_cast<size_t>(frames) * channels; i++) {
				const float a = std::fabs(s[i]);
				if (a > p->peak)
					p->peak = a;
			}
		}
		if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)
			p->discont++;
		if (flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)
			p->ts_errors++;

		obs_source_audio data = {};
		data.data[0] = buffer;
		data.frames = frames;
		data.speakers = p->speakers;
		data.samples_per_sec = wfx.Format.nSamplesPerSec;
		data.format = AUDIO_FORMAT_FLOAT;
		data.timestamp = ts * 100; // as win-wasapi does for process capture: the QPC time of the packet
		obs_source_output_audio(p->source, &data);

		p->last_lag_ns = static_cast<int64_t>(now) - static_cast<int64_t>(ts * 100);
		p->packets++;
		p->total_packets++;
		p->frames += frames;

		hr = capture->ReleaseBuffer(frames);
		if (FAILED(hr)) {
			PLOG(LOG_ERROR, "ReleaseBuffer: hr=0x%08lX", HRU(hr));
			return false;
		}
	}
}

void capture_loop(Probe *p, IAudioClient *client, const WAVEFORMATEXTENSIBLE &wfx)
{
	HRESULT hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
					AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
					kBufferTime100ns, 0, &wfx.Format, nullptr);
	PLOG(LOG_INFO, "IAudioClient::Initialize: hr=0x%08lX", HRU(hr));
	if (FAILED(hr))
		return;

	ComPtr<IAudioCaptureClient> capture;
	hr = client->GetService(IID_PPV_ARGS(capture.GetAddressOf()));
	if (FAILED(hr)) {
		PLOG(LOG_ERROR, "GetService(IAudioCaptureClient): hr=0x%08lX", HRU(hr));
		return;
	}
	hr = client->SetEventHandle(p->ready);
	if (FAILED(hr)) {
		PLOG(LOG_ERROR, "SetEventHandle: hr=0x%08lX", HRU(hr));
		return;
	}
	hr = client->Start();
	if (FAILED(hr)) {
		PLOG(LOG_ERROR, "Start: hr=0x%08lX", HRU(hr));
		return;
	}

	p->start_ns = os_gettime_ns();
	p->window_start_ns = p->start_ns;
	p->next_report_ns = p->start_ns + 1000000000ULL;
	PLOG(LOG_INFO, "capture started");

	std::vector<float> silence;
	const HANDLE waits[] = {p->stop, p->ready};
	for (;;) {
		const DWORD w = WaitForMultipleObjects(2, waits, FALSE, kWaitMs);
		if (w == WAIT_OBJECT_0)
			break;
		if (w == WAIT_FAILED) {
			PLOG(LOG_ERROR, "WaitForMultipleObjects failed (error %lu)", GetLastError());
			break;
		}
		if (!drain(p, capture.Get(), wfx, silence))
			break;
		const uint64_t now = os_gettime_ns();
		if (now >= p->next_report_ns)
			report(p, now);
	}

	client->Stop();
	PLOG(LOG_INFO, "capture stopped after %.1f s, %llu packets in total", (os_gettime_ns() - p->start_ns) / 1e9,
	     static_cast<unsigned long long>(p->total_packets));
}

DWORD WINAPI capture_thread(LPVOID param)
{
	Probe *p = static_cast<Probe *>(param);
	os_set_thread_name("jeetbot-probe: capture");

	const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	if (FAILED(co))
		PLOG(LOG_ERROR, "CoInitializeEx: hr=0x%08lX", HRU(co));
	DWORD task_index = 0;
	HANDLE avrt = AvSetMmThreadCharacteristicsW(L"Audio", &task_index);

	{
		ComPtr<IAudioClient> client;
		WAVEFORMATEXTENSIBLE wfx = {};
		if (activate(p, client.GetAddressOf(), wfx)) {
			log_format(client.Get(), wfx);
			capture_loop(p, client.Get(), wfx);
		}
	}

	if (avrt)
		AvRevertMmThreadCharacteristics(avrt);
	if (SUCCEEDED(co))
		CoUninitialize();
	return 0;
}

const char *probe_name(void *)
{
	return "Jeetbot: весь звук, кроме OBS";
}

void *probe_create(obs_data_t *, obs_source_t *source)
{
	Probe *p = new Probe();
	p->source = source;
	p->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	p->ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	PLOG(LOG_INFO, "source '%s' created", obs_source_get_name(source));
	p->thread = CreateThread(nullptr, 0, capture_thread, p, 0, nullptr);
	if (!p->thread)
		PLOG(LOG_ERROR, "CreateThread failed (error %lu)", GetLastError());
	return p;
}

void probe_destroy(void *data)
{
	Probe *p = static_cast<Probe *>(data);
	SetEvent(p->stop);
	if (p->thread) {
		WaitForSingleObject(p->thread, INFINITE);
		CloseHandle(p->thread);
	}
	CloseHandle(p->stop);
	CloseHandle(p->ready);
	PLOG(LOG_INFO, "source destroyed");
	delete p;
}

} // namespace

bool obs_module_load(void)
{
	log_windows_version();
	PLOG(LOG_INFO, "OBS %s, pid %lu, module %s", obs_get_version_string(), GetCurrentProcessId(),
	     obs_get_module_binary_path(obs_current_module()));

	obs_source_info info = {};
	info.id = "jeetbot_probe_all_but_obs";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE;
	info.get_name = probe_name;
	info.create = probe_create;
	info.destroy = probe_destroy;
	info.icon_type = OBS_ICON_TYPE_PROCESS_AUDIO_OUTPUT;
	obs_register_source(&info);
	return true;
}
