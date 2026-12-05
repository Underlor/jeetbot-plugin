#pragma once

#include <cmath>
#include <vector>

namespace jbm {

// What the self-test found for one input (R58, R59).
enum class InputClass {
	Hears,  // the input records what monitoring plays: a route at or above kLeakGainDb was found
	Clean,  // nothing found, and a route at kLeakGainDb would have been
	Silent, // the input delivered nothing; counts as clean
	Noisy,  // the input was too loud to tell; it stays untested
};

struct InputResult {
	InputClass cls = InputClass::Silent;
	float gain_db = -INFINITY; // least-squares gain of the marker at the peak lag, relative to what was played
	float lag_ms = 0;          // where the peak is
	float ratio_db = 0;        // peak to floor of the matched filter
	float min_detectable_db =
		-INFINITY; // the weakest route this input's background would have let through as found
};

// marker: the samples that were played, at their played level. input: the input's mono samples from the start of
// the marker on, at least the marker and a tail. Both at rate. Lags 0 to kMaxLagSeconds are searched.
InputResult analyse(const std::vector<float> &marker, const std::vector<float> &input, int rate);

} // namespace jbm
