// SPDX-License-Identifier: MIT

// Tests the notes that a bank plays without the pitch bend. A SoundFont voice whose modulators leave the pitch wheel
// without effect on the pitch follows sections 8.2, 8.4.10 and 9.5.1 of the SoundFont 2.04 specification
// (edit::SoundFontFollowsPitchWheel). A bank of such a SoundFont lists those notes and warns of them
// (edit::BankOfSoundFont). A song of a MIDI file holds its bend at 0 for them (MidiOptions::unbent). A GBA song whose
// sample of fixed pitch plays under a bend goes to each other console with the pitch and the length that agblib's
// mp2k::ArchivePlayer gives it on the GBA.

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "agblib/mp2k/song.h"
#include "agblib/testing/mp2k_cart.h"
#include "ntdlib/commands/sequence.h"
#include "ntdlib/commands/units.h"
#include "ntdlib/sar/formats.h"
#include "seqlib/midi/builder.h"
#include "seqlib/sf2/soundfont.h"
#include "seqlib/sf2/writer.h"
#include "xsflib/testing/check.h"

#include "edit/midi_songs.h"
#include "edit/sound_font_banks.h"
#include "edit/sound_font_voices.h"
#include "midi_test_support.h"
#include "other_console_fixtures.h"
#include "synth/sound_font.h"

