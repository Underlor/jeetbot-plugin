#include "link/core/source_pick.hpp"

#include <algorithm>
#include <iterator>

namespace jbl {

namespace {

constexpr std::string_view kInputCaptureKinds[] = {"wasapi_input_capture", "asio_input_capture", "pulse_input_capture",
						   "alsa_input_capture"};

} // namespace

bool input_capture_kind(std::string_view kind)
{
	return std::find(std::begin(kInputCaptureKinds), std::end(kInputCaptureKinds), kind) !=
	       std::end(kInputCaptureKinds);
}

Pick pick_source(const std::vector<SavedMic> &saved, const std::vector<SourceInfo> &existing,
		 const std::vector<std::string> &mic_channels)
{
	for (const SavedMic &mic : saved)
		for (const SourceInfo &s : existing)
			if (s.uuid == mic.uuid)
				return {s.uuid, false};
	for (const SavedMic &mic : saved)
		for (const SourceInfo &s : existing)
			if (s.name == mic.name && input_capture_kind(s.kind))
				return {s.uuid, false};

	Pick only;
	for (const SourceInfo &s : existing) {
		const bool channel = std::find(mic_channels.begin(), mic_channels.end(), s.uuid) != mic_channels.end();
		if (!channel && !input_capture_kind(s.kind))
			continue;
		if (!only.uuid.empty())
			return {std::string(), true};
		only.uuid = s.uuid;
	}
	return only;
}

} // namespace jbl
