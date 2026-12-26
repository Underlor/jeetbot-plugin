// R115: the sign-in is encrypted by Windows for this user of this computer, so a copied file is worth nothing.

#include "link/net/token_store.hpp"

#include <windows.h>
#include <wincrypt.h>

namespace jbl {

namespace {

// Keeps another program that runs as this user from opening the file by accident; it is no secret.
constexpr char ENTROPY[] = "jeetbot-link sign-in";

DATA_BLOB blob(const char *data, size_t size)
{
	return {static_cast<DWORD>(size), reinterpret_cast<BYTE *>(const_cast<char *>(data))};
}

// The result of a call, which Windows allocated.
std::string take(DATA_BLOB &out)
{
	std::string text(reinterpret_cast<const char *>(out.pbData), out.cbData);
	LocalFree(out.pbData);
	return text;
}

} // namespace

std::optional<std::string> seal(const std::string &secret)
{
	DATA_BLOB in = blob(secret.data(), secret.size());
	DATA_BLOB entropy = blob(ENTROPY, sizeof(ENTROPY) - 1);
	DATA_BLOB out{};
	if (!CryptProtectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
		return std::nullopt;
	return take(out);
}

std::optional<std::string> unseal(const std::string &sealed)
{
	DATA_BLOB in = blob(sealed.data(), sealed.size());
	DATA_BLOB entropy = blob(ENTROPY, sizeof(ENTROPY) - 1);
	DATA_BLOB out{};
	if (!CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
		return std::nullopt;
	return take(out);
}

} // namespace jbl
