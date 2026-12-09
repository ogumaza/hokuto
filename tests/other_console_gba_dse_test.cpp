// SPDX-License-Identifier: MIT

// Tests the conversions of GBA songs and DSE songs to the other consoles through timelines. A song of the GBA converts
// to the Wii U as a timeline, and on to the Switch, the 3DS and the Wii. Each has to play the GBA's notes at their
// times, and loop where the GBA loops. A sound of DSE converts to the Wii U and the DS, and on to the Switch, the 3DS
// and the Wii. The stops of a converter's MIDI file stay after the notes that they follow, at the loop's start and end
// too. A region above volume 127 gives a warning on the Wii's builds before September 2009.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "ntdlib/rsar/formats.h"
#include "ntdlib/rvl/snd/rsar_options.h"
#include "ntdlib/sequence_export/convert.h"
#include "ntdlib/sound_build.h"
#include "ntdlib/testing/sequence_export_check.h"
#include "seqlib/midi/builder.h"
#include "seqlib/sf2/soundfont.h"
#include "seqlib/sf2/writer.h"

#include "driver_test_support.h"
#include "edit/banks.h"
#include "edit/ds_banks.h"
#include "edit/other_console_parts.h"
#include "level_checks.h"
#include "other_console_fixtures.h"
#include "quiet_gba_cart.h"
#include "song/audibility.h"
#include "song/dry_render.h"

