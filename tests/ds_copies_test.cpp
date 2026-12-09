// SPDX-License-Identifier: MIT

// Tests the copies of tracks that Another Console gives a song of the GBA's other drivers on the DS. A track that the
// driver plays louder than one DS channel can play takes a copy: a track that opens at a lower priority and a jump to
// the track's first command, and plays its commands on a second channel. The DS's reader folds each copy into its track
// (song::DsTrackCopies), and the edits of the track reach the copy.
//
// agblib's test cartridge of Rare's driver (agblib/testing/rare_cart.h) contains no game data. Rare's mixer plays a
// note on both sides at the product of its velocity, its channel's volume and the game's music volume, out of 128. At
// velocity v, volume 127 and the full music volume, each side plays at v / 127 of full scale. One DS channel plays both
// sides together at full scale at most (GBATEK, "DS Sound Channels": the left side at (128 - pan) / 128 of the volume
// and the right at pan / 128), so the note's level on one channel is 2 v / 127. A note above 10^(1/20), 1 dB past one
// channel's full scale, takes a copy: velocity 72 and up. Velocity 50 plays at 0.79 and fits one channel. The expected
// tracks, priorities and counts follow from those levels and from the rules of MidiOptions::second_channels: copies go
// to the loudest tracks first, take the tracks after the song's, and take priority 63.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "agblib/testing/rare_cart.h"
#include "ntdlib/commands/sequence.h"
#include "ntdlib/commands/units.h"
#include "seqlib/midi/builder.h"
#include "xsflib/testing/check.h"

#include "driver_test_support.h"
#include "ds_places.h"
#include "edit/bytecode.h"
#include "edit/commands.h"
#include "edit/ds_new_items.h"
#include "edit/ds_tables.h"
#include "edit/midi_songs.h"
#include "edit/mix.h"
#include "edit/notes.h"
#include "edit/other_console.h"
#include "edit/replace.h"
#include "edit/tracks.h"
#include "format/archive.h"
#include "format/drivers.h"
#include "format/file.h"
#include "format/text.h"
#include "level_checks.h"
#include "song/audibility.h"
#include "song/driver.h"
#include "song/dry_render.h"
#include "song/ds.h"
#include "song/mixdown.h"
#include "song/mixdown_files.h"
#include "song/played.h"
#include "song/sequence.h"
#include "song/sequence_model.h"
#include "test_math.h"
#include "warning_checks.h"

