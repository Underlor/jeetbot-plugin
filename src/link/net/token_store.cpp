#include "link/net/token_store.hpp"

#include <obs-data.h>
#include <util/platform.h>

#include <cstdio>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "shared/log.hpp"

namespace jbl {

namespace {

constexpr char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64(const std::string &bytes)
{
	std::string out;
	uint32_t bits = 0;
	int have = 0;
	for (const char c : bytes) {
		bits = (bits << 8) | static_cast<unsigned char>(c);
		for (have += 8; have >= 6; have -= 6)
			out += kBase64[(bits >> (have - 6)) & 63];
	}
	if (have > 0)
		out += kBase64[(bits << (6 - have)) & 63];
	out.append((4 - out.size() % 4) % 4, '=');
	return out;
}

std::optional<std::string> from_base64(const std::string &text)
{
	std::string out;
	uint32_t bits = 0;
	int have = 0;
	for (const char c : text) {
		if (c == '=')
			break;
		const size_t value = std::string_view(kBase64).find(c);
		if (value == std::string_view::npos)
			return std::nullopt;
		bits = (bits << 6) | static_cast<uint32_t>(value);
		have += 6;
		if (have >= 8) {
			have -= 8;
			out += static_cast<char>((bits >> have) & 255);
		}
	}
	return out;
}

std::optional<Link> read_file(const std::string &path)
{
	obs_data_t *data = obs_data_create_from_json_file_safe(path.c_str(), "bak");
	if (!data)
		return std::nullopt;
	obs_data_t *channel = obs_data_get_obj(data, "channel");
	RawLink raw;
	raw.v = obs_data_get_int(data, "v");
	raw.refresh = obs_data_get_string(data, "refresh");
	if (channel) {
		raw.channel_id = obs_data_get_int(channel, "id");
		raw.channel_name = obs_data_get_string(channel, "name");
	}
	obs_data_release(channel);
	obs_data_release(data);

	std::optional<Link> link = read_link(raw);
	if (!link)
		return std::nullopt;
	const std::optional<std::string> sealed = from_base64(link->refresh);
	std::optional<std::string> secret = sealed ? unseal(*sealed) : std::nullopt;
	if (!secret || secret->empty())
		return std::nullopt;
	link->refresh = std::move(*secret);
	return link;
}

std::optional<Link> load(const std::string &path)
{
	const std::string backup = path + ".bak";
	const std::string &first = os_file_exists(path.c_str()) ? path : backup;
	if (!os_file_exists(first.c_str()))
		return std::nullopt;
	// An antivirus may hold the file for a moment, which says nothing about what is in it.
	FILE *file = os_fopen(first.c_str(), "rb");
	if (!file) {
		jb_log(LOG_WARNING, "the saved sign-in is not readable now; it is left for the next start");
		return std::nullopt;
	}
	fclose(file);
	std::optional<Link> link = read_file(path);
	if (link)
		return link;
	// R115: broken, or sealed by another user. Kept aside for whoever wants to know why.
	const std::string bad = path + ".bad";
	os_unlink(bad.c_str());
	os_rename(path.c_str(), bad.c_str());
	os_unlink(backup.c_str());
	jb_log(LOG_WARNING, "the saved sign-in cannot be read; it was renamed to %s", bad.c_str());
	return std::nullopt;
}

bool save(const std::string &path, const Link &link)
{
	const std::optional<std::string> sealed = seal(link.refresh);
	if (!sealed)
		return false;
	os_mkdirs(path.substr(0, path.find_last_of("/\\")).c_str());
#ifndef _WIN32
	// The temporary file the writer below fills and renames keeps the mode it has: only the owner reads it.
	const int fd = open((path + ".tmp").c_str(), O_WRONLY | O_CREAT, 0600);
	if (fd >= 0) {
		fchmod(fd, 0600);
		close(fd);
	}
#endif
	obs_data_t *data = obs_data_create();
	obs_data_t *channel = obs_data_create();
	obs_data_set_int(channel, "id", link.channel_id);
	obs_data_set_string(channel, "name", link.channel_name.c_str());
	obs_data_set_int(data, "v", kStoreVersion);
	obs_data_set_string(data, "refresh", base64(*sealed).c_str());
	obs_data_set_obj(data, "channel", channel);
	const bool ok = obs_data_save_json_safe(data, path.c_str(), "tmp", "bak");
	obs_data_release(channel);
	obs_data_release(data);
	return ok;
}

void erase(const std::string &path)
{
	for (const char *suffix : {"", ".bak", ".tmp"})
		os_unlink((path + suffix).c_str());
}

} // namespace

#ifndef _WIN32
std::optional<std::string> seal(const std::string &secret)
{
	return secret;
}

std::optional<std::string> unseal(const std::string &sealed)
{
	return sealed;
}
#endif

TokenStore token_store(std::string path)
{
	return {[path] { return load(path); }, [path](const Link &link) { return save(path, link); },
		[path] {
			erase(path);
		}};
}

} // namespace jbl
