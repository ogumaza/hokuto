// SPDX-License-Identifier: MIT

// A GBA cart whose song is silent on the GBA and plays very quietly in enhanced mixing, and the messages that refuse a
// song that makes no sound (song::EmptyConversion). The tests of the GBA's songs and of Another Console share them.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "agblib/testing/mp2k_cart.h"

#include "cart_bytes.h"

namespace hokuto::testing
{

// A cart of two songs of one note on a saw wave, at velocity 127. Song 0's note plays at volume 2, and its channel at a
// volume of 1 on each side. MP2K's mixer plays (1 × level) >> 8 on each side, 0 at every level up to 255. Enhanced
// mixing doesn't round the product, and plays the note very quietly. Song 1's note plays at volume 0, silent in both
// modes.
inline std::vector<uint8_t> QuietGbaCart()
{
    namespace mp2k_cart = agblib::testing::mp2k_cart;
    using enum agblib::mp2k::Command;

    mp2k_cart::Cart cart;
    const uint32_t voices = cart.VoiceGroup({{0, mp2k_cart::Cart::Voice(0, cart.Wave(mp2k_cart::Saw(), 13379, 0))}});
    for (const uint8_t volume : {uint8_t{2}, uint8_t{0}})
    {
        mp2k_cart::Track track;
        track.Cmd(kCmdTempo, 75).Cmd(kCmdVoice, 0).Cmd(kCmdVol, volume).Note(48, 60, 127).Wait(48).Fine();
        cart.Song({track}, voices);
    }

    return RomBytes(cart.ToRom());
}

// The message that refuses song `name`, silent on the GBA, where enhanced mixing plays it very quietly.
inline std::string QuietRefusal(const std::string& name)
{
    return name +
           " is silent on the GBA. Enhanced mixing plays its notes very quietly, but the conversion follows the "
           "GBA and would be empty.";
}

// The message that refuses song `name`, which makes no sound in either mixing mode.
inline std::string SilentRefusal(const std::string& name)
{
    return name +
           " makes no sound. It has no notes, or all its notes play at a level of 0. The MIDI file would be empty.";
}

} // namespace hokuto::testing