namespace
{

namespace midi = seqlib::midi;
namespace sf2 = seqlib::sf2;
namespace synth = hokuto::synth;
using hokuto::edit::MidiOptions;
using hokuto::edit::MidiSong;
using hokuto::edit::SongOfMidi;
using hokuto::edit::UnbentNotes;
using hokuto::testing::OfKind;
using hokuto::testing::Timed;
using hokuto::testing::TrackAt;
using ntdlib::commands::Kind;
using ntdlib::commands::kOne;

// The default modulator from the pitch wheel to the fine tuning (section 8.4.10), with `amount` and `transform`.
sf2::Modulator WheelModulator(int16_t amount, uint16_t transform = sf2::kLinear)
{
    return {sf2::kSrcPitchWheel, sf2::kFineTune, amount, sf2::kSrcPitchWheelSensitivity, transform};
}

// A SoundFont of one sample and six presets, preset p playing instrument p:
// 0. A zone without modulators: the default modulator moves the pitch.
// 1. A zone whose modulator from the pitch wheel has an amount of 0. It takes the place of the default modulator.
// 2. A global zone with that modulator, and a zone with the default modulator's amount. The zone's modulator takes the
//    place of the global zone's.
// 3. A zone whose modulator from the pitch wheel has an amount of 0 and another transform: absolute value. The two
//    aren't identical, and the default modulator stays.
// 4. Instrument 1's zone, under a preset zone that adds 6400 cents to the modulator from the pitch wheel.
// 5. Instrument 1's zone with a modulator from CC1 to the fine tuning.
sf2::SoundFont WheelFont()
{
    using G = sf2::Generator;
    constexpr uint16_t kAbsolute = 2;
    const auto zone = [](std::vector<sf2::Modulator> modulators)
    {
        return sf2::Zone{{G::Value(sf2::kSampleModes, 1), G::Value(sf2::kSampleId, 0)}, std::move(modulators)};
    };

    sf2::SoundFont font;
    sf2::Sample sample;
    sample.name = "square";
    sample.sample_rate = 22050;
    sample.loop_start = 0;
    sample.loop_end = 64;
    for (int i = 0; i < 64; ++i)
    {
        sample.data.push_back(static_cast<int16_t>(i < 32 ? 8000 : -8000));
    }
    font.samples.push_back(sample);

    font.instruments.push_back({"default", {zone({})}});
    font.instruments.push_back({"off", {zone({WheelModulator(0)})}});
    font.instruments.push_back({"global off", {{{}, {WheelModulator(0)}}, zone({WheelModulator(12700)})}});
    font.instruments.push_back({"other transform", {zone({WheelModulator(0, kAbsolute)})}});
    font.instruments.push_back({"off, preset adds", {zone({WheelModulator(0)})}});
    font.instruments.push_back(
        {"off, mod wheel", {zone({WheelModulator(0), {sf2::kSrcModWheel, sf2::kFineTune, 100, 0, sf2::kLinear}})}});
    for (uint16_t p = 0; p < 6; ++p)
    {
        std::vector<sf2::Modulator> modulators;
        if (p == 4)
        {
            modulators.push_back(WheelModulator(6400));
        }

        font.presets.push_back(
            {"preset " + std::to_string(p), p, 0, {{{G::Value(sf2::kInstrument, p)}, std::move(modulators)}}});
    }

    return font;
}

// The pitch wheel moves the pitch of a voice unless a modulator of its zone with the default modulator's sources,
// destination and transform takes the default's place with an amount of 0. A preset's identical modulator adds its
// amount (section 9.5.1). A modulator of another source leaves the pitch wheel without effect.
void TestFollowsPitchWheel()
{
    const synth::SoundFontData font = synth::ReadSoundFont(sf2::Write(WheelFont()));

    std::vector<bool> follows;
    for (const synth::PresetRecord& preset : font.presets)
    {
        const std::vector<synth::VoiceSetup> voices = synth::VoicesFor(font, preset, 60, 100);
        SEQLIB_REQUIRE(voices.size() == 1);
        follows.push_back(hokuto::edit::SoundFontFollowsPitchWheel(voices[0]));
    }

    XSFLIB_CHECK((follows == std::vector<bool>{true, false, true, true, true, false}));
}

// A bank of the SoundFont lists the notes of presets 1 and 5 at every key and velocity, and warns of them at the 256
// keys. Its regions still follow the pitch bend.
void TestBankListsUnbentNotes()
{
    const hokuto::edit::SoundFontBank bank =
        hokuto::edit::BankOfSoundFont(sf2::Write(WheelFont()), sar::Flavor::kCafe, hokuto::edit::kEveryMidiBank);

    XSFLIB_CHECK(bank.unbent.size() == 256);
    for (int key = 0; key < 128; ++key)
    {
        for (const int program : {1, 5})
        {
            const auto found = bank.unbent.find({program, key});
            XSFLIB_CHECK(found != bank.unbent.end() && found->second.all());
        }
    }

    XSFLIB_CHECK(bank.left_out.at(std::string(hokuto::edit::kPitchWheelOff)) == 256);
    XSFLIB_CHECK(std::ranges::count(bank.warnings, "Ignored at 256 keys: pitch wheel turned off.") == 1);
}

// A MIDI file at 480 ticks a quarter note on one channel, with a bend range of 12 semitones. Program 1 plays key 36
// without the bend, and program 0 plays with it. In MIDI ticks:
// - 0: a bend of +4,096 (half the range), and a note of program 0 to 240.
// - 480: a note of program 1 to 600. No other note sounds, and the bend holds at 0.
// - 720: a bend of -4,096 while the bend holds. It stays out.
// - 960: a note of program 0 to 1,200. It takes the bend of -4,096.
// - 1,200: a note of program 1 to 1,320. The bend holds at 0 again.
// - 1,440: a note of program 1 to 1,920. The bend still holds at 0.
// - 1,680: a note of program 0 to 1,800, while the note of program 1 sounds. It takes the bend, and the note of program
//   1 bends with it.
// With `loop`, the loop runs from 1,440 to 1,920.
std::vector<uint8_t> BentFile(bool loop)
{
    midi::FileBuilder file(480);
    midi::TrackBuilder& conductor = file.AddTrack();
    conductor.Tempo(0, 500000);
    if (loop)
    {
        conductor.Meta(1440, 0x06, "loopStart");
        conductor.Meta(1920, 0x06, "loopEnd");
    }

    midi::TrackBuilder& track = file.AddTrack();
    const auto note = [&track](uint32_t tick, int program, int key, uint32_t length)
    {
        track.Program(tick, 0, program);
        track.NoteOn(tick, 0, key, 100);
        track.NoteOff(tick + length, 0, key);
    };
    track.BendRange(0, 0, 12);
    track.PitchBend(0, 0, 8192 + 4096);
    note(0, 0, 60, 240);
    note(480, 1, 36, 120);
    track.PitchBend(720, 0, 8192 - 4096);
    note(960, 0, 62, 240);
    note(1200, 1, 36, 120);
    note(1440, 1, 36, 480);
    note(1680, 0, 64, 120);

    return file.Encode();
}

// The pitch bends of the track that starts at label `label` of `song`, at their ticks from the label.
std::vector<Timed> BendsOf(const MidiSong& song, const std::string& label = "SMF_bent_Track_0")
{
    return OfKind(TrackAt(song.timeline, label), Kind::kPitchBend);
}

// A bend of `value` in the song's units at `tick`.
Timed BendAt(uint32_t tick, int64_t value)
{
    return {tick, Kind::kPitchBend, 0, 0, value, 0};
}

// The song holds the bend at 0 from each note of program 1 that starts while no other note sounds, up to the next note
// of program 0. That note takes the bend that the MIDI file sets there. The note of program 1 that sounds when a note
// of program 0 starts bends with it, and the warnings count it. Without the notes, the song keeps the MIDI file's
// bends.
void TestHeldBends()
{
    UnbentNotes unbent;
    unbent[{1, 36}].set();
    const std::vector<uint8_t> bytes = BentFile(false);
    constexpr int64_t kHalf = kOne / 2;

    const MidiSong plain = SongOfMidi(bytes, "bent");
    const MidiSong held = SongOfMidi(bytes, "bent", {.unbent = &unbent});

    XSFLIB_CHECK((BendsOf(plain) == std::vector<Timed>{BendAt(0, kHalf), BendAt(72, -kHalf)}));
    XSFLIB_CHECK((BendsOf(held) == std::vector<Timed>{BendAt(0, kHalf), BendAt(48, 0), BendAt(96, -kHalf),
                                                      BendAt(120, 0), BendAt(168, -kHalf)}));
    const std::string warning =
        "1 fixed-pitch note sounds under a pitch bend with other notes on its track. It bends with them.";
    XSFLIB_CHECK(std::ranges::count(held.warnings, warning) == 1);
    XSFLIB_CHECK(std::ranges::count(plain.warnings, warning) == 0);
}

// With the loop, the loop's first note, of program 1 at 1,440, gets a bend of 0 at the loop's start, after the loop's
// label. The bend before it is 0 already, but each pass after the first arrives with the bend of the note of program 0
// at the loop's end.
void TestLoopBends()
{
    UnbentNotes unbent;
    unbent[{1, 36}].set();
    constexpr int64_t kHalf = kOne / 2;

    const MidiSong held = SongOfMidi(BentFile(true), "bent", {.unbent = &unbent});

    XSFLIB_CHECK((BendsOf(held) == std::vector<Timed>{BendAt(0, kHalf), BendAt(48, 0), BendAt(96, -kHalf),
                                                      BendAt(120, 0), BendAt(144, 0), BendAt(168, -kHalf)}));
    XSFLIB_CHECK((BendsOf(held, "SMF_bent_Track_0_LoopStart") == std::vector<Timed>{BendAt(0, 0), BendAt(24, -kHalf)}));
}

// Upward crossings of `render`'s left side from `start` to `end` seconds, a second, with a hysteresis of 0.01 of full
// scale.
double CrossingsPerSecond(const song::DryRender& render, double start, double end)
{
    constexpr float kHysteresis = 0.01F;
    const auto first = static_cast<std::size_t>(start * render.rate);
    const auto last = std::min(static_cast<std::size_t>(end * render.rate), render.samples.size() / 2);
    int crossings = 0;
    bool high = render.samples[2 * first] > 0.0F;
    for (std::size_t frame = first; frame < last; ++frame)
    {
        const float sample = render.samples[2 * frame];
        if (!high && sample > kHysteresis)
        {
            ++crossings;
            high = true;
        }
        else if (high && sample < -kHysteresis)
        {
            high = false;
        }
    }

    return crossings / (end - start);
}

// The time in seconds after which `render` stays under 0.001 of full scale on both sides, up to `end` seconds.
double SoundsUntil(const song::DryRender& render, double end)
{
    constexpr float kFloor = 0.001F;
    std::size_t frames = std::min(static_cast<std::size_t>(end * render.rate), render.samples.size() / 2);
    while (frames > 0 && std::abs(render.samples[2 * frames - 1]) < kFloor &&
           std::abs(render.samples[2 * frames - 2]) < kFloor)
    {
        --frames;
    }

    return static_cast<double>(frames) / render.rate;
}

// A cartridge of an MP2K song at 150 beats a minute. Voice 0 plays a square of 32 points a period, 8,192 points long
// without a loop, at the mixer's rate of 13,379 Hz whatever the key (kVoiceFixed): 418 Hz for 0.61 s. Voice 1 plays a
// looped saw of 64 points a period at 13,379 Hz for key 60. The song's track sets a bend range of 12 semitones and a
// bend of 6 semitones. It plays key 60 on voice 0 for 96 ticks (1.6 s), and at tick 144 (2.4 s) key 60 on voice 1 for
// 24 ticks.
std::vector<uint8_t> FixedVoiceCart()
{
    namespace mp2k_cart = agblib::testing::mp2k_cart;
    using enum agblib::mp2k::Command;

    std::vector<int8_t> square(8192);
    for (std::size_t i = 0; i < square.size(); ++i)
    {
        square[i] = static_cast<int8_t>((i / 16) % 2 == 0 ? 100 : -100);
    }

    mp2k_cart::Cart cart;
    const uint32_t voices =
        cart.VoiceGroup({{0, mp2k_cart::Cart::Voice(agblib::mp2k::kVoiceFixed, cart.Wave(square, 13379))},
                         {1, mp2k_cart::Cart::Voice(0, cart.Wave(mp2k_cart::Saw(), 13379, 0))}});
    mp2k_cart::Track track;
    track.Cmd(kCmdTempo, 75).Cmd(kCmdVoice, 0).Cmd(kCmdVol, 100).Cmd(kCmdBendR, 12).Cmd(kCmdBend, 0x40 + 32);
    track.Note(96, 60, 100).Wait(144).Cmd(kCmdVoice, 1).Note(24, 60, 100).Wait(48).Fine();
    cart.Song({track}, voices);

    return hokuto::testing::RomBytes(cart.ToRom());
}

// On the GBA (agblib's mp2k::ArchivePlayer), the sample of fixed pitch ignores the bend: it plays at 418 Hz and ends
// after 0.61 s. The saw plays 6 semitones up. On each other console, the song's conversion has to play the sample at
// the GBA's pitch, within 2 %, and end it within 20 ms of the GBA's end. The saw has to play at the GBA's pitch within
// 2 %. Before the bend held, the sample played 6 semitones up and ended after 0.43 s.
void TestGbaFixedVoiceUnderBend()
{
    constexpr double kSeconds = 3.0;
    const std::vector<uint8_t> bytes = FixedVoiceCart();
    const File file = format::ImportGbaRom(bytes);
    const song::DryRender gba = DryRenderOf(song::LoadGbaRom(bytes), kSeconds);
    const double fixed_pitch = CrossingsPerSecond(gba, 0.05, 0.35);
    const double fixed_end = SoundsUntil(gba, 2.3);
    const double saw_pitch = CrossingsPerSecond(gba, 2.45, 2.75);
    XSFLIB_CHECK(std::abs(fixed_pitch - 13379.0 / 32.0) < 5.0);
    XSFLIB_CHECK(std::abs(fixed_end - 8192.0 / 13379.0) < 0.02);
    XSFLIB_CHECK(std::abs(saw_pitch - 13379.0 / 64.0 * std::sqrt(2.0)) < 5.0);

    std::vector<song::DryRender> renders;
    for (const sar::Flavor to : {sar::Flavor::kCafe, sar::Flavor::kNx, sar::Flavor::kCtr})
    {
        renders.push_back(DryRenderOf(ArchiveOf(hokuto::edit::ForOtherConsole(file, 0, to).file), kSeconds));
    }
    const File wii = hokuto::edit::FoldTimelines(hokuto::edit::ForWii(file, 0).file);
    renders.push_back(DryRenderOf(WiiArchiveOf(wii), kSeconds));
    renders.push_back(
        DryRenderOf(song::LoadDsArchive(format::ExportArchive(hokuto::edit::ForDs(file, 0).file)), kSeconds));

    for (const song::DryRender& render : renders)
    {
        XSFLIB_CHECK(std::abs(CrossingsPerSecond(render, 0.05, 0.35) / fixed_pitch - 1.0) < 0.02);
        XSFLIB_CHECK(std::abs(SoundsUntil(render, 2.3) - fixed_end) < 0.02);
        XSFLIB_CHECK(std::abs(CrossingsPerSecond(render, 2.45, 2.75) / saw_pitch - 1.0) < 0.02);
    }
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("fixed_pitch",
                                    []
                                    {
                                        TestFollowsPitchWheel();
                                        TestBankListsUnbentNotes();
                                        TestHeldBends();
                                        TestLoopBends();
                                        TestGbaFixedVoiceUnderBend();
                                    });
}
