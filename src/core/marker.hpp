#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace jbm {

// The routing self-test: the marker it plays and the numbers its analysis decides with (R56, R58, R59).
// Every number of the self-test is here, so that one place changes when the corpus says so.

// The marker: a soft logarithmic chirp with raised-cosine fades.
inline constexpr float kMarkerF0 = 500.0f, kMarkerF1 = 3000.0f; // Hz, before the seed moves them
inline constexpr float kMarkerSeconds = 2.0f;
inline constexpr float kChimeSeconds = 0.5f;       // the ask chime: the same chirp, shorter
inline constexpr float kMarkerFadeSeconds = 0.05f; // raised-cosine fade at each end
inline constexpr float kMarkerSeedSpread = 0.10f;  // the seed moves each sweep end by up to this fraction

// The marker level, as the peak of the chirp in dBFS (its RMS is 3 dB lower).
inline constexpr float kMarkerFloorDb = -45.0f;         // the usual level
inline constexpr float kMarkerAboveBackgroundDb = 7.0f; // raised to the loudest background plus this
inline constexpr float kMarkerCapDb = -30.0f;           // and never above this, whatever the background

// Playing it on Windows: the marker is sent this far ahead of the time it plays at. A monitoring device that runs
// dry plays silence and the rest of the marker later, and a marker broken that way reads several dB low: the WASAPI
// engine pulls whole 10 ms periods, so a feed of one 21 ms chunk at a time runs dry. An output that starts during
// the marker can still get what is queued. Not on Pulse: its monitor holds a stream back until 25 ms are queued, so
// a lead there starts the marker earlier, before where the analysis looks for it.
inline constexpr float kMarkerLeadSeconds = 0.03f;

// The analysis.
inline constexpr int kAnalysisMaxRate = 12000;       // decimated to this rate or below
inline constexpr float kMaxLagSeconds = 1.5f;        // the longest route delay that is looked for
inline constexpr float kPeakExcludeSeconds = 0.005f; // the floor is measured outside this distance from the peak
inline constexpr float kHearsRatioDb = 18.0f;        // peak to floor of a route that is found
inline constexpr float kLeakGainDb = -30.0f; // a route at or above this gain is a leak; below, a negligible bleed
inline constexpr float kSilentDb = -90.0f;   // RMS of an input that delivers nothing

// The samples of a marker with a peak of 1.0 (0 dBFS); the caller scales it to marker_level_db. The seed moves
// both sweep ends, each on its own, by up to kMarkerSeedSpread and sets the start phase, so the same seed gives the
// same samples on every platform. Another seed does not decorrelate a whole chirp; what keeps an earlier run out
// is timing: only the end of its marker can reach the lags searched, and that end does not line up with this one.
std::vector<float> make_marker(uint32_t seed, int rate, float seconds = kMarkerSeconds, float f0 = kMarkerF0,
			       float f1 = kMarkerF1);

// When the marker's samples from index sent on may go out, in seconds after its first one went out: lead_seconds
// before they play.
double marker_send_at(size_t sent, int rate, float lead_seconds);

// The peak level to play the marker at: kMarkerFloorDb, raised to the loudest background (dBFS RMS of each tested
// input over the pre-roll, and of a filtered input's copy without filters over what it sent before the marker) plus
// kMarkerAboveBackgroundDb, never above kMarkerCapDb.
float marker_level_db(const std::vector<float> &backgrounds_db);

} // namespace jbm