namespace
{

namespace format = hokuto::format;
namespace song = hokuto::song;
namespace edit = hokuto::edit;
namespace cart = agblib::testing::rare_cart;
namespace midi = seqlib::midi;
using hokuto::testing::DsPlacesOf;
using hokuto::testing::Peak;
using hokuto::testing::Warns;
using ntdlib::commands::Command;
using ntdlib::commands::Kind;
using ntdlib::commands::kOne;
using ntdlib::commands::Sequence;

// A cart of Rare's driver with one tune: track t plays on channel t, program 0 on a sine at volume 127, and holds
// `keys` notes from key 60 up, two semitones apart, at `velocities[t]` for 1,920 ticks.
std::vector<uint8_t> HeldCart(const std::vector<int>& velocities, int keys = 1)
{
    cart::Cart image(agblib::rare::Format::kChannelByte);
    const uint32_t sample = image.Sample(hokuto::testing::Sine(100, 64), 64);
    const std::pair<uint32_t, uint32_t> bank = image.Bank({{0, sample}});
    std::vector<std::vector<uint8_t>> tracks;
    for (std::size_t t = 0; t < velocities.size(); t++)
    {
        const auto channel = static_cast<int>(t);
        cart::Track track(agblib::rare::Format::kChannelByte);
        if (t == 0)
        {
            track.Tempo(500000);
        }

        track.Program(channel, 0).Control(channel, 7, 127);
        for (int k = 0; k < keys; k++)
        {
            track.On(channel, 60 + 2 * k, velocities[t]);
        }

        track.Wait(1920);
        for (int k = 0; k < keys; k++)
        {
            track.Off(channel, 60 + 2 * k);
        }

        tracks.push_back(track.End());
    }

    image.Tune(tracks, bank);

    return hokuto::testing::RomBytes(image.ToRom());
}

// Another Console's new file of the DS for tune 0 of `bytes`.
edit::OtherConsoleSong OnDs(const std::vector<uint8_t>& bytes)
{
    return edit::ForDs(format::DriverOfRom(bytes)->Import(bytes), 0);
}

// The sequence of sound 0 of the DS file `file`.
uint32_t SequenceIndex(const format::File& file)
{
    return *format::DsSoundSequences(file, format::ExportArchive(file)).at(0);
}

const Sequence& CommandsOf(const format::File& file)
{
    return *file.sequences.at(SequenceIndex(file));
}

// What the arrangement reads of sound 0 of the DS file `file`.
song::Sequence ReadOf(const format::File& file)
{
    return song::ReadSequence(*song::LoadDsArchive(format::ExportArchive(file)), 0);
}

// The tracks that the allocation at the start of `commands` allocates, a bit each.
uint32_t Allocated(const Sequence& commands)
{
    const bool allocates = !commands.items.empty() && commands.items[0].kind == Kind::kAllocateTracks;
    XSFLIB_CHECK(allocates);

    return allocates ? static_cast<uint32_t>(commands.items[0].value.value / kOne) : 1;
}

// The peak of the first 1.5 s of sound 0 of the DS file `file` on the DS's model.
double PeakOf(const format::File& file)
{
    const std::shared_ptr<const song::DsArchive> archive = song::LoadDsArchive(format::ExportArchive(file));
    const auto sequence = std::make_shared<const song::Sequence>(song::ReadSequence(*archive, 0));
    const std::atomic<bool> cancel = false;
    const song::DryRender render = song::DryOf(song::Played(archive), sequence).render(1.5, cancel);

    return Peak(render.samples);
}

// Sound 0 of the DS file `file`, read as `sequence`, on the DS's model, with `mix`: one pass and half a second of tail.
song::DryRender MixdownOf(const format::File& file, const std::shared_ptr<const song::Sequence>& sequence,
                          const song::MixdownMix& mix = {})
{
    const std::shared_ptr<const song::DsArchive> archive = song::LoadDsArchive(format::ExportArchive(file));
    const auto model = std::make_shared<song::SequenceModel>(song::Played(archive), sequence);
    song::Mixdown mixdown = song::RenderMixdown(model, song::SongRange(*sequence, 1, 0.0, 0.5), mix);

    return {mixdown.sample_rate, std::move(mixdown.samples)};
}

// The samples of MixdownOf.
std::vector<float> RenderOf(const format::File& file, const std::shared_ptr<const song::Sequence>& sequence,
                            const song::MixdownMix& mix = {})
{
    return MixdownOf(file, sequence, mix).samples;
}

// The peak of track `track` of sound 0 of the DS file `file` alone, with its copies.
double TrackPeakOf(const format::File& file, int track)
{
    const auto sequence = std::make_shared<const song::Sequence>(ReadOf(file));

    return Peak(RenderOf(file, sequence, song::StemMix(*sequence, track)));
}

// A held note at full scale on both sides plays at 2.0 of one channel's full level. Its track takes a copy at priority
// 63: track 1 opens at the priority and a jump to track 0's first command, and the allocation takes track 1. The
// arrangement shows track 0 alone, with the copy's bit. The new file plays within 0.5 dB of the driver's ArchivePlayer,
// where one channel would play 6.02 dB under it (CheckLevels).
void TestCopy()
{
    const std::vector<uint8_t> bytes = HeldCart({127});
    const edit::OtherConsoleSong sent = OnDs(bytes);
    const Sequence& commands = CommandsOf(sent.file);

    const std::vector<song::DsTrackCopy> copies = song::DsTrackCopies(commands, 0);
    const song::Sequence read = ReadOf(sent.file);

    SEQLIB_REQUIRE(copies.size() == 1);
    XSFLIB_CHECK(copies[0].copy == 1 && copies[0].original == 0);
    XSFLIB_CHECK(commands.items.at(copies[0].priority).kind == Kind::kPriority);
    XSFLIB_CHECK(commands.items.at(copies[0].priority).value.value == 63 * kOne);
    XSFLIB_CHECK(commands.items.at(copies[0].jump).target == song::DsOpeningOf(commands, 0).first);
    XSFLIB_CHECK(Allocated(commands) == 0b11);
    SEQLIB_REQUIRE(read.tracks.size() == 1);
    XSFLIB_CHECK(read.tracks[0].number == 0 && read.tracks[0].copies == 0b10);
    XSFLIB_CHECK(Warns(sent.warnings, "1 track is louder than one DS channel can play. It plays on two channels"));
    XSFLIB_CHECK(std::abs(hokuto::testing::LevelsOf(bytes, 0, 1.5).ds) < 0.5);
}

// A note at velocity 50 plays at 0.79 of one channel's full level. It fits one channel, and takes no copy. The new
// file plays within 0.5 dB of the driver.
void TestNoCopy()
{
    const std::vector<uint8_t> bytes = HeldCart({50});
    const edit::OtherConsoleSong sent = OnDs(bytes);
    const Sequence& commands = CommandsOf(sent.file);

    const song::Sequence read = ReadOf(sent.file);

    XSFLIB_CHECK(song::DsTrackCopies(commands, 0).empty());
    XSFLIB_CHECK(std::ranges::none_of(commands.items, [](const Command& c) { return c.kind == Kind::kPriority; }));
    SEQLIB_REQUIRE(read.tracks.size() == 1);
    XSFLIB_CHECK(read.tracks[0].copies == 0);
    XSFLIB_CHECK(!Warns(sent.warnings, "louder than one DS channel"));
    XSFLIB_CHECK(std::abs(hokuto::testing::LevelsOf(bytes, 0, 1.5).ds) < 0.5);
}

// Twelve loud tracks leave room for four copies among the DS's 16 tracks. The four loudest take them, at priority 63
// and on tracks 12 to 15. The other eight stay on one channel, and a warning counts them.
void TestSixteenTracks()
{
    std::vector<int> velocities;
    for (int t = 0; t < 12; t++)
    {
        velocities.push_back(t < 4 ? 127 - t : 100 - t);
    }

    const edit::OtherConsoleSong sent = OnDs(HeldCart(velocities));
    const Sequence& commands = CommandsOf(sent.file);
    const std::vector<song::DsTrackCopy> copies = song::DsTrackCopies(commands, 0);

    SEQLIB_REQUIRE(copies.size() == 4);
    for (int c = 0; c < 4; c++)
    {
        const song::DsTrackCopy& copy = copies[static_cast<std::size_t>(c)];
        XSFLIB_CHECK(copy.copy == 12 + c && copy.original == c);
        XSFLIB_CHECK(commands.items.at(copy.priority).value.value == 63 * kOne);
    }

    XSFLIB_CHECK(Allocated(commands) == 0xFFFF);
    XSFLIB_CHECK(ReadOf(sent.file).tracks.size() == 12);
    XSFLIB_CHECK(Warns(sent.warnings, "4 tracks are louder than one DS channel can play. Each plays on two channels"));
    XSFLIB_CHECK(Warns(sent.warnings,
                       "8 tracks are louder than one DS channel can play, and the sequence has no track "
                       "left for their copies."));
}

// Six loud tracks of two notes each give 12 notes and 12 notes of copies: more than the DS's 16 channels. Each track
// starts as many of its notes as in the file without the copies: the DS drops a copy's notes before any other. A copy
// that the allocation leaves out is no copy. The copies at priority 63 take no channel from the tracks at 64: with the
// copies muted, no window of 50 ms plays more than 0.1 dB lower than the file without the copies. The copies of tracks
// 0 and 1 take the last four channels: each key's six notes, all in phase, become eight. The mix then plays
// 20 log10(8 / 6), about 2.5 dB, louder (the audibility method's gain), and the check asks for more than 1 dB.
void TestChannelsRunOut()
{
    const edit::OtherConsoleSong sent = OnDs(HeldCart({127, 127, 127, 127, 127, 127}, 2));
    const auto read = std::make_shared<const song::Sequence>(ReadOf(sent.file));
    const song::Sequence& with = *read;
    format::File without = sent.file;
    const std::vector<std::optional<edit::SoundPlace>> places = DsPlacesOf(without);
    for (const song::DsTrackCopy& copy : song::DsTrackCopies(CommandsOf(sent.file), 0))
    {
        without = edit::RemoveTrack(without, places, 0, copy.copy);
    }

    const auto alone_read = std::make_shared<const song::Sequence>(ReadOf(without));
    const song::Sequence& alone = *alone_read;

    uint32_t copies = 0;
    for (const song::Track& track : with.tracks)
    {
        copies |= track.copies;
    }

    // The DS clips the sum of 16 such channels at the sound's volume of 127. The renders take a volume of 12.
    const auto quiet = [](const format::File& file)
    {
        const std::shared_ptr<const song::DsArchive> archive = song::LoadDsArchive(format::ExportArchive(file));
        edit::DsSoundValues values = edit::DsSoundValuesOf(*archive, 0);
        values.volume = 12;

        return edit::WithDsSoundValues(file, *archive, 0, values);
    };
    const song::DryRender whole = MixdownOf(quiet(sent.file), read);
    const song::DryRender muted = MixdownOf(quiet(sent.file), read, {.mutes = copies});
    const song::DryRender plain = MixdownOf(quiet(without), alone_read);
    const std::vector<song::WindowDifference> differences =
        song::CountedDifferences(plain.samples, muted.samples, plain.rate);

    SEQLIB_REQUIRE(with.tracks.size() == 6 && alone.tracks.size() == 6);
    for (std::size_t t = 0; t < 6; t++)
    {
        XSFLIB_CHECK(with.tracks[t].copies != 0 && alone.tracks[t].copies == 0);
        XSFLIB_CHECK(with.tracks[t].notes.size() == alone.tracks[t].notes.size());
        XSFLIB_CHECK(with.tracks[t].unstarted.size() == alone.tracks[t].unstarted.size());
    }
    XSFLIB_CHECK(!differences.empty());
    XSFLIB_CHECK(std::ranges::none_of(differences, [](const song::WindowDifference& d) { return d.db < -0.1; }));
    XSFLIB_CHECK(hokuto::testing::GainAgainst(plain, whole) > 1.0);
}

// The copies stay copies where Hokuto reads the file again: in the archive that the file exports, imported as a new
// file, and in both forms of the .hok file.
void TestFold()
{
    const edit::OtherConsoleSong sent = OnDs(HeldCart({127, 50}));

    const format::File imported = format::ImportDsArchive(format::ExportArchive(sent.file));
    const format::File binary = format::Read(format::Write(sent.file));
    const format::File text = format::ReadText(format::WriteText(sent.file));

    for (const format::File* file : {&sent.file, &imported, &binary, &text})
    {
        const song::Sequence read = ReadOf(*file);
        SEQLIB_REQUIRE(read.tracks.size() == 2);
        XSFLIB_CHECK(read.tracks[0].copies == 0b100 && read.tracks[1].copies == 0);
    }
}

// The edits of a track reach its copy. A volume of 0 for the track silences the copy too: they share the track's
// commands. A command at the opening of a track goes where the copy's jump leads. Track 0's goes after the track
// starts, where the jump leads, and track 1's at its first command, where both the start and the jump lead. A removal
// of the track removes its copy from the allocation.
void TestEditsReachCopies()
{
    const edit::OtherConsoleSong sent = OnDs(HeldCart({127, 127}));
    const uint32_t sequence = SequenceIndex(sent.file);
    const song::Sequence read = ReadOf(sent.file);
    SEQLIB_REQUIRE(read.tracks.size() == 2 && read.tracks[0].copies == 0b100 && read.tracks[1].copies == 0b1000);

    // A volume of 0 for both tracks.
    format::File silent = sent.file;
    for (int track = 0; track < 2; track++)
    {
        const song::Sequence now = ReadOf(silent);
        const edit::MixEdit edit{.setting = song::Mix::kVolume, .from = 127, .to = 0};
        silent =
            edit::EditMix(silent, sequence, track, now.tracks.at(static_cast<std::size_t>(track)).stretches, edit).file;
    }

    XSFLIB_CHECK(PeakOf(sent.file) > 0.1);
    XSFLIB_CHECK(PeakOf(silent) < 1e-4);

    // Commands at the openings of track 0 and track 1.
    for (int track = 0; track < 2; track++)
    {
        format::File edited = sent.file;
        const Sequence& before = CommandsOf(edited);
        const uint32_t first = track == 0
                                   ? 1
                                   : std::ranges::find_if(before.items, [track](const Command& c)
                                                          { return c.kind == Kind::kOpenTrack && c.index == track; })
                                         ->target;
        const Command volume{.kind = Kind::kVolume, .value = {.value = 50 * kOne}};
        const edit::OpeningInsertion added = edit::InsertAtOpening(edited, sequence, first, track, {volume});
        const Sequence& after = CommandsOf(edited);
        for (const song::DsTrackCopy& copy : song::DsTrackCopies(after, 0))
        {
            const Command& led = after.items.at(after.items.at(copy.jump).target);
            XSFLIB_CHECK(copy.original != track || (led.kind == Kind::kVolume && led.value.value == 50 * kOne));
        }

        XSFLIB_CHECK(after.items.at(added.first).kind == Kind::kVolume);
        XSFLIB_CHECK(ReadOf(edited).tracks.size() == 2);
    }

    // A removal of track 1.
    const format::File removed = edit::RemoveTrack(sent.file, DsPlacesOf(sent.file), 0, 1);
    XSFLIB_CHECK(Allocated(CommandsOf(removed)) == 0b101);
    const song::Sequence left = ReadOf(removed);
    SEQLIB_REQUIRE(left.tracks.size() == 1);
    XSFLIB_CHECK(left.tracks[0].copies == 0b100);
}

// Each stem plays its track with the track's copies, and the stems add up to the whole mix. A held note at velocity 90
// plays at 1.42 of one channel's full level and takes a copy on track 2. One at velocity 20 plays at 0.31 and takes
// none. The two together stay under the DS's full scale, so the mix doesn't clip. The DS's mixer gives 10 bits (GBATEK,
// "DS Sound"): each render rounds down to steps of 1/512, and the stems can add up to 2 steps from the mix. Without the
// copy, the stem of track 0 would play its note at half its level, 0.28 away.
void TestStems()
{
    const edit::OtherConsoleSong sent = OnDs(HeldCart({90, 20}));
    const auto sequence = std::make_shared<const song::Sequence>(ReadOf(sent.file));
    SEQLIB_REQUIRE(sequence->tracks.size() == 2 && sequence->tracks[0].copies == 0b100);

    const std::vector<float> mix = RenderOf(sent.file, sequence);
    const std::vector<float> loud = RenderOf(sent.file, sequence, song::StemMix(*sequence, 0));
    const std::vector<float> quiet = RenderOf(sent.file, sequence, song::StemMix(*sequence, 1));

    SEQLIB_REQUIRE(loud.size() == mix.size() && quiet.size() == mix.size());
    XSFLIB_CHECK(song::StemMix(*sequence, 0).mutes == ~song::TrackSet(0b101u));
    XSFLIB_CHECK(song::StemMix(*sequence, 1).mutes == ~song::TrackSet(0b10u));
    XSFLIB_CHECK(song::StemTracks(*sequence) == (std::vector<int>{0, 1}));
    XSFLIB_CHECK(Peak(mix) > 0.5f);
    float apart = 0.0f;
    for (std::size_t i = 0; i < mix.size(); i++)
    {
        apart = std::max(apart, std::abs(loud[i] + quiet[i] - mix[i]));
    }

    XSFLIB_CHECK(apart <= 2.0f / 512.0f);
}

// A song of Rare's driver that plays on the DS's engine: the track that the arrangement shows plays through the
// conversion's track and its copy, and its mute silences both (song::TracksOfConversion).
void TestOtherEngine()
{
    const std::vector<uint8_t> bytes = HeldCart({127});
    const format::File file = format::DriverOfRom(bytes)->Import(bytes);
    const song::Sequence shown = song::LoadDriverRom(file.native->engine, bytes)->ReadSequence(0);
    const format::File ds = edit::ForEngine(file, 0, format::Engine::kDs).file;
    const auto played = std::make_shared<const song::Sequence>(ReadOf(ds));
    SEQLIB_REQUIRE(shown.tracks.size() == 1 && played->tracks.size() == 1 && played->tracks[0].copies == 0b10);

    const song::TracksOfNumbers tracks = song::TracksOfConversion(shown, *played);
    const auto number = static_cast<std::size_t>(shown.tracks[0].number);

    XSFLIB_CHECK(tracks[number].to_ullong() == 0b11);
    XSFLIB_CHECK(Peak(RenderOf(ds, played)) > 0.5f);
    XSFLIB_CHECK(Peak(RenderOf(ds, played, {.mutes = tracks[number]})) < 1e-4f);
}

// The copies of `file`, a DS file of HeldCart({50, 127}), stay one: track 1 keeps its copy on track 2, and track 0
// takes none.
void CheckOneCopy(const format::File& file)
{
    const song::Sequence read = ReadOf(file);

    XSFLIB_CHECK(song::DsTrackCopies(CommandsOf(file), 0).size() == 1);
    SEQLIB_REQUIRE(read.tracks.size() == 2);
    XSFLIB_CHECK(read.tracks[0].copies == 0 && read.tracks[1].copies == 0b100);
}

// A new command of track 0 goes at track 0's first command, after the track starts, where track 0 has no copy too. The
// track starts stay together, and the other tracks keep their copies. The edits of the mixer, of the inspector and of
// the List Editor all put it there. A new volume in the List Editor before the first track start goes there too.
void TestOpeningKeepsCopies()
{
    const edit::OtherConsoleSong sent = OnDs(HeldCart({50, 127}));
    const uint32_t sequence = SequenceIndex(sent.file);
    const uint32_t first = song::DsOpeningOf(CommandsOf(sent.file), 0).first;
    CheckOneCopy(sent.file);

    // The opening's insert, as the mixer and the inspector make it.
    format::File inserted = sent.file;
    const Command volume{.kind = Kind::kVolume, .value = {.value = 50 * kOne}};
    const edit::OpeningInsertion added = edit::InsertAtOpening(inserted, sequence, 1, 0, {volume});

    XSFLIB_CHECK(added.first == first && added.count == 1);
    XSFLIB_CHECK(CommandsOf(inserted).items.at(first).kind == Kind::kVolume);
    CheckOneCopy(inserted);

    // The List Editor's insert before track 0's first row, the first track start.
    const song::Sequence shown = ReadOf(sent.file);
    const std::vector<uint32_t> offsets = edit::Offsets(CommandsOf(sent.file), edit::ConsoleOf(sent.file));
    const edit::CommandPlace place{offsets.at(1), shown.tracks.at(0).stretches.front()};
    const Command bend{.kind = Kind::kPitchBend, .value = {.value = 0}};
    const edit::Edited listed = edit::InsertCommand(sent.file, sequence, place, true, bend);

    SEQLIB_REQUIRE(listed.added.size() == 1);
    XSFLIB_CHECK(listed.added[0] == first && CommandsOf(listed.file).items.at(first).kind == Kind::kPitchBend);
    CheckOneCopy(listed.file);

    // The mixer's pan for track 0, where track 0 sets no pan before its note.
    format::File panless = sent.file;
    Sequence commands = CommandsOf(panless);
    const auto pan = std::find_if(commands.items.begin() + first, commands.items.end(),
                                  [](const Command& c) { return c.kind == Kind::kPan; });
    SEQLIB_REQUIRE(pan != commands.items.end());
    *pan = Command{.kind = Kind::kVolume, .value = {.value = 127 * kOne}};
    panless.sequences.at(sequence) = commands;
    const song::Sequence before = ReadOf(panless);
    const edit::MixEdit edit{.setting = song::Mix::kPan, .from = 0, .to = 32};
    const format::File panned = edit::EditMix(panless, sequence, 0, before.tracks.at(0).stretches, edit).file;

    XSFLIB_CHECK(CommandsOf(panned).items.at(first).kind == Kind::kPan);
    CheckOneCopy(panned);

    // A lane's new setting and a new note at tick 0 of track 0.
    const song::Stretch opening = shown.tracks.at(0).stretches.front();
    const edit::NewSetting setting{.stretch = opening, .tick = 0, .command = bend};
    const edit::Edited laned = edit::AddSettings(sent.file, sequence, std::span(&setting, 1));
    const edit::NewNote note{.stretch = opening, .tick = 0, .key = 72, .length = 48};
    const edit::Edited noted = edit::EditNotes(sent.file, sequence, {}, std::span(&note, 1));

    SEQLIB_REQUIRE(laned.added.size() == 1 && noted.added.size() == 1);
    XSFLIB_CHECK(laned.added[0] > first && noted.added[0] > first);
    CheckOneCopy(laned.file);
    CheckOneCopy(noted.file);

    // The List Editor's conditional jump between the track starts would end the opening there, and the copy would play
    // as a track. The edit refuses it. A new allocation goes where it is put, and only the sequence's first command
    // takes one.
    const edit::CommandPlace between{offsets.at(2), shown.tracks.at(0).stretches.front()};
    Command branch = edit::NewCommand(Kind::kJump, 48, first);
    branch.conditional = true;
    const Command allocation{.kind = Kind::kAllocateTracks, .value = {.value = 7 * kOne}};

    XSFLIB_CHECK(xsflib::testing::ErrorOf([&] { edit::InsertCommand(sent.file, sequence, between, true, branch); })
                     .find("copy tracks") != std::string::npos);
    XSFLIB_CHECK(xsflib::testing::ErrorOf([&] { edit::InsertCommand(sent.file, sequence, place, true, allocation); })
                     .find("first command") != std::string::npos);
}

// A duplicate of a track with a copy, and a paste of it, take a copy too, and play at the track's level. A duplicate of
// track 0 whose opening ends at a jump does too. With one free track left, a duplicate of a track with a copy has no
// track for its copy, and the edit refuses it. A track without a copy still takes the free track.
void TestDuplicates()
{
    const edit::OtherConsoleSong sent = OnDs(HeldCart({127}));
    const song::Sequence read = ReadOf(sent.file);
    const double level = TrackPeakOf(sent.file, 0);
    const format::File duplicated = edit::DuplicateTrack(sent.file, DsPlacesOf(sent.file), 0, 0).file;
    const edit::CopiedTrack copied = edit::CopyTrack(sent.file, DsPlacesOf(sent.file), 0, read, 0);
    const format::File pasted = edit::PasteTrack(sent.file, DsPlacesOf(sent.file), 0, read, copied).file;

    XSFLIB_CHECK(copied.copies.size() == 1);
    for (const format::File* file : {&duplicated, &pasted})
    {
        const song::Sequence now = ReadOf(*file);
        SEQLIB_REQUIRE(now.tracks.size() == 2);
        XSFLIB_CHECK(now.tracks[0].copies == 0b10 && now.tracks[1].number == 2 && now.tracks[1].copies == 0b1000);
        XSFLIB_CHECK(Allocated(CommandsOf(*file)) == 0b1111);
        XSFLIB_CHECK(hokuto::testing::Near(TrackPeakOf(*file, 2), level, 0.01 * level));
    }

    // Track 0's opening may end at a jump to its first command. The duplicate starts at that first command, and its
    // copy track jumps to the duplicate's start.
    format::File jumping = sent.file;
    Sequence commands = CommandsOf(jumping);
    const uint32_t first = song::DsOpeningOf(commands, 0).first;
    for (Command& item : commands.items)
    {
        item.target += ntdlib::commands::HasTarget(item.kind) && item.target >= first ? 1 : 0;
    }
    commands.items.insert(commands.items.begin() + first, Command{.kind = Kind::kJump, .target = first + 1});
    jumping.sequences.at(SequenceIndex(jumping)) = commands;
    SEQLIB_REQUIRE(song::DsOpeningOf(commands, 0).first == first + 1 && ReadOf(jumping).tracks.at(0).copies == 0b10);
    const song::Sequence jumped = ReadOf(edit::DuplicateTrack(jumping, DsPlacesOf(jumping), 0, 0).file);

    SEQLIB_REQUIRE(jumped.tracks.size() == 2);
    XSFLIB_CHECK(jumped.tracks[0].copies == 0b10 && jumped.tracks[1].copies == 0b1000);

    // Seven loud tracks with copies and a quiet one take 15 tracks.
    const edit::OtherConsoleSong full = OnDs(HeldCart({127, 127, 127, 127, 127, 127, 127, 50}));
    SEQLIB_REQUIRE(Allocated(CommandsOf(full.file)) == 0x7FFF);
    SEQLIB_CHECK_EQ(xsflib::testing::ErrorOf([&] { edit::DuplicateTrack(full.file, DsPlacesOf(full.file), 0, 0); }),
                    "The track plays on two DS channels through a copy track, and the sound has no free track left for "
                    "the copy.");
    XSFLIB_CHECK(Allocated(CommandsOf(edit::DuplicateTrack(full.file, DsPlacesOf(full.file), 0, 7).file)) == 0xFFFF);
}

// A MIDI file of one track with a note on channel 1, at the key of `second`.
std::vector<uint8_t> TwoTrackMidi(int second)
{
    midi::FileBuilder file(96);
    midi::TrackBuilder& first = file.AddTrack();
    first.NoteOn(0, 0, 60, 100);
    first.NoteOff(96, 0, 60);
    midi::TrackBuilder& other = file.AddTrack();
    other.NoteOn(0, 0, second, 100);
    other.NoteOff(96, 0, second);

    return file.Encode();
}

// Two MIDI tracks on one channel share their copies. Where the second file's notes differ, neither takes one: the
// loud track stays on one channel with its own warning, and the quiet one counts as nothing.
void TestOtherNotes()
{
    const std::vector<uint8_t> first = TwoTrackMidi(64);
    const std::vector<uint8_t> second = TwoTrackMidi(65);
    const std::vector<double> levels = {2.0, 0.5};
    const edit::SecondChannels same{.midi = first, .levels = levels, .above = 1.12};
    const edit::SecondChannels other{.midi = second, .levels = levels, .above = 1.12};

    const edit::MidiSong copied = edit::SongOfMidi(first, "song", {.second_channels = &same});
    const edit::MidiSong uncopied = edit::SongOfMidi(first, "song", {.second_channels = &other});

    XSFLIB_CHECK(copied.copies.size() == 2 && copied.uncopied.empty());
    XSFLIB_CHECK(uncopied.copies.empty() && uncopied.clamped.empty());
    XSFLIB_CHECK(uncopied.uncopied == (std::vector<edit::LoudTrack>{{0, 2.0}}));
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("ds_copies",
                                    []
                                    {
                                        TestCopy();
                                        TestNoCopy();
                                        TestSixteenTracks();
                                        TestChannelsRunOut();
                                        TestFold();
                                        TestEditsReachCopies();
                                        TestStems();
                                        TestOtherEngine();
                                        TestOpeningKeepsCopies();
                                        TestDuplicates();
                                        TestOtherNotes();
                                    });
}
