#include "doctest.h"

#include "core/version.hpp"

// R120: what the «JeetBot» module asks before it does anything.
TEST_CASE("refuses_old_obs: the JeetBot module declines an OBS older than 31.1")
{
	CHECK_FALSE(jbm::obs_version_supported((30u << 24) | (2u << 16) | 3u));
	CHECK_FALSE(jbm::obs_version_supported((31u << 24) | (0u << 16) | 4u));
	CHECK(jbm::obs_version_supported((31u << 24) | (1u << 16)));
}
