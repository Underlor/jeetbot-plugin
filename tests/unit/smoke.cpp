#include "doctest.h"

#include "core/version.hpp"

TEST_CASE("the oldest supported OBS version loads, an older one does not")
{
	CHECK(jbm::obs_version_supported((31u << 24) | (1u << 16)));
	CHECK(jbm::obs_version_supported((33u << 24) | (0u << 16) | 3u));
	CHECK_FALSE(jbm::obs_version_supported((31u << 24) | (0u << 16) | 9u));
	CHECK_FALSE(jbm::obs_version_supported((30u << 24) | (2u << 16) | 3u));
}
