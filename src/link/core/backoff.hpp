#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace jbl {

inline constexpr int64_t kBackoffResetMs = 30000;

struct Backoff {
	// R90: milliseconds to wait before reconnect number `failures` (1 for the first): 1, 2, 4, 8, 16, then 30 s, each
	// ±20 % by `rnd`.
	static int64_t next(int failures, uint32_t rnd);
	// The count after a loss: a connection that listened for kBackoffResetMs starts over.
	static int after_loss(int failures, int64_t listened_ms);
};

// R93: the service answers on two names. After three transport failures in a row (DNS, TCP, TLS, timeout) the other one
// is used, for the API, the socket and the linking page together; the same rule leads back.
class Hosts {
public:
	static constexpr int kFailuresToSwitch = 3;

	explicit Hosts(int index = 0); // 0 or 1, as the settings keep it

	// false: the server answered, whatever it said.
	void report(bool transport_failure);
	int index() const;
	std::string site() const; // the pages the user opens
	std::string api() const;
	std::string socket() const;
	std::string link_page(std::string_view user_code) const;

private:
	int index_;
	int failures_ = 0;
};

} // namespace jbl
