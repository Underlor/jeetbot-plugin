#include "core/version.hpp"

namespace jbm {

bool obs_version_supported(unsigned packed)
{
	const unsigned min = (unsigned(kMinObsMajor) << 24) | (unsigned(kMinObsMinor) << 16) | unsigned(kMinObsPatch);
	return packed >= min;
}

} // namespace jbm
