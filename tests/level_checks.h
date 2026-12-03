// SPDX-License-Identifier: MIT

// The checks of levels that the tests of the conversions share: the gain of one render against another, and the levels
// of a sound of a ROM with one of the GBA's other drivers in its MIDI file and in Another Console's files, with the
// check of those levels (CheckLevels).

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <span>
#include <stdexcept>
#include <vector>

#include "ntdlib/sar/formats.h"
#include "ntdlib/sequence_export/convert.h"
#include "xsflib/testing/check.h"

#include "edit/other_console.h"
#include "file_renders.h"
#include "format/archive.h"
#include "format/drivers.h"
#include "format/file.h"
#include "song/audibility.h"
#include "song/driver.h"
#include "song/dry_render.h"
#include "song/ds.h"
#include "song/files_for.h"
#include "song/played.h"
#include "song/sequence.h"
#include "synth/sf2_synth.h"

namespace hokuto::testing
{

// One cycle of a sine of `points` signed 8-bit points at `amplitude`, for the held notes of the tests' carts.
inline std::vector<int8_t> Sine(int amplitude, int points)
{
    std::vector<int8_t> sine;
    for (int i = 0; i < points; i++)
    {
        sine.push_back(static_cast<int8_t>(
            std::lround(amplitude * std::sin(2 * std::numbers::pi * static_cast<double>(i) / points))));
    }

    return sine;
}

// The bytes of Sine(amplitude, points).
inline std::vector<uint8_t> SineBytes(int amplitude, int points)
{
    std::vector<uint8_t> bytes;
    for (const int8_t point : Sine(amplitude, points))
    {
        bytes.push_back(static_cast<uint8_t>(point));
    }

    return bytes;
}

// The comparison of `render` with `reference`, both brought to the higher rate of the two (song::CompareLevels).
inline song::LevelComparison CompareAgainst(const song::DryRender& reference, const song::DryRender& render)
{
    const int rate = std::max(reference.rate, render.rate);
    const song::DryRender from = song::AtRate(reference, rate);
    const song::DryRender to = song::AtRate(render, rate);
    const std::size_t size = std::min(from.samples.size(), to.samples.size());

    return song::CompareLevels(std::span(from.samples).first(size), std::span(to.samples).first(size), rate);
}

// The gain in dB of `render` against `reference` (CompareAgainst).
inline double GainAgainst(const song::DryRender& reference, const song::DryRender& render)
{
    return CompareAgainst(reference, render).gain_db;
}

// The levels of sound `sound` of a ROM with one of the GBA's other drivers, in dB against the driver: the dry render of
// the ROM, which runs the driver's ArchivePlayer through Hokuto's player (song::DryOf).
struct DriverLevels
{
    double reference = 0.0; // the driver's reference gain (song::DriverRom::ReferenceGain), in dB
    double files = 0.0;     // the default MIDI file and SoundFont in Hokuto's SoundFont 2 renderer
    double later = 0.0;     // Another Console's new file of the Switch, on the Switch's model
    double ds = 0.0;        // Another Console's new file of the DS, on the DS's model
};

// The DriverLevels of sound `sound` of the ROM `bytes`, over its first `seconds`. Throws std::invalid_argument when the
// ROM holds none of the other drivers.
inline DriverLevels LevelsOf(std::span<const uint8_t> bytes, uint32_t sound, double seconds)
{
    const format::Driver* driver = format::DriverOfRom(bytes);
    if (driver == nullptr)
    {
        throw std::invalid_argument("The ROM holds none of the other drivers.");
    }

    const format::File file = driver->Import(bytes);
    const std::shared_ptr<const song::DriverRom> rom =
        song::LoadDriverRom(file.native->engine, std::vector<uint8_t>(bytes.begin(), bytes.end()));
    const std::atomic<bool> cancel = false;

    // The driver, and the default files in Hokuto's renderer.
    const auto sequence = std::make_shared<const song::Sequence>(rom->ReadSequence(sound));
    const song::DryRender gba = song::DryOf(song::Played(rom), sequence).render(seconds, cancel);
    const ntdlib::sequence_export::Conversion conversion = rom->ConvertToMidi(sound, "Hokuto");
    const synth::StereoRender files = synth::RenderSoundFont(conversion.midi, conversion.sf2, 48000, seconds);

    // Another Console's files of the Switch and the DS.
    const format::File later = edit::ForOtherConsole(file, sound, ntdlib::sar::Flavor::kNx).file;
    const std::shared_ptr<const ntdlib::sar::SoundArchive> later_archive = ArchiveOf(later);
    const auto later_sequence = std::make_shared<const song::Sequence>(song::ReadSequence(*later_archive, 0));
    const format::File ds = edit::ForDs(file, sound).file;
    const std::shared_ptr<const song::DsArchive> ds_archive = song::LoadDsArchive(format::ExportArchive(ds));
    const auto ds_sequence = std::make_shared<const song::Sequence>(song::ReadSequence(*ds_archive, 0));

    return {
        .reference = rom->ReferenceGain() / 10,
        .files = GainAgainst(gba, {.rate = files.rate, .samples = files.samples}),
        .later = GainAgainst(gba, song::DryOf(song::Played(later_archive), later_sequence).render(seconds, cancel)),
        .ds = GainAgainst(gba, song::DryOf(song::Played(ds_archive), ds_sequence).render(seconds, cancel)),
    };
}

// Checks the levels of sound `sound` of the ROM `bytes`, a held note, over its first 1.5 s. The converter writes side
// levels of 128 for a sample at full scale. In Hokuto's renderer, the default files have to lie within 0.15 dB of the
// driver's reference gain. Another Console's new file of the Switch takes the gain off, and has to lie within 0.25 dB
// of the driver on the Switch's model. The new file of the DS keeps the driver's levels for its linear pans. The
// driver plays both sides of the note at full scale, and one DS channel plays both sides together at full scale at
// most (GBATEK, "DS Sound Channels"). The note's track takes a copy on a second channel, and the file has to lie within
// 0.5 dB of the driver on the DS's model.
inline void CheckLevels(std::span<const uint8_t> bytes, uint32_t sound)
{
    const DriverLevels levels = LevelsOf(bytes, sound, 1.5);

    XSFLIB_CHECK(std::abs(levels.files - levels.reference) < 0.15);
    XSFLIB_CHECK(std::abs(levels.later) < 0.25);
    XSFLIB_CHECK(std::abs(levels.ds) < 0.5);
}

} // namespace hokuto::testing
