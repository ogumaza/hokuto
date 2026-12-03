// SPDX-License-Identifier: MIT

// Comparisons of measured values with a tolerance, and the peak of a render. The tests of the synths, the imports, the
// songs and the measurements share them.

#pragma once

#include <algorithm>
#include <cmath>
#include <span>

namespace hokuto::testing
{

// Whether `value` is within `tolerance` of `expected`.
inline bool Near(double value, double expected, double tolerance)
{
    return std::abs(value - expected) <= tolerance;
}

// The largest sample of `samples`, positive or negative.
inline float Peak(std::span<const float> samples)
{
    float peak = 0.0f;
    for (const float sample : samples)
    {
        peak = std::max(peak, std::abs(sample));
    }

    return peak;
}

} // namespace hokuto::testing
