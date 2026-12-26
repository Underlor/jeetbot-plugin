#include "doctest.h"

#include "link/core/backoff.hpp"

#include <algorithm>
#include <limits>

using namespace jbl;

TEST_CASE("backoff_bounds: R90 R95 1, 2, 4, 8, 16, 30 s, each within a fifth")
{
	const int64_t base[] = {1000, 2000, 4000, 8000, 16000, 30000, 30000, 30000};
	for (int failures = 1; failures <= 8; failures++) {
		INFO(failures);
		int64_t lowest = std::numeric_limits<int64_t>::max(), highest = 0;
		for (uint32_t rnd = 0; rnd < 1000; rnd++) {
			const int64_t ms = Backoff::next(failures, rnd);
			lowest = std::min(lowest, ms);
			highest = std::max(highest, ms);
		}
		const int64_t step = base[failures - 1];
		CHECK(lowest == step * 8 / 10);
		CHECK(highest == step * 12 / 10);
		const int64_t ms = Backoff::next(failures, std::numeric_limits<uint32_t>::max());
		CHECK(ms >= step * 8 / 10);
		CHECK(ms <= step * 12 / 10);
	}
	CHECK(Backoff::next(0, 200) == 1000);
	CHECK(Backoff::next(std::numeric_limits<int>::max(), 200) == 30000);
}

TEST_CASE("backoff_bounds: R90 thirty seconds of listening start the count over")
{
	CHECK(Backoff::after_loss(0, 0) == 1);
	CHECK(Backoff::after_loss(4, 29999) == 5);
	CHECK(Backoff::after_loss(4, 30000) == 1);
}

TEST_CASE("host_switches_after_three_transport_failures: R93 to .app and back by the same rule")
{
	Hosts hosts;
	CHECK(hosts.index() == 0);
	CHECK(hosts.api() == "https://apiv2.jeetbot.cc");
	CHECK(hosts.socket() == "wss://wgio.jeetbot.cc");
	CHECK(hosts.link_page("ABCD-EFGH") == "https://jeetbot.cc/oauth/device?user_code=ABCD-EFGH");
	hosts.report(true);
	hosts.report(true);
	CHECK(hosts.index() == 0);
	hosts.report(true);
	CHECK(hosts.index() == 1);
	// linking opens the page on the same name
	CHECK(hosts.api() == "https://apiv2.jeetbot.app");
	CHECK(hosts.socket() == "wss://wgio.jeetbot.app");
	CHECK(hosts.link_page("ABCD-EFGH") == "https://jeetbot.app/oauth/device?user_code=ABCD-EFGH");
	hosts.report(true);
	hosts.report(true);
	CHECK(hosts.index() == 1);
	hosts.report(true);
	CHECK(hosts.index() == 0);
}

TEST_CASE("http_answer_is_not_a_transport_failure: R93 an answer of any kind starts the count over")
{
	Hosts hosts;
	for (int i = 0; i < 10; i++) {
		hosts.report(true);
		CHECK(hosts.index() == 0);
		hosts.report(true);
		CHECK(hosts.index() == 0);
		hosts.report(false);
	}
}

TEST_CASE("R93: the remembered name is used at the next start")
{
	CHECK(Hosts(1).api() == "https://apiv2.jeetbot.app");
	// the dock's links lead to the name in use
	CHECK(Hosts(0).site() == "https://jeetbot.cc");
	CHECK(Hosts(1).site() == "https://jeetbot.app");
	CHECK(Hosts(7).index() == 0);
	CHECK(Hosts(-1).index() == 0);
}
