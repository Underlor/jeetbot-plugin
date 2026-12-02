#include "core/settings.hpp"

#include "core/gain.hpp"

#include <cmath>

namespace jbm {

SourceSettings normalize(const RawSettings &raw)
{
	SourceSettings s;
	if (!raw.present)
		return s;
	if (raw.mode == "own")
		s.mode = Mode::Own;
	s.muted = raw.muted;
	s.has_db = raw.has_db;
	if (raw.has_db) {
		// clamp as a double first: a huge value must not overflow the float conversion
		const double d = std::isnan(raw.db) ? double(kMinDb) : raw.db;
		s.db = clamp_db(float(d < double(kMinDb) ? double(kMinDb) : (d > double(kMaxDb) ? double(kMaxDb) : d)));
	}
	return s;
}

const char *mode_name(Mode m)
{
	return m == Mode::Own ? "own" : "off";
}

} // namespace jbm