namespace
{

using hokuto::testing::CompareAgainst;
using hokuto::testing::GainAgainst;
using hokuto::testing::Sine;
using hokuto::testing::TakeRead;

// A song of the GBA converts to the Wii U, and on to the Switch, the 3DS and the Wii. The new file contains the song as
// a timeline of NintendoWare's MIDI converter. ntdlib's performer has to play each note with its key and level within
// 10 ms of the time at which the GBA plays it, and loop where the GBA loops. MP2K plays its tempo of 150 slower than it
// reads, and the warnings say that the tempo moves between whole tempos. The file has to come back from both forms. A
// song without notes is refused.
void TestGba()
{
    const std::vector<uint8_t> bytes = GbaCart();
    const File file = format::ImportGbaRom(bytes);
    const std::shared_ptr<const song::GbaRom> rom = song::LoadGbaRom(bytes);
    const song::Sequence gba = song::ReadSequence(*rom, 0);
    std::string name = song::GbaSongName(*rom, 0);
    std::ranges::replace(name, ' ', '_');

    const hokuto::edit::OtherConsoleSong wii_u = hokuto::edit::ForOtherConsole(file, 0, sar::Flavor::kCafe);
    XSFLIB_CHECK(wii_u.file.form == format::ArchiveForm::kModel && FlavorOf(*wii_u.file.native) == sar::Flavor::kCafe &&
                 wii_u.file.engine == format::Engine::kWiiU);
    XSFLIB_CHECK(wii_u.file.timelines && wii_u.file.timelines->contains(0));
    XSFLIB_CHECK(wii_u.file.native->tables->sounds.size() == 1 &&
                 wii_u.file.native->tables->sounds[0].name == "SEQ_" + name &&
                 wii_u.file.native->tables->sounds[0].pan_curve == 3);
    const auto alternates = [](const std::string& warning)
    {
        return warning.starts_with("NintendoWare tempos must be whole BPM values.") &&
               warning.find("alternates between the whole tempos below and above") != std::string::npos;
    };
    XSFLIB_CHECK(std::ranges::any_of(wii_u.warnings, alternates));
    XSFLIB_CHECK(PlaysAsGba(gba, song::ReadSequence(*ArchiveOf(wii_u.file), 0)));
    XSFLIB_CHECK(ComesBack(wii_u.file));

    for (const sar::Flavor to : {sar::Flavor::kNx, sar::Flavor::kCtr})
    {
        const hokuto::edit::OtherConsoleSong next = hokuto::edit::ForOtherConsole(file, 0, to);
        XSFLIB_CHECK(FlavorOf(*next.file.native) == to && next.file.engine == format::EngineOf(to));
        XSFLIB_CHECK(PlaysAsGba(gba, song::ReadSequence(*ArchiveOf(next.file), 0)));
        XSFLIB_CHECK(ComesBack(next.file));
    }

    const hokuto::edit::OtherConsoleSong wii = hokuto::edit::ForWii(file, 0);
    XSFLIB_CHECK(wii.file.engine == format::Engine::kWii);
    XSFLIB_CHECK(PlaysAsGba(gba, song::ReadSequence(*WiiArchiveOf(wii.file), 0)));
    XSFLIB_CHECK(ComesBack(wii.file));

    const std::string silent = hokuto::testing::SilentRefusal(song::GbaSongName(*rom, 1));
    XSFLIB_CHECK(ErrorOf<std::invalid_argument>([&] { hokuto::edit::ForOtherConsole(file, 1, sar::Flavor::kCafe); }) ==
                 silent);
    XSFLIB_CHECK(ErrorOf<std::invalid_argument>([&] { hokuto::edit::ForWii(file, 1); }) == silent);

    // The conversion of a song without notes throws EmptyConversion. The command line counts such songs apart from
    // failures.
    bool empty = false;
    try
    {
        song::ConvertToMidi(*rom, 1, "Hokuto");
    }
    catch (const song::EmptyConversion&)
    {
        empty = true;
    }
    XSFLIB_CHECK(empty);
}

// The refusal of QuietGbaCart's song 0 through Another Console follows the file's mixing mode for the song on the GBA.
// In enhanced mixing, the message says that enhanced mixing plays the song very quietly. So does a song that plays on
// the Wii's engine, which takes only strict mixing. A file in strict mixing, and song 1 in either mode, keep the GBA's
// text.
void TestGbaQuietRefusal()
{
    using hokuto::testing::QuietRefusal;
    using hokuto::testing::SilentRefusal;

    const File strict = format::ImportGbaRom(hokuto::testing::QuietGbaCart());
    const File enhanced = format::WithMixing(strict, format::Mixing::kEnhanced);
    const File on_wii = format::WithEngine(enhanced, 0, format::Engine::kWii);
    const auto refusal = [](const File& file, uint32_t sound)
    {
        return ErrorOf<std::invalid_argument>([&] { hokuto::edit::ForOtherConsole(file, sound, sar::Flavor::kCafe); });
    };

    const std::string quiet = refusal(enhanced, 0);
    const std::string wii = ErrorOf<std::invalid_argument>([&] { hokuto::edit::ForWii(on_wii, 0); });
    const std::string kept = refusal(strict, 0);
    const std::string silent = refusal(enhanced, 1);

    XSFLIB_CHECK(quiet == QuietRefusal("Song 00"));
    XSFLIB_CHECK(wii == QuietRefusal("Song 00"));
    XSFLIB_CHECK(kept == SilentRefusal("Song 00"));
    XSFLIB_CHECK(silent == SilentRefusal("Song 01"));
}

// A GBA cart whose song 0 holds a note of a looped sine at full velocity for 1.6 s, at volume `volume`, with the PAN
// command's argument `pan` or none for -1. The voice's envelope starts at its full level and holds it.
std::vector<uint8_t> HeldNoteCart(int volume, int pan)
{
    namespace mp2k_cart = agblib::testing::mp2k_cart;
    using enum agblib::mp2k::Command;

    mp2k_cart::Cart cart;
    const uint32_t voices =
        cart.VoiceGroup({{0, mp2k_cart::Cart::Voice(0, cart.Wave(Sine(100, 64), 13379, 0), 60, {255, 0, 255, 0})}});
    mp2k_cart::Track track;
    track.Cmd(kCmdTempo, 75).Cmd(kCmdVoice, 0).Cmd(kCmdVol, static_cast<uint8_t>(volume));
    if (pan >= 0)
    {
        track.Cmd(kCmdPan, static_cast<uint8_t>(pan));
    }

    track.Note(96, 60, 127).Wait(96).Fine();
    cart.Song({track}, voices);
    const agblib::agb::Rom rom = cart.ToRom();

    return hokuto::testing::RomBytes(rom);
}

// A GBA song sent to the Wii U plays at the GBA's level. The MIDI file and the SoundFont of the GBA's MIDI export play
// 30.78 cB louder than MP2K: a SoundFont player plays a centred note at full volume at sin(π/4) of its sample on each
// side, and MP2K at 127/256. The new bank takes the gain off. A note at full volume in the centre and a note on the
// left alone at volume 64, where MP2K plays the left side at the centre's level, play on agblib's mp2k::ArchivePlayer
// (the GBA's dry render) and on the Wii U's model. Each conversion has to lie within 0.5 dB of the GBA. The driver's
// whole-number levels and CC11 put the files up to about 0.3 dB off the reference. The DS's sound unit pans linearly.
// The file for the DS keeps MP2K's levels for such a mixer and takes no gain (song::FilesFor::kDsBank): both notes have
// to lie within 0.5 dB of the GBA there too.
void TestGbaLevels()
{
    for (const auto& [volume, pan] : {std::pair{127, -1}, std::pair{64, 0}})
    {
        const std::vector<uint8_t> bytes = HeldNoteCart(volume, pan);
        const File file = format::ImportGbaRom(bytes);
        const song::DryRender gba = DryRenderOf(song::LoadGbaRom(bytes), 1.2);

        const File wii_u = hokuto::edit::ForOtherConsole(file, 0, sar::Flavor::kCafe).file;
        const double wii_u_gain = GainAgainst(gba, DryRenderOf(ArchiveOf(wii_u), 1.2));
        const File ds = hokuto::edit::ForDs(file, 0).file;
        const double ds_gain = GainAgainst(gba, DryRenderOf(song::LoadDsArchive(format::ExportArchive(ds)), 1.2));

        XSFLIB_CHECK(std::abs(wii_u_gain) < 0.5);
        XSFLIB_CHECK(std::abs(ds_gain) < 0.5);
    }
}

// Song 0 of a GBA cart sent to the Wii U: the cart's file, the GBA's dry render (agblib's mp2k::ArchivePlayer), the
// Wii U's file and its render's comparison with the GBA's.
struct SentToWiiU
{
    File file;
    song::DryRender gba;
    File wii_u;
    song::LevelComparison on_wii_u;
};

// Song 0 of the GBA cart `bytes` sent to the Wii U, with both renders `seconds` long.
SentToWiiU SendToWiiU(const std::vector<uint8_t>& bytes, double seconds)
{
    SentToWiiU sent{.file = format::ImportGbaRom(bytes), .gba = DryRenderOf(song::LoadGbaRom(bytes), seconds)};
    sent.wii_u = hokuto::edit::ForOtherConsole(sent.file, 0, sar::Flavor::kCafe).file;
    sent.on_wii_u = CompareAgainst(sent.gba, DryRenderOf(ArchiveOf(sent.wii_u), seconds));
    return sent;
}

// Whether a render is near the GBA's: within 1 dB in 9 windows of 10, and beyond 3 dB in none.
bool LevelsNearGba(const song::LevelComparison& levels)
{
    return levels.beyond_3db == 0 && levels.within_1db * 10 >= levels.windows * 9;
}

// A GBA cart whose song 0 outruns NintendoWare's pool of channels. Track 0 strikes a chord of 4 notes of one tick on
// each of 150 ticks, with a looped sine whose release falls at the slowest rate of a sample's envelope. The cart's
// driver has 5 DirectSound channels: each chord takes channels whose notes are in their releases, and their sounds stop
// there. Track 1 holds a note of a looped saw from tick 30 to tick 150.
std::vector<uint8_t> ChannelPoolCart()
{
    namespace mp2k_cart = agblib::testing::mp2k_cart;
    using enum agblib::mp2k::Command;

    std::vector<int8_t> saw(64);
    for (std::size_t i = 0; i < saw.size(); i++)
    {
        saw[i] = static_cast<int8_t>(static_cast<int>(i) * 3 - 96);
    }

    mp2k_cart::Cart cart;
    const uint32_t voices =
        cart.VoiceGroup({{0, mp2k_cart::Cart::Voice(0, cart.Wave(Sine(100, 64), 13379, 0), 60, {255, 0, 255, 254})},
                         {1, mp2k_cart::Cart::Voice(0, cart.Wave(saw, 13379, 0), 60, {255, 0, 255, 0})}});
    mp2k_cart::Track chords;
    chords.Cmd(kCmdTempo, 75).Cmd(kCmdVoice, 0).Cmd(kCmdVol, 40);
    for (int tick = 0; tick < 150; tick++)
    {
        const uint8_t root = static_cast<uint8_t>(48 + tick % 12);
        chords.Note(1, root, 100).Note(1, root + 4, 100).Note(1, root + 7, 100).Note(1, root + 12, 100).Wait(1);
    }
    chords.Fine();

    mp2k_cart::Track held;
    held.Cmd(kCmdVoice, 1).Cmd(kCmdVol, 100).Wait(30).Note(96, 72, 100).Wait(24).Note(96, 74, 100).Wait(96).Fine();
    cart.Song({chords, held}, voices);

    return hokuto::testing::RomBytes(cart.ToRom());
}

// A song of the GBA whose track starts notes faster than the GBA's channels last plays as on the GBA on the Wii U. On
// the GBA, a new note takes a channel whose note is in its release, and that note's sound stops. On NintendoWare's
// consoles, a channel stays in use until its release ends: the chords' releases would fill the Wii U's 96 channels, and
// the held notes of track 1 would get none. Each note whose channel the GBA takes ends at the take, with the fastest
// release (agblib's NoteChannel::taken_tick). The Wii U's render has to be near the GBA's dry render (LevelsNearGba).
// The DS's 16 channels fill the same way, and no window of the DS's render may be beyond 3 dB.
void TestGbaChannelPool()
{
    const SentToWiiU sent = SendToWiiU(ChannelPoolCart(), 3.0);
    const File ds = hokuto::edit::ForDs(sent.file, 0).file;
    const song::LevelComparison on_ds =
        CompareAgainst(sent.gba, DryRenderOf(song::LoadDsArchive(format::ExportArchive(ds)), 3.0));

    XSFLIB_CHECK(LevelsNearGba(sent.on_wii_u));
    XSFLIB_CHECK(on_ds.beyond_3db == 0);
    XSFLIB_CHECK(ComesBack(sent.wii_u));
}

// A GBA cart whose song 0 plays the square wave of PSG channel 2 with the slowest release. Each note lasts 6 ticks,
// and the next starts 6 ticks after its release. On the GBA, the next note takes the channel and stops the tail.
std::vector<uint8_t> PsgTailsCart()
{
    namespace mp2k_cart = agblib::testing::mp2k_cart;
    using enum agblib::mp2k::Command;

    mp2k_cart::Cart cart;
    const uint32_t voices = cart.VoiceGroup({{0, mp2k_cart::Cart::Voice(2, 2, 60, {0, 0, 15, 7})}});
    mp2k_cart::Track track;
    track.Cmd(kCmdTempo, 75).Cmd(kCmdVoice, 0).Cmd(kCmdVol, 100);
    for (int note = 0; note < 12; note++)
    {
        track.Note(6, static_cast<uint8_t>(60 + (note * 5) % 12), 100).Wait(12);
    }
    track.Wait(48).Fine();
    cart.Song({track}, voices);

    return hokuto::testing::RomBytes(cart.ToRom());
}

// A PSG track of the GBA whose new notes cut the release tails of its notes before them plays as on the GBA on the
// Wii U. The conversion takes the converter's exclusive classes of the PSG channels (`psg_exclusive`), and the bank's
// region of the square wave holds a key group. Each note also ends at the take, with the fastest release. The Wii U's
// render has to be near the GBA's dry render (LevelsNearGba). DS regions have no key groups: the file for the DS takes
// no classes, and its warnings name no key group.
void TestGbaPsgTails()
{
    const SentToWiiU sent = SendToWiiU(PsgTailsCart(), 2.3);
    const sar::BankFile bank = hokuto::edit::BankModelOf(sent.wii_u, *ArchiveOf(sent.wii_u), 0);
    const hokuto::edit::OtherConsoleSong ds = hokuto::edit::ForDs(sent.file, 0);

    XSFLIB_CHECK(LevelsNearGba(sent.on_wii_u));
    SEQLIB_REQUIRE(!bank.instruments.empty() && bank.instruments[0]);
    const std::vector<hokuto::edit::Region> regions = hokuto::edit::RegionsOf(*bank.instruments[0]);
    XSFLIB_CHECK(!regions.empty() && std::ranges::all_of(regions, [](const hokuto::edit::Region& region)
                                                         { return region.values.key_group != 0; }));
    XSFLIB_CHECK(std::ranges::none_of(
        ds.warnings, [](const std::string& warning) { return warning.find("key group") != std::string::npos; }));
}

// A sound of DSE in a DS image, with two notes on one track.
struct DseFixture
{
    File file;
};

// The fixture of the tests of a sound of DSE, with the song's bank `bank`.
DseFixture MakeDseFixture(
    const ntdlib::testing::dse_song_files::Bytes& bank = ntdlib::testing::dse_song_files::BankFile())
{
    namespace dse_files = ntdlib::testing::dse_song_files;
    namespace nds_files = ntdlib::testing::nds_files;
    using dse_files::Join;
    const dse_files::Bytes conductor = {0, 0, 0, 0, 0xA4, 0x78, 0x98};
    const dse_files::Bytes track = Join({{1, 1, 0, 0},
                                         {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F},
                                         dse_files::Note(0x60, 0, 0, 0x18, 1),
                                         {0x92, 0x18},
                                         dse_files::Note(0x50, 7, 0, 0x18, 1),
                                         {0x92, 0x18, 0x98}});
    nds_files::Image image;
    image.files = {{"SOUND/BGM/bgm.swd", dse_files::MainBankFile()},
                   {"SOUND/BGM/bgm0001.smd", dse_files::SongFile({conductor, track})},
                   {"SOUND/BGM/bgm0001.swd", bank}};
    const File file = format::ImportDseImage(nds_files::BuildImage(image).first);

    return {file};
}

// Key 48 at 0 and key 55 at 24 ticks of the song's 48 a quarter, at 120 beats a minute: 250 ms.
void CheckDseNotes(const std::vector<std::tuple<double, uint8_t, uint8_t>>& notes)
{
    SEQLIB_REQUIRE(notes.size() == 2);
    XSFLIB_CHECK(std::get<1>(notes[0]) == 48 && std::get<2>(notes[0]) == 0x60);
    XSFLIB_CHECK(std::get<1>(notes[1]) == 55 && std::get<2>(notes[1]) == 0x50);
    XSFLIB_CHECK(std::abs(std::get<0>(notes[1]) - std::get<0>(notes[0]) - 250.0) < 2.0);
}

// A sound of DSE converts to the Wii U through ntdlib's converter, and on from there. Each console plays the sound's
// notes, with their keys and velocities, at their times.
void TestDseToConsoles()
{
    const DseFixture fixture = MakeDseFixture();
    const File& file = fixture.file;

    for (const sar::Flavor to : {sar::Flavor::kCafe, sar::Flavor::kNx, sar::Flavor::kCtr})
    {
        const hokuto::edit::OtherConsoleSong sent = hokuto::edit::ForOtherConsole(file, 0, to);
        XSFLIB_CHECK(FlavorOf(*sent.file.native) == to);
        SEQLIB_CHECK_EQ(sent.file.native->tables->sounds.at(0).name, "SEQ_bgm0001");
        CheckDseNotes(TimedNotes(song::ReadSequence(*ArchiveOf(sent.file), 0)));
    }
    const hokuto::edit::OtherConsoleSong wii = hokuto::edit::ForWii(file, 0);
    XSFLIB_CHECK(wii.file.native->engine == format::Engine::kWii);
    CheckDseNotes(TimedNotes(
        song::ReadSequence(*song::LoadWiiArchive(format::ExportArchive(hokuto::edit::FoldTimelines(wii.file)),
                                                 "SEQ_bgm0001", ntdlib::rvl::snd::kRsarOptions),
                           0)));
    const hokuto::edit::OtherConsoleSong ds = hokuto::edit::ForDs(file, 0);
    XSFLIB_CHECK(ds.file.native->engine == format::Engine::kDs);
    CheckDseNotes(TimedNotes(song::ReadSequence(*song::LoadDsArchive(format::ExportArchive(ds.file)), 0)));
    SEQLIB_CHECK_EQ(ErrorOf<std::invalid_argument>([&] { hokuto::edit::ForDs(file, 99); }),
                    "The image has no DSE sound 99.");
    SEQLIB_CHECK_EQ(
        ErrorOf<std::invalid_argument>([&] { hokuto::edit::ForOtherConsole(file, 99, sar::Flavor::kCafe); }),
        "The image has no DSE sound 99.");
}

// A split of DSE comes to the Wii U at the level at which DSE plays it. The fixture's song plays program 0, whose one
// split sits at the centre at a volume of 0x6E in a program at 0x7F. DSE plays the split at the square of the product's
// fraction of 127: (110 / 127)^2, -2.50 dB. ntdlib's SoundFont gives every zone a further cut of PanCut, 30.1 cB. A
// zone panned to a side then requires no gain. The new bank removes that cut, and the region's volume is 127 times the
// split's level: 95.
void TestDseLevels()
{
    const DseFixture fixture = MakeDseFixture();

    const hokuto::edit::OtherConsoleSong wii_u = hokuto::edit::ForOtherConsole(fixture.file, 0, sar::Flavor::kCafe);

    SEQLIB_CHECK_EQ(VolumeOf(*ArchiveOf(wii_u.file), 0, 0), uint8_t{95});
}

// The test's bank with its one run of the bytes `from` replaced by `to`, of the same size. The run has to occur once.
ntdlib::testing::dse_song_files::Bytes BankFileWith(const ntdlib::testing::dse_song_files::Bytes& from,
                                                    const ntdlib::testing::dse_song_files::Bytes& to)
{
    ntdlib::testing::dse_song_files::Bytes bank = ntdlib::testing::dse_song_files::BankFile();
    const auto found = std::ranges::search(bank, from);
    const bool once = !found.empty() && to.size() == from.size() &&
                      std::ranges::search(found.end(), bank.end(), from.begin(), from.end()).empty();
    XSFLIB_CHECK(once);
    if (once)
    {
        std::ranges::copy(to, found.begin());
    }

    return bank;
}

// The test's bank with program 0's split at full volume, 0x7F, and panned fully left, 0x00, in place of 0x6E at the
// centre. The run starts at the split's root key, 0x3C, and its change of octave, -12.
ntdlib::testing::dse_song_files::Bytes SidePannedBankFile()
{
    return BankFileWith({0x3C, 0xF4, 0x6E, 0x40, 0x00, 0x02}, {0x3C, 0xF4, 0x7F, 0x00, 0x00, 0x02});
}

// A region above volume 127 on the Wii. The fixture's song plays program 0, whose split plays at full volume fully to
// the left (SidePannedBankFile). On the Wii U, the region's volume then rises above 127, and the Wii's bank keeps it.
// The conversion warns of the loss for a build before September 24 2009 only (RegionVolumeWarning).
void TestDseRegionAbove127OnTheWii()
{
    const DseFixture fixture = MakeDseFixture(SidePannedBankFile());

    const hokuto::edit::OtherConsoleSong older =
        hokuto::edit::ForWii(fixture.file, 0, ntdlib::SndBuild{.date = 20090923});
    const hokuto::edit::OtherConsoleSong later =
        hokuto::edit::ForWii(fixture.file, 0, ntdlib::SndBuild{.date = 20090924});
    const hokuto::edit::OtherConsoleSong plain = hokuto::edit::ForWii(fixture.file, 0);

    const std::shared_ptr<const ntdlib::rsar::SoundArchive> archive = WiiArchiveOf(older.file);
    const ntdlib::rsar::Bank bank =
        ntdlib::rsar::Bank::Parse(archive->FileData(archive->Banks().at(0).file_id), ntdlib::rvl::snd::kRsarOptions);
    const ntdlib::rsar::Region* region = bank.Find(0, 48, 127);
    SEQLIB_REQUIRE(region != nullptr && region->volume > 127);
    const uint32_t sound_volume = older.file.native->tables->sounds.at(0).volume;
    XSFLIB_CHECK(Holds(older.warnings, RegionVolumeWarning(region->volume, sound_volume)));
    XSFLIB_CHECK(!WarnsOfRegionVolume(later.warnings));
    XSFLIB_CHECK(Holds(plain.warnings, RegionVolumeWarning(region->volume, sound_volume)));

    // The source's centred split at 0x6E stays at 127 or below, and gives no warning.
    const hokuto::edit::OtherConsoleSong centred = hokuto::edit::ForWii(MakeDseFixture().file, 0);
    XSFLIB_CHECK(!WarnsOfRegionVolume(centred.warnings));
}

// The test's bank with program 1's first split on wave 2, which loops, in place of wave 1, which doesn't. The split
// keeps its keys up to 63 and its pan of 0x20.
ntdlib::testing::dse_song_files::Bytes LoopingBankFile()
{
    const ntdlib::testing::dse_song_files::Bytes split = {0x00, 0x00, 0x02, 0x01, 0x00, 0x3F, 0x00, 0x3F, 0x00, 0x7F,
                                                          0x00, 0x7F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00};
    ntdlib::testing::dse_song_files::Bytes looping = split;
    looping[18] = 0x02;

    return BankFileWith(split, looping);
}

// A sound of DSE sent to the DS keeps the balance of its pans and its level (H-766). DSE's driver gives a voice the sum
// of its split's pan and its channel's, less 64, held to 0 to 127 (ntdlib's dse::Driver, from the game's code).
// NITRO-Composer sums a track's pan and a region's in the same way, and the DS's sound unit pans linearly: a pan of p
// plays the left side at (128 - p) / 128 and the right at p / 128. The track plays four notes of 24 ticks, 48 ticks
// apart at 120 beats a minute: key 48 of program 0, whose split sits at the centre, key 64 of program 1, whose split
// there has a pan of 0x60, key 48 of program 0 with the channel's pan at 0x10, and key 40 of program 1, whose split
// there has a pan of 0x20, with the channel still at 0x10. The last sum is -16, and both drivers hold it to 0: the
// left side alone. Every split's wave loops (LoopingBankFile). The source plays on ntdlib's model of DSE, and the new
// file on ntdlib's model of the DS, both dry in strict mixing. Each note has to play each side within 1 dB of the
// source. The left side's level over the right's has to lie within 0.5 dB of the pan's: 0 dB at the centre, 32 : 96 at
// 0x60 and 112 : 16 at 0x10. At the held pan, the right side has to lie 60 dB or more under the left. The DS's regions
// keep the splits' pans.
//
// Program 0's notes play about 0.8 dB under DSE on the DS, evenly over the note, and program 1's at 0x60 within 0.15
// dB. Program 0's wave is 16-bit PCM of the test's made-up bytes, which are close to noise, and the conversion encodes
// it in IMA-ADPCM. Program 1's wave is IMA-ADPCM already. The difference probably comes from that encoding. Program
// 1's split at 0x20 falls during its sustain time from about 100 ms, and DS regions have no sustain time (the
// conversion's warning about holds): the last note's levels count up to 100 ms.
void TestDseBalanceOnTheDs()
{
    namespace dse_files = ntdlib::testing::dse_song_files;
    namespace nds_files = ntdlib::testing::nds_files;
    using dse_files::Join;
    const dse_files::Bytes conductor = {0, 0, 0, 0, 0xA4, 0x78, 0x98};
    const dse_files::Bytes track = Join({{1, 1, 0, 0},
                                         {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                                         dse_files::Note(0x7F, 0, 0, 0x18, 1),
                                         {0x92, 0x30, 0xAC, 0x01},
                                         dse_files::Note(0x7F, 4, 1, 0x18, 1),
                                         {0x92, 0x30, 0xAC, 0x00, 0xE8, 0x10},
                                         dse_files::Note(0x7F, 0, -1, 0x18, 1),
                                         {0x92, 0x30, 0xAC, 0x01},
                                         dse_files::Note(0x7F, 4, -1, 0x18, 1),
                                         {0x92, 0x30, 0x98}});
    nds_files::Image image;
    image.files = {{"SOUND/BGM/bgm.swd", dse_files::MainBankFile()},
                   {"SOUND/BGM/bgm0001.smd", dse_files::SongFile({conductor, track})},
                   {"SOUND/BGM/bgm0001.swd", LoopingBankFile()}};
    const File file = format::ImportDseImage(nds_files::BuildImage(image).first);
    const std::shared_ptr<const song::DseSet> set =
        song::LoadDseSet(format::ExportArchive(file), ntdlib::dse::Build::kLater, {});

    const hokuto::edit::OtherConsoleSong ds = hokuto::edit::ForDs(file, 0);
    const std::shared_ptr<const song::DsArchive> archive = song::LoadDsArchive(format::ExportArchive(ds.file));

    const std::atomic<bool> cancel = false;
    const auto source = std::make_shared<const song::Sequence>(song::ReadSequence(*set, 0));
    const song::DryRender dse = song::DryOf(set, source).render(2.1, cancel);
    const auto sent = std::make_shared<const song::Sequence>(song::ReadSequence(*archive, 0));
    const song::DryRender on_ds = song::DryOf(archive, sent).render(2.1, cancel);
    SEQLIB_REQUIRE(dse.rate == on_ds.rate);
    const std::array<double, 3> balances = {0.0, 20.0 * std::log10(32.0 / 96.0), 20.0 * std::log10(112.0 / 16.0)};
    for (std::size_t note = 0; note < 4; note++)
    {
        // From 50 ms into the note to 20 ms before its release. The last note's window ends at 100 ms.
        const double start = 0.5 * static_cast<double>(note);
        const double end = start + (note < balances.size() ? 0.23 : 0.10);
        const auto [dse_left, dse_right] = SideLevels(dse, start + 0.05, end);
        const auto [ds_left, ds_right] = SideLevels(on_ds, start + 0.05, end);
        XSFLIB_CHECK(std::abs(ds_left - dse_left) < 1.0);
        if (note < balances.size())
        {
            XSFLIB_CHECK(std::abs(ds_right - dse_right) < 1.0);
            XSFLIB_CHECK(std::abs((dse_left - dse_right) - balances[note]) < 0.5);
            XSFLIB_CHECK(std::abs((ds_left - ds_right) - balances[note]) < 0.5);
        }
        else
        {
            XSFLIB_CHECK(dse_left - dse_right >= 60.0 && ds_left - ds_right >= 60.0);
        }
    }

    std::set<uint8_t> pans;
    for (const ntdlib::sdat::Instrument& instrument : hokuto::edit::DsBankModelOf(*archive, 0).instruments)
    {
        if (instrument.regions.empty() && instrument.type != ntdlib::sdat::InstrumentType::kNone)
        {
            pans.insert(instrument.region.pan);
        }

        for (const ntdlib::sdat::Region& region : instrument.regions)
        {
            pans.insert(region.pan);
        }
    }
    XSFLIB_CHECK((pans == std::set<uint8_t>{0x20, 0x40, 0x60}));
}

// A release that DSE plays silent stays silent on the Wii U and on the DS (H-769 and H-771). DSE's driver squares the
// product of a voice's volumes, and a quotient under 23 gives the sound unit a volume of 0 (ntdlib's
// dse::VoiceView::volume, from the game's code). The track plays key 48 of program 0 for 24 ticks at a channel volume
// of 0x40, then waits 400 ticks. Program 0's split plays at 0x6E, and its wave loops. The voice falls silent about 70
// ms into its release, while its envelope still runs. ntdlib's converter stops the MIDI part there with control change
// 120. The new file of each console stops the track's channels there with a mute command. The source plays on ntdlib's
// model of DSE, dry in strict mixing: the anchor. The note has to sound on each console within 3 dB of the source up to
// its release. From 30 ms after the source falls silent, each console has to stay 60 dB or more under the note's level.
// Without the mute, the release of the new bank's region rang on there, 41 dB under the note on the Wii U and 28 dB
// under it on the DS.
void TestDseSilentRelease()
{
    namespace dse_files = ntdlib::testing::dse_song_files;
    namespace nds_files = ntdlib::testing::nds_files;
    using dse_files::Join;
    const dse_files::Bytes conductor = {0, 0, 0, 0, 0xA4, 0x78, 0x98};
    const dse_files::Bytes track = Join({{1, 1, 0, 0},
                                         {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x40},
                                         dse_files::Note(0x7F, 0, 0, 0x18, 1),
                                         {0x92, 0x18, 0x93, 0x90, 0x01, 0x98}});
    nds_files::Image image;
    image.files = {{"SOUND/BGM/bgm.swd", dse_files::MainBankFile()},
                   {"SOUND/BGM/bgm0001.smd", dse_files::SongFile({conductor, track})},
                   {"SOUND/BGM/bgm0001.swd", dse_files::BankFile()}};
    const File file = format::ImportDseImage(nds_files::BuildImage(image).first);
    const std::shared_ptr<const song::DseSet> set =
        song::LoadDseSet(format::ExportArchive(file), ntdlib::dse::Build::kLater, {});
    const std::atomic<bool> cancel = false;
    const auto source = std::make_shared<const song::Sequence>(song::ReadSequence(*set, 0));
    const song::DryRender dse = song::DryOf(set, source).render(2.0, cancel);

    const hokuto::edit::OtherConsoleSong wii_u = hokuto::edit::ForOtherConsole(file, 0, sar::Flavor::kCafe);
    const std::shared_ptr<const sar::SoundArchive> archive = ArchiveOf(wii_u.file);
    const auto on_wii_u = std::make_shared<const song::Sequence>(song::ReadSequence(*archive, 0));
    const song::DryRender wii_u_render = song::DryOf(archive, on_wii_u).render(2.0, cancel);
    const hokuto::edit::OtherConsoleSong ds = hokuto::edit::ForDs(file, 0);
    const std::shared_ptr<const song::DsArchive> ds_archive = song::LoadDsArchive(format::ExportArchive(ds.file));
    const auto on_ds = std::make_shared<const song::Sequence>(song::ReadSequence(*ds_archive, 0));
    const song::DryRender ds_render = song::DryOf(ds_archive, on_ds).render(2.0, cancel);

    const double silent_from = SilentFrom(dse, kSilence);
    const double note = LouderSide(dse, 0.05, 0.23);
    XSFLIB_CHECK(silent_from > 0.26 && silent_from < 1.0);
    for (const song::DryRender* render : {&wii_u_render, &ds_render})
    {
        XSFLIB_CHECK(std::abs(LouderSide(*render, 0.05, 0.23) - note) < 3.0);
        XSFLIB_CHECK(LouderSide(*render, silent_from + 0.03, 1.5) < note - 60.0);
    }
}

// The image of a sound of DSE that holds key 48 of program 0 for 192 ticks at 120 beats a minute: 2 s. Program 0's
// split plays at 0x6E in a program at 0x7F. With `lfos`, program 0 takes those LFOs.
File VolumeLfoImage(std::initializer_list<ntdlib::testing::dse_song_files::Lfo> lfos)
{
    namespace dse_files = ntdlib::testing::dse_song_files;
    namespace nds_files = ntdlib::testing::nds_files;
    using dse_files::Join;
    const dse_files::Envelope slow = {
        .attack_begin = 0x20, .attack = 0x10, .decay = 0x20, .sustain = 0x60, .release = 0x28};
    const dse_files::Split split = {.wave = 0, .tuning = -1742, .coarse = -12, .volume = 0x6E, .envelope = slow};
    const dse_files::Bytes plain = dse_files::Program(0, 0x7F, {}, {split});
    const dse_files::Bytes with_lfos = dse_files::Program(0, 0x7F, lfos, {split});
    dse_files::Bytes bank = dse_files::BankFile();
    const auto found = std::ranges::search(bank, plain);
    const bool placed = !found.empty() && with_lfos.size() == plain.size();
    XSFLIB_CHECK(placed);
    if (placed)
    {
        std::ranges::copy(with_lfos, found.begin());
    }

    const dse_files::Bytes conductor = {0, 0, 0, 0, 0xA4, 0x78, 0x98};
    const dse_files::Bytes track = Join({{1, 1, 0, 0},
                                         {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                                         dse_files::Note(0x7F, 0, 0, 0xC0, 1),
                                         {0x92, 0xC0, 0x98}});
    nds_files::Image image;
    image.files = {{"SOUND/BGM/bgm.swd", dse_files::MainBankFile()},
                   {"SOUND/BGM/bgm0001.smd", dse_files::SongFile({conductor, track})},
                   {"SOUND/BGM/bgm0001.swd", bank}};

    return format::ImportDseImage(nds_files::BuildImage(image).first);
}

// The changes of level in dB of `render` against `reference` in the measure's windows of 50 ms from `start` to `end`
// seconds (song::WindowLevels). Both renders play at one rate.
std::vector<double> LevelChanges(const song::DryRender& render, const song::DryRender& reference, double start,
                                 double end)
{
    const auto first = 2 * static_cast<std::size_t>(start * render.rate);
    const auto count = 2 * static_cast<std::size_t>((end - start) * render.rate);
    const std::vector<double> levels = song::WindowLevels(std::span(render.samples).subspan(first, count), render.rate);
    const std::vector<double> reference_levels =
        song::WindowLevels(std::span(reference.samples).subspan(first, count), reference.rate);
    std::vector<double> changes;
    for (std::size_t i = 0; i < std::min(levels.size(), reference_levels.size()); i++)
    {
        changes.push_back(levels[i] - reference_levels[i]);
    }

    return changes;
}

// The dry renders of a sound of DSE: the source on ntdlib's model of DSE, and the new files of the Wii U and the DS
// from Another Console on their models, all for 2 s in strict mixing.
struct VolumeLfoRenders
{
    song::DryRender dse;
    song::DryRender wii_u;
    song::DryRender ds;
};

// The renders of VolumeLfoRenders for sound 0 of `file`, sent to the Wii U and the DS through Another Console.
VolumeLfoRenders RenderVolumeLfo(const File& file)
{
    const std::atomic<bool> cancel = false;
    const std::shared_ptr<const song::DseSet> set =
        song::LoadDseSet(format::ExportArchive(file), ntdlib::dse::Build::kLater, {});
    const auto source = std::make_shared<const song::Sequence>(song::ReadSequence(*set, 0));
    const hokuto::edit::OtherConsoleSong wii_u = hokuto::edit::ForOtherConsole(file, 0, sar::Flavor::kCafe);
    const std::shared_ptr<const sar::SoundArchive> archive = ArchiveOf(wii_u.file);
    const auto on_wii_u = std::make_shared<const song::Sequence>(song::ReadSequence(*archive, 0));
    const hokuto::edit::OtherConsoleSong ds = hokuto::edit::ForDs(file, 0);
    const std::shared_ptr<const song::DsArchive> ds_archive = song::LoadDsArchive(format::ExportArchive(ds.file));
    const auto on_ds = std::make_shared<const song::Sequence>(song::ReadSequence(*ds_archive, 0));

    return {song::DryOf(set, source).render(2.0, cancel), song::DryOf(archive, on_wii_u).render(2.0, cancel),
            song::DryOf(ds_archive, on_ds).render(2.0, cancel)};
}

// A volume LFO of DSE plays on the Wii U and the DS at its mean power (H-770). The banks of both consoles play no
// volume LFO: the import of the SoundFont leaves modLfoToVolume out. DSE's driver adds the LFO to the note's level and
// holds the sum from 0 to 127 before it squares it (ntdlib's dse::Driver, from the game's code). Program 0's LFO is a
// square of waveform 1 with an amplitude of 1,024 and phases of 100 ms: the level jumps between 110 + 64, held at 127,
// and 110 - 64 = 46. The source plays on ntdlib's model of DSE, dry in strict mixing: the anchor. Each render's level
// counts against the same sound without the LFO, in the measure's windows of 50 ms from 0.3 s, where the envelope
// sustains, to 1.9 s. The square holds each level for 100 ms, and half the windows hold one level alone.
//
// The new file of each console has to play within 0.5 dB of the source's mean power, about -0.4 dB. The straight line
// in dB of the LFO's two levels would sit at its middle, about -6.3 dB. The conversion for a bank holds no
// modLfoToVolume. The MIDI export keeps the LFO for SoundFont players: its zone sits at the middle of the source's two
// levels, within 0.5 dB, and its modLfoToVolume is half their difference.
void TestDseVolumeLfo()
{
    const File plain = VolumeLfoImage({});
    const File square = VolumeLfoImage({{.type = 1, .output = 2, .waveform = 1, .amplitude = 1024, .phase = 100}});

    const VolumeLfoRenders without = RenderVolumeLfo(plain);
    const VolumeLfoRenders with = RenderVolumeLfo(square);
    const std::shared_ptr<const song::DseSet> plain_set =
        song::LoadDseSet(format::ExportArchive(plain), ntdlib::dse::Build::kLater, {});
    const std::shared_ptr<const song::DseSet> set =
        song::LoadDseSet(format::ExportArchive(square), ntdlib::dse::Build::kLater, {});
    const std::pair<int, int> export_plain =
        ntdlib::testing::AttenuationAndVolumeLfo(song::ConvertToMidi(*plain_set, 0, "Hokuto").sf2);
    const std::pair<int, int> exported =
        ntdlib::testing::AttenuationAndVolumeLfo(song::ConvertToMidi(*set, 0, "Hokuto").sf2);
    const std::pair<int, int> for_bank =
        ntdlib::testing::AttenuationAndVolumeLfo(song::ConvertToMidi(*set, 0, "Hokuto", song::FilesFor::kBank).sf2);
    const std::pair<int, int> for_ds_bank =
        ntdlib::testing::AttenuationAndVolumeLfo(song::ConvertToMidi(*set, 0, "Hokuto", song::FilesFor::kDsBank).sf2);

    // dse::Player's two levels of the square, and its mean power. Half the windows hold a jump of the square.
    const std::vector<double> changes = LevelChanges(with.dse, without.dse, 0.3, 1.9);
    const auto [low, high] = ntdlib::testing::SquareLevels(changes, 0.5);
    const double played = ntdlib::testing::PowerMeanDb(changes);
    XSFLIB_CHECK(std::abs(high - 40.0 * std::log10(127.0 / 110.0)) < 0.5);
    XSFLIB_CHECK(std::abs(low - 40.0 * std::log10(46.0 / 110.0)) < 0.5);

    for (const auto& [render, plain_render] :
         {std::pair{&with.wii_u, &without.wii_u}, std::pair{&with.ds, &without.ds}})
    {
        const double on_console = ntdlib::testing::PowerMeanDb(LevelChanges(*render, *plain_render, 0.3, 1.9));
        XSFLIB_CHECK(std::abs(on_console - played) < 0.5);
    }
    XSFLIB_CHECK(for_bank.second == 0 && for_ds_bank.second == 0);

    // Players apply 0.4 of the attenuation generator (seqlib::sf2::ToZoneAttenuation).
    const double export_shift = 0.4 * (export_plain.first - exported.first) / 10.0;
    XSFLIB_CHECK(std::abs(export_shift - (low + high) / 2.0) < 0.5);
    XSFLIB_CHECK(std::abs(exported.second / 10.0 - (high - low) / 2.0) < 0.5);
}

// A SoundFont of one preset that plays a looped square wave of 500 Hz at key 60, with an instant attack and release.
std::vector<uint8_t> SquareFont()
{
    namespace sf2 = seqlib::sf2;
    using G = sf2::Generator;
    sf2::Sample square;
    square.name = "square";
    square.sample_rate = 32000;
    square.loop_end = 64;
    for (int i = 0; i < 64; ++i)
    {
        square.data.push_back(static_cast<int16_t>(i < 32 ? 16000 : -16000));
    }

    sf2::SoundFont font;
    font.samples.push_back(square);
    font.instruments.push_back(
        {"square",
         {{{G::Value(sf2::kSampleModes, 1), G::Value(sf2::kReleaseVolEnv, -12000), G::Value(sf2::kSampleId, 0)}, {}}}});
    font.presets.push_back({"square", 0, 0, {{{G::Value(sf2::kInstrument, 0)}, {}}}});

    return sf2::Write(font);
}

// The new file of the Wii U that Another Console makes of `midi`, a converter's MIDI file of a sound of DSE, with the
// bank of SquareFont: the file of FileOfConversion, with the song kept as a timeline as FromConversion in
// edit/from_converters.cpp keeps it.
File StopsFile(const std::vector<uint8_t>& midi)
{
    ntdlib::sequence_export::Conversion conversion;
    conversion.midi = midi;
    conversion.sf2 = SquareFont();
    hokuto::edit::other_console_parts::ConversionFile converted =
        hokuto::edit::other_console_parts::FileOfConversion(conversion, "stops", 0.0, false, false);

    File file = std::move(converted.song.result.file);
    file.timelines.emplace();
    (*file.timelines)[converted.new_sequence] = converted.midi.hints;

    return file;
}

// The level in dB of each millisecond of `render` from `start` to `end` seconds, on its louder side (LouderSide).
std::vector<double> MillisecondLevels(const song::DryRender& render, double start, double end)
{
    std::vector<double> levels;
    const auto count = static_cast<int>(std::lround((end - start) * 1000.0));
    for (int ms = 0; ms < count; ++ms)
    {
        levels.push_back(LouderSide(render, start + ms / 1000.0, start + (ms + 1) / 1000.0));
    }

    return levels;
}

// When the sound of `render` from `start` to `end` seconds first and last reaches `floor` dB, in seconds, or (-1, -1)
// where it never does. Each millisecond counts by its level (MillisecondLevels).
std::pair<double, double> SoundsFrom(const song::DryRender& render, double start, double end, double floor)
{
    const std::vector<double> levels = MillisecondLevels(render, start, end);
    const auto first = std::ranges::find_if(levels, [floor](double level) { return level >= floor; });
    if (first == levels.end())
    {
        return {-1.0, -1.0};
    }

    const auto last =
        std::ranges::find_if(levels.rbegin(), levels.rend(), [floor](double level) { return level >= floor; });

    return {start + static_cast<double>(first - levels.begin()) / 1000.0,
            start + static_cast<double>(levels.rend() - last) / 1000.0};
}

// The level in dB of the loudest millisecond of `render` from `start` to `end` seconds (MillisecondLevels).
double LoudestMillisecond(const song::DryRender& render, double start, double end)
{
    return std::ranges::max(MillisecondLevels(render, start, end));
}

// The most by which two times or two lengths of a render may differ, in seconds: a frame of the slowest models, about 5
// ms on the Switch and the DS, and one millisecond, the step of MillisecondLevels.
constexpr double kFrameSlack = 0.0065;

// A note of one tick plays on each console where control change 120 follows it in its tick, at the loop's start and at
// its end. A note of the song lasts a tick at least, and the stop waits for its end. Each MIDI file runs at 60 beats a
// minute, 480 MIDI ticks a quarter note and 48 of the song's ticks: a tick of the song lasts 20.8 ms. The loop runs
// from 1 s to 2 s. Key 60 plays for 2 MIDI ticks at 1.25 s, and control change 120 follows: a note of one tick that the
// stop ends, away from the loop's start and end. In the first file, key 60 plays so in the loop's last tick, at 1.979
// s. In the second, it plays so in the tick before the loop's start, at 0.979 s, and key 67 sounds from 1.875 s to
// 2.125 s, over the loop's end.
//
// The anchor is each console's model. MIDI ends a note at its note-off, and control change 120 then stops what still
// sounds. The short note at the loop's edge has to sound on each model within 3 dB of the note at 1.25 s, and as long
// as that note within a frame: on each pass at the loop's end, and once at its start. The stop before the loop's start
// runs once, and key 67 sounds on after the jump. Before the fix, the stop stayed in the short note's tick, and the
// note never sounded.
void TestDseStopsAtLoopEdges()
{
    const auto midi_file = [](uint32_t short_note, bool crossing)
    {
        seqlib::midi::FileBuilder file(480);
        seqlib::midi::TrackBuilder& track = file.AddTrack();
        track.Tempo(0, 1000000);
        track.Meta(480, 0x06, "loopStart");
        track.Meta(960, 0x06, "loopEnd");
        track.NoteOn(short_note, 0, 60, 127);
        track.NoteOff(short_note + 2, 0, 60);
        track.Control(short_note + 4, 0, 120, 0);
        track.NoteOn(600, 0, 60, 127);
        track.NoteOff(602, 0, 60);
        track.Control(604, 0, 120, 0);
        if (crossing)
        {
            track.NoteOn(900, 0, 67, 127);
            track.NoteOff(1020, 0, 67);
        }

        track.SetEnd(960);

        return file.Encode();
    };

    const std::vector<song::DryRender> at_end = ConsoleRenders(StopsFile(midi_file(950, false)), 4.2);
    const std::vector<song::DryRender> at_start = ConsoleRenders(StopsFile(midi_file(470, true)), 2.5);

    for (const song::DryRender& render : at_end)
    {
        const double level = LoudestMillisecond(render, 1.2, 1.4);
        const auto [tick_start, tick_end] = SoundsFrom(render, 1.2, 1.4, level - 12.0);
        XSFLIB_CHECK(tick_end > tick_start);
        for (const double pass : {0.0, 1.0, 2.0})
        {
            const auto [start, end] = SoundsFrom(render, 1.9 + pass, 2.1 + pass, level - 12.0);
            XSFLIB_CHECK(std::abs(LoudestMillisecond(render, 1.9 + pass, 2.1 + pass) - level) < 3.0);
            XSFLIB_CHECK(std::abs((end - start) - (tick_end - tick_start)) < kFrameSlack);
        }
    }

    for (const song::DryRender& render : at_start)
    {
        const double level = LoudestMillisecond(render, 1.2, 1.4);
        const auto [tick_start, tick_end] = SoundsFrom(render, 1.2, 1.4, level - 12.0);
        const auto [start, end] = SoundsFrom(render, 0.9, 1.1, level - 12.0);
        XSFLIB_CHECK(std::abs(LoudestMillisecond(render, 0.9, 1.1) - level) < 3.0);
        XSFLIB_CHECK(std::abs((end - start) - (tick_end - tick_start)) < kFrameSlack);
        XSFLIB_CHECK(std::ranges::min(MillisecondLevels(render, 2.02, 2.1)) >= level - 12.0);
    }
}

// The stops that wait for a short note at the loop's start and end still stop the notes that sound over them. The MIDI
// file has the tempo, the ticks and the loop of TestDseStopsAtLoopEdges's files. Key 60 plays for 2 MIDI ticks in the
// tick before the loop's start, at 0.979 s, and in the loop's last tick, at 1.979 s. Control change 120 follows each.
// Key 64 sounds over each stop: from 0.833 s to 1.25 s, and from 1.833 s to 2.25 s. Without the stops, it would sound
// on after the loop's start and after each jump. SquareFont releases a note at once. A stop that went missing would
// therefore change nothing else that TestDseStopsAtLoopEdges checks.
//
// The anchor is each console's model. MIDI's control change 120 stops the notes that still sound. Each render has to
// stay 60 dB below key 64's level from 40 ms after each stop until key 64 starts again: from 1.04 s to 1.8 s, and from
// 2.04 s and 3.04 s for 0.76 s. The 40 ms leave room for the depop ramp of AX on the Wii and for the release on the
// DS.
void TestDseStopsCutAtLoopEdges()
{
    seqlib::midi::FileBuilder file(480);
    seqlib::midi::TrackBuilder& track = file.AddTrack();
    track.Tempo(0, 1000000);
    track.Meta(480, 0x06, "loopStart");
    track.Meta(960, 0x06, "loopEnd");
    for (const uint32_t short_note : {470u, 950u})
    {
        track.NoteOn(short_note - 70, 0, 64, 127);
        track.NoteOff(short_note + 130, 0, 64);
        track.NoteOn(short_note, 0, 60, 127);
        track.NoteOff(short_note + 2, 0, 60);
        track.Control(short_note + 4, 0, 120, 0);
    }

    track.SetEnd(960);

    const std::vector<song::DryRender> renders = ConsoleRenders(StopsFile(file.Encode()), 3.9);

    for (const song::DryRender& render : renders)
    {
        const double level = LoudestMillisecond(render, 1.9, 1.95);
        for (const double after_stop : {1.04, 2.04, 3.04})
        {
            XSFLIB_CHECK(std::ranges::max(MillisecondLevels(render, after_stop, after_stop + 0.76)) < level - 60.0);
        }
    }
}

// A note that the MIDI file starts after control change 120, in the same tick of the song, starts after the stop and
// ends at its note-off. The MIDI file has the tempo and the ticks of TestDseStopsAtLoopEdges's files, without a loop: a
// MIDI tick lasts 2.08 ms, and a tick of the song 10 MIDI ticks. Key 60 plays at velocity 40 from MIDI tick 100 to 102,
// in tick 10 of the song, and control change 120 follows at MIDI tick 103. Key 60 then plays at velocity 127 from MIDI
// tick 105 to 200, and again from MIDI tick 480 to 570.
//
// The anchor is each console's model for the loud note's end. The end has to be as far from MIDI tick 200 as the other
// note's end from MIDI tick 570, within a frame. Before the fix, the note ended a tick late, 20.8 ms.
//
// The loud note's start comes from the converter, not from the MIDI file. MIDI tick 105 falls in tick 10. The song
// gives the quiet note a tick, and the stop waits for its end at tick 11. The loud note goes in after the stop, at tick
// 11. The test checks that start too, against the other note's start at tick 48: before the stop, the loud note would
// sound for one tick only.
void TestDseNoteAfterStop()
{
    seqlib::midi::FileBuilder file(480);
    seqlib::midi::TrackBuilder& track = file.AddTrack();
    track.Tempo(0, 1000000);
    track.NoteOn(100, 0, 60, 40);
    track.NoteOff(102, 0, 60);
    track.Control(103, 0, 120, 0);
    track.NoteOn(105, 0, 60, 127);
    track.NoteOff(200, 0, 60);
    track.NoteOn(480, 0, 60, 127);
    track.NoteOff(570, 0, 60);
    track.SetEnd(960);

    const std::vector<song::DryRender> renders = ConsoleRenders(StopsFile(file.Encode()), 1.6);

    constexpr double kMidiTick = 1.0 / 480.0;
    constexpr double kTick = 1.0 / 48.0;
    for (const song::DryRender& render : renders)
    {
        const double floor = LoudestMillisecond(render, 0.9, 1.3) - 6.0;
        const auto [late_start, late_end] = SoundsFrom(render, 0.15, 0.6, floor);
        const auto [start, end] = SoundsFrom(render, 0.9, 1.3, floor);
        XSFLIB_CHECK(std::abs((late_end - 200 * kMidiTick) - (end - 570 * kMidiTick)) < kFrameSlack);
        XSFLIB_CHECK(std::abs((late_start - 11 * kTick) - (start - 48 * kTick)) < kFrameSlack);
    }
}

// The engines that the mixer's switch offers to a sound of DSE.
void TestDseEngines()
{
    const DseFixture fixture = MakeDseFixture();
    const File& file = fixture.file;

    // The mixer's switch offers the engines of the later consoles and of the DS, and DSE only to a sound of DSE.
    XSFLIB_CHECK(!hokuto::edit::EngineRefused(file, format::Engine::kDse));
    for (const format::Engine engine : {format::Engine::kSwitch, format::Engine::kWiiU, format::Engine::k3ds,
                                        format::Engine::kWii, format::Engine::kDs})
    {
        XSFLIB_CHECK(!hokuto::edit::EngineRefused(file, engine));
    }
    XSFLIB_CHECK(hokuto::edit::EngineRefused(file, format::Engine::kGba) ==
                 "Can't play sounds of other consoles on the GBA engine.");
    XSFLIB_CHECK(hokuto::edit::EngineRefused(TestFile(sar::Flavor::kNx), format::Engine::kDse) ==
                 "Can't play sounds of other consoles on the DSE engine.");
}

// The reader plays a sound of DSE on the engine of another console.
void TestDseReader()
{
    const DseFixture fixture = MakeDseFixture();
    const File& file = fixture.file;

    // The reader plays the sound's conversion on another console's engine, and the mixer's mutes follow its tracks.
    using hokuto::song::SequenceReader;
    const std::shared_ptr<const song::DseSet> set =
        song::LoadDseSet(format::ExportArchive(file), ntdlib::dse::Build::kLater, {});
    SequenceReader reader;
    reader.Request(set, 0,
                   [&file]
                   {
                       const hokuto::edit::OtherConsoleSong converted =
                           hokuto::edit::ForEngine(file, 0, format::Engine::kWiiU);
                       return SequenceReader::EngineSound{
                           .played = song::LoadArchive(format::ExportArchive(converted.file), "test")};
                   });
    std::optional<SequenceReader::Result> read;
    read = TakeRead(reader);
    SEQLIB_REQUIRE(read && read->sequence && read->dse == set && read->engine_sequence && read->engine);
    CheckDseNotes(TimedNotes(*read->engine_sequence));
    const song::TracksOfNumbers tracks = song::TracksOfConversion(*read->sequence, *read->engine_sequence);
    XSFLIB_CHECK(tracks[1].any());

    // The DS's engine plays the conversion in the same way.
    reader.Request(set, 0,
                   [&file]
                   {
                       const hokuto::edit::OtherConsoleSong converted =
                           hokuto::edit::ForEngine(file, 0, format::Engine::kDs);
                       XSFLIB_CHECK(converted.file.engine == format::Engine::kDs);
                       SequenceReader::EngineSound sound;
                       sound.played = song::LoadDsArchive(format::ExportArchive(converted.file));
                       return sound;
                   });
    read.reset();
    read = TakeRead(reader);
    SEQLIB_REQUIRE(read && read->sequence && read->dse == set && read->engine_sequence && read->engine &&
                   read->engine->played.Ds());
    CheckDseNotes(TimedNotes(*read->engine_sequence));
    XSFLIB_CHECK(song::TracksOfConversion(*read->sequence, *read->engine_sequence)[1].any());

    // A conversion that fails leaves the sound on DSE, with the conversion's message.
    reader.Request(set, 0, []() -> SequenceReader::EngineSound { throw std::invalid_argument("No conversion."); });
    read.reset();
    read = TakeRead(reader);
    SEQLIB_REQUIRE(read && read->sequence);
    XSFLIB_CHECK(read->engine_error == "No conversion." && !read->engine && !read->engine_sequence);
}

// A sequence of `timebase` ticks a quarter note, with notes at the ticks and keys of each numbered track.
song::Sequence SongOfNotes(int timebase,
                           std::initializer_list<std::pair<int, std::vector<std::pair<uint32_t, uint8_t>>>> tracks)
{
    song::Sequence sequence;
    sequence.timebase = timebase;
    for (const auto& [number, notes] : tracks)
    {
        song::Track track;
        track.number = number;
        for (const auto& [start, key] : notes)
        {
            track.notes.push_back(song::Note{.start = start, .key = key});
        }
        sequence.tracks.push_back(std::move(track));
    }

    return sequence;
}

// The tracks of a conversion match the tracks of the source by their notes, in quarter notes: a source's track without
// notes matches none, a track of two channels matches two, and tracks that play the same notes match one each. A
// conversion's track that shares no note matches none.
void TestTracksOfConversion()
{
    const song::Sequence shown = SongOfNotes(24, {{0, {{0, 60}, {24, 62}}},
                                                  {1, {}},
                                                  {2, {{0, 40}, {12, 41}}},
                                                  {3, {{0, 72}, {48, 74}}},
                                                  {4, {{0, 72}, {48, 74}}},
                                                  {5, {{96, 50}}}});
    const song::Sequence played = SongOfNotes(48, {{0, {{0, 60}, {48, 62}}},
                                                   {1, {{0, 40}}},
                                                   {2, {{24, 41}}},
                                                   {3, {{0, 72}, {96, 74}}},
                                                   {4, {{0, 72}, {96, 74}}},
                                                   {5, {{192, 50}}},
                                                   {6, {{0, 90}}},
                                                   {7, {}}});
    const song::TracksOfNumbers tracks = song::TracksOfConversion(shown, played);
    XSFLIB_CHECK(tracks[0].to_ullong() == 1 << 0);
    XSFLIB_CHECK(tracks[1].none());
    XSFLIB_CHECK(tracks[2].to_ullong() == (1 << 1 | 1 << 2));
    XSFLIB_CHECK(tracks[3].to_ullong() == 1 << 3);
    XSFLIB_CHECK(tracks[4].to_ullong() == 1 << 4);
    XSFLIB_CHECK(tracks[5].to_ullong() == 1 << 5);
    for (std::size_t i = 6; i < tracks.size(); i++)
    {
        XSFLIB_CHECK(tracks[i].none());
    }

    // A conversion that starts its notes up to a few ticks early. Track 7 plays 24 ticks after track 6, and track 8
    // echoes track 6 two ticks after it. Each track of the conversion is nearest the track it comes from. A note more
    // than an eighth of a quarter note off, or with another key, matches no track.
    const song::Sequence moved_from = SongOfNotes(48, {{6, {{96, 60}, {120, 62}, {144, 64}}},
                                                       {7, {{120, 60}, {144, 62}, {168, 64}}},
                                                       {8, {{98, 60}, {122, 62}, {146, 64}}}});
    const song::Sequence moved = SongOfNotes(48, {{0, {{95, 60}, {119, 62}, {142, 64}}},
                                                  {1, {{118, 60}, {143, 62}, {167, 64}}},
                                                  {2, {{98, 60}, {122, 62}, {145, 64}}},
                                                  {3, {{180, 64}}},
                                                  {4, {{96, 61}}}});
    const song::TracksOfNumbers moved_tracks = song::TracksOfConversion(moved_from, moved);
    XSFLIB_CHECK(moved_tracks[6].to_ullong() == 1 << 0);
    XSFLIB_CHECK(moved_tracks[7].to_ullong() == 1 << 1);
    XSFLIB_CHECK(moved_tracks[8].to_ullong() == 1 << 2);

    // A song of DSE can number its tracks past 15, and past 31. Tracks 17, 33 and 254 keep places apart from track 1.
    const song::Sequence many = SongOfNotes(48, {{1, {{0, 60}}}, {17, {{0, 70}}}, {33, {{0, 80}}}, {254, {{0, 90}}}});
    const song::Sequence many_played =
        SongOfNotes(48, {{0, {{0, 60}}}, {1, {{0, 70}}}, {2, {{0, 80}}}, {3, {{0, 90}}}});
    const song::TracksOfNumbers many_tracks = song::TracksOfConversion(many, many_played);
    XSFLIB_CHECK(many_tracks[1].to_ullong() == 1 << 0);
    XSFLIB_CHECK(many_tracks[17].to_ullong() == 1 << 1);
    XSFLIB_CHECK(many_tracks[33].to_ullong() == 1 << 2);
    XSFLIB_CHECK(many_tracks[254].to_ullong() == 1 << 3);
}

// The reader returns a song of the GBA and its conversion for the engine of each later console. Each track of the song
// has a track of the conversion, at the same quarter notes with the same keys. A conversion that fails leaves the song,
// with the conversion's message.
void TestGbaOnEngines()
{
    using hokuto::song::SequenceReader;

    const std::vector<uint8_t> bytes = GbaCart();
    const File file = format::ImportGbaRom(bytes);
    const std::shared_ptr<const song::GbaRom> rom = song::LoadGbaRom(bytes);
    const auto wait = [](SequenceReader& reader)
    {
        std::optional<SequenceReader::Result> read;
        read = TakeRead(reader);
        return read;
    };

    for (const format::Engine engine :
         {format::Engine::kSwitch, format::Engine::kWiiU, format::Engine::k3ds, format::Engine::kWii})
    {
        SequenceReader reader;
        reader.Request(rom, 0,
                       [&file, engine]
                       {
                           hokuto::edit::OtherConsoleSong converted = hokuto::edit::ForEngine(file, 0, engine);
                           const std::vector<uint8_t> built = format::ExportArchive(converted.file);
                           if (engine == format::Engine::kWii)
                           {
                               return SequenceReader::EngineSound{
                                   .played = song::LoadWiiArchive(built, "test", ntdlib::rvl::snd::kRsarOptions),
                                   .wii_build = format::BuildOfWiiArchive(*converted.file.native)};
                           }
                           return SequenceReader::EngineSound{.played = song::LoadArchive(built, "test")};
                       });
        const std::optional<SequenceReader::Result> read = wait(reader);
        SEQLIB_REQUIRE(read && read->sequence && read->gba == rom && read->engine_sequence && read->engine);
        XSFLIB_CHECK(read->engine_error.empty());

        const song::Sequence& shown = *read->sequence;
        const song::Sequence& played = *read->engine_sequence;
        const song::TracksOfNumbers tracks = song::TracksOfConversion(shown, played);
        XSFLIB_CHECK(tracks[0].any() && tracks[1].any() && (tracks[0] & tracks[1]).none());
        for (const song::Track& track : shown.tracks)
        {
            const auto first =
                std::ranges::find_if(played.tracks, [&](const song::Track& other)
                                     { return tracks[track.number].test(static_cast<std::size_t>(other.number)); });
            SEQLIB_REQUIRE(first != played.tracks.end());
            for (const song::Note& note : track.notes)
            {
                const uint32_t tick =
                    note.start * static_cast<uint32_t>(played.timebase) / static_cast<uint32_t>(shown.timebase);
                XSFLIB_CHECK(std::ranges::any_of(first->notes, [&](const song::Note& other)
                                                 { return other.start == tick && other.key == note.key; }));
            }
        }
    }

    SequenceReader reader;
    reader.Request(rom, 0, []() -> SequenceReader::EngineSound { throw std::invalid_argument("No conversion."); });
    const std::optional<SequenceReader::Result> read = wait(reader);
    SEQLIB_REQUIRE(read && read->sequence);
    XSFLIB_CHECK(read->engine_error == "No conversion." && !read->engine && !read->engine_sequence);
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("other_console_gba_dse",
                                    []
                                    {
                                        TestGba();
                                        TestGbaQuietRefusal();
                                        TestGbaLevels();
                                        TestGbaChannelPool();
                                        TestGbaPsgTails();
                                        TestDseToConsoles();
                                        TestDseLevels();
                                        TestDseRegionAbove127OnTheWii();
                                        TestDseBalanceOnTheDs();
                                        TestDseSilentRelease();
                                        TestDseVolumeLfo();
                                        TestDseStopsAtLoopEdges();
                                        TestDseStopsCutAtLoopEdges();
                                        TestDseNoteAfterStop();
                                        TestDseEngines();
                                        TestDseReader();
                                        TestTracksOfConversion();
                                        TestGbaOnEngines();
                                    });
}
