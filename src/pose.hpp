#pragma once
#include <algorithm>

// Helpers for AX-12A positions.
// The servo reports 0..1023 over a 300 degree range, 512 is the center.
namespace pose {

constexpr int   kCenter   = 512;
constexpr int   kMaxUnits = 1023;
constexpr float kRangeDeg = 300.0f;

// Degrees relative to the center position (-150 .. +150).
inline float units_to_centered_deg(int units) {
    return (units - kCenter) * kRangeDeg / kMaxUnits;
}

// Degrees from the servo's mechanical zero (0 .. 300). Used by the live plot.
inline float units_to_abs_deg(int units) {
    return units * kRangeDeg / kMaxUnits;
}

// Keep a margin (in degrees) from both mechanical end stops.
inline int clamp_units(int units, int margin_deg) {
    int margin = static_cast<int>(margin_deg * kMaxUnits / kRangeDeg + 0.5f);
    return std::clamp(units, margin, kMaxUnits - margin);
}

}  // namespace pose
