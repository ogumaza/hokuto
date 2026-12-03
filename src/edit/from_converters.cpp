// SPDX-License-Identifier: MIT

// A sound of the GBA, the DS or DSE as a new file of the Wii U, through the MIDI file and the SoundFont that a
// converter makes of it (edit/other_console.h).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "agblib/sequence_export/mp2k/soundfont.h"
#include "ntdlib/commands/sequence.h"
#include "ntdlib/sequence_export/linear_pan.h"

#include "edit/ds_files.h"
#include "edit/dse_files.h"
#include "edit/effects.h"
#include "edit/other_console.h"
#include "edit/other_console_parts.h"
#include "edit/replace.h"
#include "format/archive.h"
#include "format/drivers.h"
#include "format/shared.h"
#include "song/driver.h"
#include "song/ds.h"
#include "song/gba.h"
#include "song/midi_export.h"
#include "song/sequence.h"

namespace hokuto::edit
{

namespace
{

using other_console_parts::ConversionFile;
using other_console_parts::CopyParts;
using other_console_parts::DbText;
using other_console_parts::FileOfConversion;
using other_console_parts::Settle;
using other_console_parts::Song;

// The level above which a track takes a copy on the DS: 1 dB past the full level of one channel.
constexpr double kCopiedAbove = 1.1220184543019633;

// The warnings about the tracks of `midi` that play on two DS channels, and those louder than one channel that stay on
// one (MidiSong::copies, MidiSong::clamped and MidiSong::uncopied).
void AddCopyWarnings(const MidiSong& midi, std::vector<std::string>& warnings)
{
    const auto most = [](const auto& tracks)
    {
        double level = 1.0;
        for (const auto& track : tracks)
        {
            level = std::max(level, track.level);
        }

        return level;
    };
    const std::size_t copies = midi.copies.size();
    if (copies > 0)
    {
        std::string warning =
            (copies == 1 ? std::string("1 track is") : std::to_string(copies) + " tracks are") +
            " louder than one DS channel can play. " + (copies == 1 ? "It plays" : "Each plays") +
            " on two channels, through a copy track at a lower priority. When the DS runs out of channels, a new note "
            "first takes the channel of the quietest note that is fading out. After that, the DS drops a copy's notes "
            "before any other, and their track plays up to 6 dB quieter there.";
        if (most(midi.copies) > 2.0)
        {
            warning += " Two channels play the loudest " + std::string(copies == 1 ? "track " : "tracks ") +
                       DbText(20.0 * std::log10(most(midi.copies) / 2.0)) + " dB quieter than the source.";
        }

        warnings.push_back(warning);
    }

    // The loud tracks that stay on one channel, and why.
    const auto one_channel = [&most, &warnings](const std::vector<LoudTrack>& tracks, const std::string& reason)
    {
        if (!tracks.empty())
        {
            const std::size_t count = tracks.size();
            warnings.push_back((count == 1 ? std::string("1 track is") : std::to_string(count) + " tracks are") +
                               " louder than one DS channel can play, and " + reason + ". " +
                               (count == 1 ? "It plays" : "They play") + " up to " +
                               DbText(20.0 * std::log10(most(tracks))) + " dB quieter than the source.");
        }
    };
    one_channel(midi.clamped, midi.clamped.size() == 1 ? "the sequence has no track left for a copy"
                                                       : "the sequence has no track left for their copies");
    one_channel(midi.uncopied, "the conversion for two channels gave other notes");
}

// The second conversion of a song for two DS channels (song::FilesFor::kDsBankTwoChannels), where a track of
// `conversion`, the conversion for one channel, passes kCopiedAbove. Nothing where no track does, or where `convert`
// gives another SoundFont: a copy plays the same bank.
template <class Convert>
std::optional<ntdlib::sequence_export::Conversion> TwoChannelConversion(
    const ntdlib::sequence_export::Conversion& conversion, Convert convert)
{
    if (std::ranges::none_of(conversion.track_levels, [](double level) { return level > kCopiedAbove; }))
    {
        return std::nullopt;
    }

    ntdlib::sequence_export::Conversion two = convert();
    if (two.sf2 != conversion.sf2)
    {
        return std::nullopt;
    }

    return two;
}

// The MIDI file and the SoundFont of `conversion` as a new file of the Wii U (FileOfConversion in
// edit/other_console_parts.h), with the parts of the source sound. `conversion` contains the files that a converter
// made of sequence `sound` of `file`. The MIDI file is imported as a song of NintendoWare's MIDI converter, with its
// subroutines, and the file keeps it as a timeline (SongOfMidi in edit/midi_songs.h). A MIDI file of more than 16
// channels joins the layers that the converter gave a track into that track. The song leaves out the events from the
// loop's end on, such as a second pass of the loop. A note that sounds over the loop's end keeps its length, and sounds
// on after the jump. The song's tempo moves between whole tempos from bar to bar and keeps the MIDI file's time. The
// SoundFont is imported as a bank after a wave archive of its samples (BankOfSoundFont in edit/sound_font_banks.h). Its
// MIDI banks 0 to 127 go in, and control change 0 selects among them, for a source's bank of more than 128 programs.
// Every region of the bank plays `gain` centibels louder than its zone: the cut that the converter gives every zone.
// The sound, the bank and the wave archive take `name` after SEQ_, BANK_ and WARC_. The sound uses Hokuto's settings
// and the sine and cosine pan curve. The pans of the MIDI file follow that law. With `linear_pans`, the MIDI file and
// the SoundFont hold pans for the DS's sound unit. That unit pans linearly. The sound then keeps the default pan curve,
// and the conversion to the DS gives no warning about a curve. The reverb of the song sends to bus A, and the new file
// has no effect there. The warnings name no console but the source console: the file can be converted on to another
// console. With `to_ds`, the file is converted on to the DS. The DS has no buses. The warnings then give no advice
// about bus A, and the warning about whole tempos names the DS. Control change 120 stops the track's channels at once
// (MidiOptions::stops_sounds). The notes that `cuts` names stop at their cuts (MidiOptions::cuts). With `second`, the
// tracks louder than one DS channel plays take copies, and play on two channels (MidiOptions::second_channels). The
// warnings then count the tracks with copies and the loud tracks left on one channel, in place of the converter's
// warning about full scale. A song with copies isn't a timeline: a new layout of the timeline would lose them.
OtherConsoleSong FromConversion(const format::File& file, uint32_t sound,
                                const ntdlib::sequence_export::Conversion& conversion, const std::string& name,
                                double gain, bool to_ds, bool linear_pans,
                                const std::map<MidiNote, uint64_t>* cuts = nullptr,
                                const SecondChannels* second = nullptr)
{
    ConversionFile converted = FileOfConversion(conversion, name, gain, to_ds, linear_pans, cuts, second);
    Song& song = converted.song;
    Settle(song, converted.added, std::nullopt);
    CopyParts(song, file, sound, converted.added, std::nullopt, std::nullopt);
    if (converted.midi.copies.empty())
    {
        if (!song.result.file.timelines)
        {
            song.result.file.timelines.emplace();
        }

        (*song.result.file.timelines)[converted.new_sequence] = converted.midi.hints;
    }

    // What changed on the way.
    std::vector<std::string>& warnings = song.result.warnings;
    for (const std::string& line : song::ConversionReport(conversion))
    {
        if (second == nullptr || !ntdlib::sequence_export::IsFullLevelsWarning(line))
        {
            warnings.push_back(line);
        }
    }

    AddCopyWarnings(converted.midi, warnings);

    warnings.insert(warnings.end(), converted.midi.warnings.begin(), converted.midi.warnings.end());
    warnings.insert(warnings.end(), converted.bank_warnings.begin(), converted.bank_warnings.end());
    const bool reverb = std::ranges::any_of(
        converted.sequence.items, [](const ntdlib::commands::Command& command)
        { return command.kind == ntdlib::commands::Kind::kSend && command.index == 0 && command.value.value != 0; });
    if (reverb && !to_ds)
    {
        warnings.emplace_back(
            "The song sends reverb to bus A, but the new file has no effect on bus A. Add one in FX channel A of the "
            "mixer.");
    }

    return std::move(song.result);
}

// The second file of `conversion` (MidiOptions::second_channels) from `two`, a TwoChannelConversion of it, in
// `second`. Nothing without `two`.
const SecondChannels* SecondOf(const ntdlib::sequence_export::Conversion& conversion,
                               const std::optional<ntdlib::sequence_export::Conversion>& two, SecondChannels& second)
{
    if (!two)
    {
        return nullptr;
    }

    second = {.midi = two->midi, .levels = conversion.track_levels, .above = kCopiedAbove};

    return &second;
}

// The conversion that `convert` makes. Throws std::invalid_argument with the message of a std::runtime_error that the
// converter throws.
template <class Convert>
ntdlib::sequence_export::Conversion ConversionOf(Convert convert)
{
    try
    {
        return convert();
    }
    catch (const std::runtime_error& error)
    {
        throw std::invalid_argument(error.what());
    }
}

// `name` with an underscore in place of each space, for the labels of the new items.
std::string Underscored(std::string name)
{
    std::ranges::replace(name, ' ', '_');

    return name;
}

// The GBA's fall of a note's release, in decibels, below which a take of the note's channel gives the note a cut
// (TakenCuts). The PSG's 16 levels span 23.5 dB.
constexpr double kCutBelowDb = 24.0;

// The cuts of the notes of song `song` of `rom` whose channels later notes take on the GBA, in `midi`, the MIDI file of
// the song's conversion (song::TakenNotesOf, MidiOptions::cuts). On the GBA, the take stops the note's sound, held or
// in its release. On NintendoWare's consoles, a channel stays in use until its release ends. A song whose tracks start
// notes faster than the GBA's channels last then fills the pool of channels. The notes can ask for more channels than
// the Wii U's 96, and later notes get none. A note whose release has fallen less than kCutBelowDb at the take lasts to
// the take, and stops there. Its sound then stays nearer the GBA's than a faster release, which falls 90 dB by the
// take. A note whose release has fallen further keeps its region's release, and its tail rings on below the GBA's last
// level. A cut holds the note at its held level up to the take, above the GBA's fall: five voices cut after a fall of
// 8 dB sum to 2.7 dB over the GBA. A lower threshold has two costs. The release shape: NintendoWare's release falls in
// decibels from the held level, and a note that keeps it rings on past the take, where the GBA's sound stops. The pool
// of channels: each such note holds a channel until its release ends, and a lower threshold gives more of them.
std::map<MidiNote, uint64_t> TakenCuts(const song::GbaRom& rom, int song, std::span<const uint8_t> midi)
{
    std::map<MidiNote, uint64_t> cuts;
    for (const song::TakenNote& note : song::TakenNotesOf(rom, song, midi))
    {
        if (note.fall_db < kCutBelowDb)
        {
            cuts[{note.midi_track, note.tick, note.key}] = note.take;
        }
    }

    return cuts;
}

// Song `song` of `file` as a new file of the Wii U (FromConversion). `file` is a file of the GBA. song::ConvertToMidi
// makes a MIDI file of two passes of the song's loop and a SoundFont of the voices that it plays. In the second pass, a
// note that sounds over the end of the loop gets the length that it has on the GBA. MP2K steps at the GBA's 59.73 Hz,
// and plays its tempos 0.45% slower than they read. The time of the MIDI file follows the time of the GBA. A SoundFont
// player plays the MIDI file and the SoundFont louder than MP2K, by agblib's reference gain of 30.78 cB, or 20.55 cB
// with Camelot's mixer (agblib::sequence_export::mp2k::ReferenceGain). The new bank takes the gain off. With `to_ds`,
// the conversion keeps the driver's levels for the DS's sound unit, which pans linearly (song::FilesFor::kDsBank). The
// MIDI file then gives each note the sum of its sides as its level, and the share of the right side as its pan, and the
// new bank takes no gain. MP2K's sides add up to no more than one channel of the DS plays. For the later consoles, the
// SoundFont gives the zones of each PSG channel's slow releases an exclusive class (`psg_exclusive`), and the bank's
// import makes the classes key groups: a track's next note on the channel ends the note before it, as on the GBA. DS
// regions have no key groups, and the file for the DS takes no classes. A note whose channel a later note takes on the
// GBA stops there (TakenCuts). A track louder than one DS channel plays takes a copy, as in FromDriver, but MP2K's
// sides never pass one channel's full level. Throws std::invalid_argument with a message for the user for a song that
// Hokuto can't send, and the exceptions of the imports. The message for a song that is silent on the GBA follows the
// file's mixing mode for the song on the GBA, whatever engine plays it now. FromConversion takes `to_ds`.
OtherConsoleSong FromGba(const format::File& file, uint32_t sound, bool to_ds)
{
    const std::shared_ptr<const song::GbaRom> rom = song::LoadGbaRom(format::ExportArchive(file));
    const song::Mixing mixing = ModelMixing(format::MixingOf(file, sound));
    const auto convert = [&](song::FilesFor target)
    {
        return ConversionOf(
            [&] { return song::ConvertToMidi(*rom, static_cast<int>(sound), "Hokuto", target, !to_ds, mixing); });
    };
    const ntdlib::sequence_export::Conversion conversion =
        convert(to_ds ? song::FilesFor::kDsBank : song::FilesFor::kBank);
    const std::string name = Underscored(song::GbaSongName(*rom, static_cast<int>(sound)));
    const double gain = to_ds ? 0.0 : -agblib::sequence_export::mp2k::ReferenceGain(rom->info);
    const std::map<MidiNote, uint64_t> cuts = TakenCuts(*rom, static_cast<int>(sound), conversion.midi);
    const std::optional<ntdlib::sequence_export::Conversion> two =
        to_ds ? TwoChannelConversion(conversion, [&] { return convert(song::FilesFor::kDsBankTwoChannels); })
              : std::nullopt;
    SecondChannels second;

    return FromConversion(file, sound, conversion, name, gain, to_ds, to_ds, &cuts, SecondOf(conversion, two, second));
}

// Sequence `sound` of `file` as a new file of the Wii U (FromConversion). `file` is a file of the DS. ntdlib's
// converter of the DS makes a MIDI file of the intro and one pass of the loop, and a SoundFont of the instruments that
// it plays (song::ConvertToMidi). The conversion uses the build of the driver in the cartridge image when the file
// keeps the image, and the sound plays with the profile of its game (song::DsProfileOf). The sequence's name loses its
// prefix SEQ_: the new sound, bank and wave archive take SEQ_, BANK_ and WARC_ before it. Every zone of the SoundFont
// has the cut of a zone panned fully to one side (ntdlib::sequence_export::PanCut), and the new bank removes it. The
// converter stops a part with control change 120 where the driver stops a channel's sound at once, such as where
// another note or a lock takes the channel. The new file stops the track's channels there. Throws std::invalid_argument
// with a message for the user for a sequence that Hokuto can't send, and the exceptions of the imports.
OtherConsoleSong FromDs(const format::File& file, uint32_t sound)
{
    const std::shared_ptr<const song::DsArchive> archive = song::LoadDsArchive(
        format::ExportArchive(file),
        file.native->cartridge ? song::DsBuildOf(*file.native->cartridge->image) : ntdlib::ntr::snd::kDefaultBuild,
        DsGameOfFile(file));
    const ntdlib::sequence_export::Conversion conversion =
        ConversionOf([&] { return song::ConvertToMidi(*archive, sound, {}, "Hokuto"); });
    std::string name = song::DsSoundName(*archive, sound);
    if (name.starts_with("SEQ_") && name.size() > 4)
    {
        name.erase(0, 4);
    }

    return FromConversion(file, sound, conversion, Underscored(std::move(name)), ntdlib::sequence_export::PanCut(),
                          false, false);
}

// Sound `sound` of `file` as a new file of the Wii U (FromConversion). `file` is a file of DSE's files. ntdlib's
// converter of DSE makes a MIDI file of the intro and one pass of the loop, and a SoundFont of the instruments that it
// plays (song::ConvertToMidi). The conversion uses the build of the driver in the cartridge image, and the tick of the
// game, when the file keeps the image. The song starts in its state (edit::DseSetOfFile). Every zone of the SoundFont
// has the cut of a zone panned fully to one side (ntdlib::sequence_export::PanCut), and the new bank removes it. With
// `to_ds`, the conversion keeps the driver's pans for the DS's sound unit. That unit pans linearly, as DSE's voices do.
// The MIDI file and the zones then hold no level of a pan and no cut, and the new bank takes no gain. The DS plays the
// pans and the levels of the source (H-766). The converter stops a part with control change 120 where DSE's voices fall
// silent (ntdlib's dse::VoiceView::volume), and the new file stops the track's channels there (H-769 and H-771). The
// new bank plays no volume LFO, and each zone of the SoundFont plays at the mean power of its volume LFOs (H-770).
// Throws std::invalid_argument with a message for the user for a sound that Hokuto can't send, and the exceptions of
// the imports. FromConversion takes `to_ds`.
OtherConsoleSong FromDse(const format::File& file, uint32_t sound, bool to_ds)
{
    const std::shared_ptr<const song::DseSet> set = DseSetOfFile(file);
    const song::FilesFor target = to_ds ? song::FilesFor::kDsBank : song::FilesFor::kBank;
    const ntdlib::sequence_export::Conversion conversion =
        ConversionOf([&] { return song::ConvertToMidi(*set, sound, "Hokuto", target); });
    const std::string name = Underscored(song::DseSoundName(*set, sound));
    const double gain = to_ds ? 0.0 : ntdlib::sequence_export::PanCut();

    return FromConversion(file, sound, conversion, name, gain, to_ds, to_ds);
}

// Sound `sound` of `file` as a new file of the Wii U (FromConversion). `file` is a file of a ROM with one of the GBA's
// other drivers, such as Konami's driver. song::DriverRom::ConvertToMidi makes a MIDI file of two passes of the song's
// loop and a SoundFont of what the song plays. The samples of the driver are converted as they sound at the rate of its
// mixer, and the MIDI file has none of the echo of the driver. A SoundFont player plays the files louder or quieter
// than the driver by the driver's reference gain (song::DriverRom::ReferenceGain), and the new bank takes it off. With
// `to_ds`, the conversion keeps the driver's levels for the DS's sound unit, which pans linearly
// (song::FilesFor::kDsBank), and the new bank takes no gain. The driver can play both sides of a voice at full scale,
// and one channel of the DS plays both sides together at full scale at most. A track that the conversion for one
// channel plays more than 1 dB past that (kCopiedAbove) takes its events from a conversion for two channels
// (song::FilesFor::kDsBankTwoChannels), and a copy track plays them on a second channel at a lower priority
// (MidiOptions::second_channels). The two channels play the track at the driver's level. A sequence has 16 tracks, and
// a loud track that no copy is left for plays at one channel's full scale. The converter of Nintendo R&D2's driver
// stops a part with control change 120 where the driver stops a channel's sound at once, and the new file stops the
// track's channels there. Throws std::invalid_argument with a message for the user for a song that Hokuto can't send,
// and the exceptions of the imports. FromConversion takes `to_ds`.
OtherConsoleSong FromDriver(const format::File& file, uint32_t sound, bool to_ds)
{
    const std::shared_ptr<const song::DriverRom> rom =
        song::LoadDriverRom(file.native->engine, format::ExportArchive(file));
    const auto convert = [&](song::FilesFor target)
    {
        return ConversionOf([&] { return rom->ConvertToMidi(sound, "Hokuto", target); });
    };
    const ntdlib::sequence_export::Conversion conversion =
        convert(to_ds ? song::FilesFor::kDsBank : song::FilesFor::kBank);
    std::string name = Underscored(rom->SoundName(sound));
    std::erase_if(name, [](char c) { return c == '(' || c == ')'; });
    const double gain = to_ds ? 0.0 : -rom->ReferenceGain();
    const std::optional<ntdlib::sequence_export::Conversion> two =
        to_ds ? TwoChannelConversion(conversion, [&] { return convert(song::FilesFor::kDsBankTwoChannels); })
              : std::nullopt;
    SecondChannels second;

    return FromConversion(file, sound, conversion, name, gain, to_ds, to_ds, nullptr,
                          SecondOf(conversion, two, second));
}

} // namespace

namespace other_console_parts
{

OtherConsoleSong FromConverter(const format::File& file, uint32_t sound, bool to_ds)
{
    return file.native->engine == format::Engine::kGba  ? FromGba(file, sound, to_ds)
           : file.native->driver                        ? FromDriver(file, sound, to_ds)
           : file.native->engine == format::Engine::kDs ? FromDs(file, sound)
                                                        : FromDse(file, sound, to_ds);
}

} // namespace other_console_parts

} // namespace hokuto::edit
