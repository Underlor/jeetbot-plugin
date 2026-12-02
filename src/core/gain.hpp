#pragma once

#include <string>

namespace jbm {

// The range a stored level can have; kMinDb plays as silence and is shown as -inf.
inline constexpr float kMinDb = -96.0f, kMaxDb = 0.0f;

float db_to_mul(float db);  // NaN or <= kMinDb -> 0; > kMaxDb -> 1
float mul_to_db(float mul); // <= 0 -> -INFINITY
float pos_to_db(float pos); // OBS log fader curve, pos in [0,1]; 0 -> -INFINITY; 1 -> 0
float db_to_pos(float db);  // inverse of pos_to_db; <= kMinDb -> 0
float clamp_db(float db);   // what may be stored: -INFINITY, NaN or < kMinDb -> kMinDb; +INFINITY or > kMaxDb -> kMaxDb
std::string format_db(float db); // "-18.0"; "-inf" at or below kMinDb

} // namespace jbm
