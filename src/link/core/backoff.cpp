#include "link/core/backoff.hpp"

#include <algorithm>

namespace jbl {

namespace {

constexpr int64_t kStepsMs[] = {1000, 2000, 4000, 8000, 16000, 30000};
constexpr int kSteps = int(sizeof(kStepsMs) / sizeof(kStepsMs[0]));
constexpr const char *kDomains[] = {"jeetbot.cc", "jeetbot.app"};

} // namespace

int64_t Backoff::next(int failures, uint32_t rnd)
{
	const int step = std::clamp(failures, 1, kSteps) - 1;
	return kStepsMs[step] * int64_t(800 + rnd % 401) / 1000;
}

int Backoff::after_loss(int failures, int64_t listened_ms)
{
	return listened_ms >= kBackoffResetMs ? 1 : failures + 1;
}

Hosts::Hosts(int index) : index_(index == 1 ? 1 : 0) {}

void Hosts::report(bool transport_failure)
{
	failures_ = transport_failure ? failures_ + 1 : 0;
	if (failures_ < kFailuresToSwitch)
		return;
	index_ = 1 - index_;
	failures_ = 0;
}

int Hosts::index() const
{
	return index_;
}

std::string Hosts::site() const
{
	return std::string("https://") + kDomains[index_];
}

std::string Hosts::api() const
{
	return std::string("https://apiv2.") + kDomains[index_];
}

std::string Hosts::socket() const
{
	return std::string("wss://wgio.") + kDomains[index_];
}

std::string Hosts::link_page(std::string_view user_code) const
{
	return site() + "/oauth/device?user_code=" + std::string(user_code);
}

} // namespace jbl
