#include "link/core/store_model.hpp"

#include <algorithm>
#include <array>

namespace jbl {

namespace {

// Major, minor, patch; what follows them ("-rc1") does not count.
std::optional<std::array<long, 3>> version_numbers(std::string_view text)
{
	std::array<long, 3> numbers{};
	size_t i = 0;
	for (size_t part = 0; part < numbers.size(); part++) {
		if (part > 0 && (i >= text.size() || text[i++] != '.'))
			return std::nullopt;
		const size_t first = i;
		for (; i < text.size() && text[i] >= '0' && text[i] <= '9' && numbers[part] < 1000000; i++)
			numbers[part] = numbers[part] * 10 + (text[i] - '0');
		if (i == first)
			return std::nullopt;
	}
	return numbers;
}

} // namespace

std::optional<Link> read_link(const RawLink &raw)
{
	if (raw.v != kStoreVersion || raw.refresh.empty())
		return std::nullopt;
	return Link{raw.refresh, raw.channel_id > 0 ? raw.channel_id : 0, raw.channel_name};
}

Config read_config(const RawConfig &raw)
{
	Config config;
	if (raw.v != kStoreVersion)
		return config;
	if (raw.has_listen)
		config.listen = raw.listen;
	config.host = raw.host == 1 ? 1 : 0;
	config.dock_shown_once = raw.dock_shown_once;
	config.latest_seen = raw.latest_seen;
	for (const SavedMic &mic : raw.mics)
		if (!mic.uuid.empty() && config.mics.size() < kMaxSavedMics)
			config.mics.push_back(mic);
	return config;
}

void remember_mic(std::vector<SavedMic> &mics, const SavedMic &mic)
{
	const SavedMic first = mic; // mic may be an element of mics
	mics.erase(std::remove_if(mics.begin(), mics.end(), [&](const SavedMic &m) { return m.uuid == first.uuid; }),
		   mics.end());
	mics.insert(mics.begin(), first);
	if (mics.size() > kMaxSavedMics)
		mics.resize(kMaxSavedMics);
}

bool newer_version(std::string_view latest, std::string_view current)
{
	const auto there = version_numbers(latest);
	const auto here = version_numbers(current);
	return there && here && *there > *here;
}

} // namespace jbl
