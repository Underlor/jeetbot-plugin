#pragma once

namespace jbm {

// Oldest OBS release the plugin loads on.
inline constexpr int kMinObsMajor = 31, kMinObsMinor = 1, kMinObsPatch = 0;

// True when the packed OBS version (major << 24 | minor << 16 | patch) is at least the oldest supported one.
bool obs_version_supported(unsigned packed);

} // namespace jbm
