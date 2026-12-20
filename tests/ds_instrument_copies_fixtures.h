// SPDX-License-Identifier: MIT

// The archives of the tests of the copies of an instrument from one DS bank into another: ds_instrument_copies_test.cpp
// for the edit, and replace_ds_copies_test.cpp for the Replace window. ntdlib's builders make small archives that the
// SDK's tools could have laid out. In MakeArchive, bank 0 plays wave archive 0 from its first slot. Bank 1 plays wave
// archive 1 from its first slot and wave archive 0 from its second. Its program 0 is a key split whose first two runs
// play one wave of wave archive 1 and whose last run plays a wave of wave archive 0. Its program 1 is a square wave,
// and its program 2 a drum set of noise and a wave of wave archive 1. MakeChoiceArchive gives a bank two wave archives.

#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "ntdlib/sdat/files.h"
#include "ntdlib/sdat/formats.h"
#include "ntdlib/sdat/layout.h"
#include "ntdlib/testing/sdat_files.h"

#include "format/archive.h"
#include "format/file.h"
#include "song/ds.h"

namespace
{

namespace format = hokuto::format;
namespace song = hokuto::song;
namespace files = ntdlib::testing::sdat_files;
namespace sdat = ntdlib::sdat;

constexpr uint16_t kNone = 0xFFFF;

// The banks and the wave archives.
constexpr uint32_t kTarget = 0;
constexpr uint32_t kSource = 1;

// A wave of 8-bit PCM that loops over its 16 samples, `step` apart.
inline files::Wave Ramp(uint8_t step)
{
    files::Wave wave{.loop = 1, .loop_length = 4};
    for (uint8_t i = 0; i < 16; i++)
    {
        wave.data.push_back(static_cast<uint8_t>(i * step));
    }

    return wave;
}

// The archive of the comment at the top, with a sequence that plays bank 0.
inline std::vector<uint8_t> MakeArchive()
{
    // Bank 1's key split: keys 0 to 47 and 48 to 95 play wave 1 of wave archive 1, and keys 96 to 127 wave 0 of wave
    // archive 0. Each run has other values.
    files::Instrument split{.type = 17, .split_keys = {47, 95, 127}};
    split.regions = {{.wave = 1, .wave_archive = 0, .root_key = 50, .attack = 120, .pan = 30},
                     {.wave = 1, .wave_archive = 0, .root_key = 70, .release = 100, .pan = 90},
                     {.wave = 0, .wave_archive = 1, .root_key = 100, .decay = 90}};
    const files::Instrument square{.type = 2, .region = {.type = 2, .wave = 3, .root_key = 64}};
    files::Instrument drums{.type = 16, .min_key = 36};
    drums.regions = {{.type = 3, .root_key = 36}, {.wave = 0, .wave_archive = 0, .root_key = 37, .pan = 100}};

    sdat::ArchiveModel model;
    model.sequences = {sdat::SequenceInfo{0, 0, 100, 60, 70, 0, 0, ""}};
    model.banks = {sdat::BankInfo{1, {0, kNone, kNone, kNone}, ""}, sdat::BankInfo{2, {1, 0, kNone, kNone}, ""}};
    model.wave_archives = {sdat::WaveArchiveInfo{3, ""}, sdat::WaveArchiveInfo{4, ""}};
    model.players = {sdat::PlayerInfo{1, 0, 0, 0, ""}};
    const files::Instrument own{.type = 1, .region = {.wave = 0}};
    model.files = {files::Sequence({60, 0x7F, 0x18, 0xFF}), files::Bank({own}), files::Bank({split, square, drums}),
                   files::WaveArchive({Ramp(4)}), files::WaveArchive({Ramp(2), Ramp(8)})};
    sdat::Symbols symbols;
    symbols.names[0] = {"SEQ_ONE"};
    symbols.names[2] = {"BANK_TARGET", "BANK_SOURCE"};
    symbols.names[3] = {"WAVES_TARGET", "WAVES_SOURCE"};
    symbols.names[4] = {"PLAYER_ONE"};
    model.symbols = symbols;

    return sdat::BuildArchive(model);
}

// The second wave archive of MakeChoiceArchive: as the SDK's tools lay it out, with bytes after its last wave, or full
// with 65,536 waves.
enum class SecondWaves
{
    kStandard,
    kOddLayout,
    kFull,
};

// The banks and the wave archives of MakeChoiceArchive.
constexpr uint32_t kChoiceTarget = 0;
constexpr uint32_t kChoiceSource = 1;
constexpr uint32_t kChoiceOther = 2;
constexpr uint32_t kFirstWaves = 0;
constexpr uint32_t kSecondWaves = 1;
constexpr uint32_t kSourceWaves = 2;

// An archive whose target bank names two wave archives. Bank 0 plays WAVES_FIRST from its first slot and WAVES_SECOND
// from its second. WAVES_FIRST contains the waves Ramp(4) and Ramp(2), WAVES_SECOND the wave Ramp(2), and WAVES_SOURCE
// the waves Ramp(2) and Ramp(8). Bank 1 plays WAVES_SOURCE: its program 0 plays Ramp(8), a wave that no wave archive of
// bank 0 contains, and its program 1 plays Ramp(2). Bank 2 also plays WAVES_SECOND. A sequence plays bank 0.
inline std::vector<uint8_t> MakeChoiceArchive(SecondWaves second = SecondWaves::kStandard)
{
    const files::Instrument first_wave{.type = 1, .region = {.wave = 0}};
    std::vector<files::Wave> second_waves = {Ramp(2)};
    if (second == SecondWaves::kFull)
    {
        second_waves.resize(65'536, Ramp(1));
    }
    std::vector<uint8_t> second_file = files::WaveArchive(second_waves);
    if (second == SecondWaves::kOddLayout)
    {
        second_file.insert(second_file.end(), 4, 0x11);
    }

    sdat::ArchiveModel model;
    model.sequences = {sdat::SequenceInfo{0, 0, 100, 60, 70, 0, 0, ""}};
    model.banks = {sdat::BankInfo{1, {0, 1, kNone, kNone}, ""}, sdat::BankInfo{2, {2, kNone, kNone, kNone}, ""},
                   sdat::BankInfo{3, {1, kNone, kNone, kNone}, ""}};
    model.wave_archives = {sdat::WaveArchiveInfo{4, ""}, sdat::WaveArchiveInfo{5, ""}, sdat::WaveArchiveInfo{6, ""}};
    model.players = {sdat::PlayerInfo{1, 0, 0, 0, ""}};
    const files::Instrument ramp_8{.type = 1, .region = {.wave = 1, .root_key = 60}};
    const files::Instrument ramp_2{.type = 1, .region = {.wave = 0, .root_key = 60}};
    model.files = {files::Sequence({60, 0x7F, 0x18, 0xFF}), files::Bank({first_wave}),
                   files::Bank({ramp_8, ramp_2}),           files::Bank({first_wave}),
                   files::WaveArchive({Ramp(4), Ramp(2)}),  second_file,
                   files::WaveArchive({Ramp(2), Ramp(8)})};
    sdat::Symbols symbols;
    symbols.names[0] = {"SEQ_ONE"};
    symbols.names[2] = {"BANK_TARGET", "BANK_SOURCE", "BANK_OTHER"};
    symbols.names[3] = {"WAVES_FIRST", "WAVES_SECOND", "WAVES_SOURCE"};
    symbols.names[4] = {"PLAYER_ONE"};
    model.symbols = symbols;

    return sdat::BuildArchive(model);
}

inline std::shared_ptr<const song::DsArchive> Load(const format::File& file)
{
    return song::LoadDsArchive(format::ExportArchive(file), {});
}

// The bytes of wave `wave` of wave archive `wave_archive`.
inline std::vector<uint8_t> WaveBytesOf(const song::DsArchive& archive, uint32_t wave_archive, uint32_t wave)
{
    const sdat::WaveArchive parsed =
        sdat::WaveArchive::Parse(archive.archive.File(archive.archive.wave_archives[wave_archive]->file_id));

    return sdat::WaveBytes(parsed.waves.at(wave));
}

} // namespace
