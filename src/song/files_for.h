// SPDX-License-Identifier: MIT

// What plays the files of a conversion to MIDI with SoundFont 2 (song/midi_export.h and song/driver.h).

#pragma once

#include <string>

#include "agblib/sequence_export/agb/settings.h"

namespace hokuto::song
{

// What plays the files of a conversion. Each converter's ConvertToMidi says what it changes for each.
enum class FilesFor
{
    // SoundFont and SFZ players.
    kPlayers,
    // A bank of the 3DS, the Wii U, the Switch or the Wii made from the SoundFont.
    kBank,
    // A bank of the DS made from the SoundFont. The DS's sound unit pans linearly.
    kDsBank,
    // The same, where two DS channels play each voice together (edit::FromConverter's copies of tracks).
    kDsBankTwoChannels,
};

// The settings of a converter of the GBA's drivers for `target`, with `program` as the program that made the files.
// For a bank of the DS, the MIDI file and the SoundFont keep the driver's levels for a mixer that pans linearly, and
// the conversion has no SFZ files (agblib::sequence_export::agb::ConvertSettings::linear_pans). For two channels, the
// MIDI file's levels count against the full level of two channels (ConvertSettings::linear_channels). The other
// settings keep their defaults.
inline agblib::sequence_export::agb::ConvertSettings AgbSettingsFor(const std::string& program, FilesFor target)
{
    agblib::sequence_export::agb::ConvertSettings settings;
    settings.program = program;
    settings.linear_pans = target == FilesFor::kDsBank || target == FilesFor::kDsBankTwoChannels;
    settings.linear_channels = target == FilesFor::kDsBankTwoChannels ? 2 : 1;

    return settings;
}

} // namespace hokuto::song
