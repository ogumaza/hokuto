// SPDX-License-Identifier: MIT

// The texts that more than one file of the app layer writes, each at one site. A rewording changes them here.

#pragma once

namespace hokuto::app
{

inline constexpr char kReleaseRateTip[] =
    "Release rate, 0–127. Higher values fade out faster after the key is released.";

inline constexpr char kNoFreeProgramAfter[] = "The bank has no free program after the selected one.";

inline constexpr char kDecayRateTip[] = "Decay rate, 0–127. Higher values decay faster.";

inline constexpr char kDsMixedToMono[] =
    "The WAV file is stereo, but DS waves are mono. The two channels are mixed down.";

inline constexpr char kNewStreamEnds[] =
    "The current stream loops, but the new one doesn't. The sound stops at the end of the stream.";

inline constexpr char kNoGroupForSound[] =
    "No group loads the new sound. If the game loads sound files through groups, it won't load this sound.";

inline constexpr char kNoNamedGroupForBank[] =
    "No named group loads the new bank. None is proposed because no sound uses it yet. ";
inline constexpr char kEmptyBankInfo[] =
    "An empty bank. It opens in the Bank Editor. Drag WAV files onto the program list to add instruments.";

inline constexpr char kNoNamedGroupForSound[] =
    "No named group loads the new sound. If the game loads sound files through named groups, it won't load this "
    "sound. ";

} // namespace hokuto::app
