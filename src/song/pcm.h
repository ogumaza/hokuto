// SPDX-License-Identifier: MIT

// The scale between a 16-bit sample and a float sample. The models, the players and the previews share it. 8-bit
// samples as 16-bit samples.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "ntdlib/wave/pcm.h"

namespace hokuto::song
{

// A 16-bit sample as a float, from -1 to just under 1.
constexpr float kSampleScale = 1.0f / 32768.0f;

// A float sample as a 16-bit sample: rounded, and clipped at the limits of 16 bits.
inline int16_t ToPcm16(float sample)
{
    return static_cast<int16_t>(std::clamp(std::lround(sample * 32768.0f), -32768L, 32767L));
}

// Signed 8-bit samples as 16-bit samples, each in the high byte (ntdlib::wave::DecodePcm8).
inline std::vector<int16_t> Pcm16Of(std::span<const int8_t> samples)
{
    const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(samples.data()), samples.size());
    return ntdlib::wave::DecodePcm8(bytes, static_cast<uint32_t>(samples.size()));
}

} // namespace hokuto::song
