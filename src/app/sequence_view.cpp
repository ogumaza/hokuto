// SPDX-License-Identifier: MIT

#include "app/sequence_view.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "agblib/agb/gba.h"
#include "agblib/mp2k/sequencer.h"

#include "app/key_edits.h"
#include "app/list_edits.h"
#include "app/theme.h"
#include "app/time_text.h"
#include "app/transport.h"
#include "app/widgets.h"
#include "edit/mix.h"
#include "song/driver.h"

namespace hokuto::app
{
namespace
{

// Parts start and end on beats, or on bars while bars show. Eight beats without a note, two bars of 4/4, start a new
// part.
constexpr int kPartGap = 8;

// The level in dB of a track's send, from 0 to 255. nn::atk takes the send's fraction of 127 as its gain. The level is
// therefore 20 log10(send / 127).
float SendLevel(int send)
{
    if (send <= 0)
    {
        return kSilence;
    }

    return 20.0f * std::log10(static_cast<float>(send) / 127.0f);
}

// The timing of the song: the timebase, the tempos, the bars, the length and the loop.
void SetSongTiming(SongView& view, const song::Sequence& sequence)
{
    view.ticks_per_quarter = sequence.timebase;
    view.tempo = song::TempoAt(sequence, 0);
    // MusicPlayer2000 starts a song at kDefaultTempo, counted in frames of 60 Hz. The GBA runs its frames at
    // kFrameRate. The GBA's other drivers count their tempos the same way (song::DriverRules::StartTempoBpm).
    const std::optional<double> driver_start =
        sequence.driver ? sequence.driver->StartTempoBpm() : std::optional<double>();
    view.starting_tempo = sequence.gba   ? agblib::mp2k::kDefaultTempo * agblib::agb::kFrameRate / 60.0
                          : driver_start ? *driver_start * agblib::agb::kFrameRate / 60.0
                                         : view.starting_tempo;
    view.beats_per_bar = kBeatsPerBar;
    view.length = static_cast<int32_t>(std::min<uint32_t>(sequence.length, std::numeric_limits<int32_t>::max()));
    if (sequence.loop)
    {
        view.loop_start = static_cast<int32_t>(std::min<uint32_t>(sequence.loop->start, view.length));
        view.loop_end = static_cast<int32_t>(std::min<uint32_t>(sequence.loop->end, view.length));
    }
    for (const song::Tempo& tempo : sequence.tempo)
    {
        const auto tick = static_cast<int32_t>(std::min<uint32_t>(tempo.tick, std::numeric_limits<int32_t>::max()));
        view.tempo_changes.push_back({tick, tempo.bpm});
    }
}

// Splits each track into parts, and counts the places that play each subroutine.
std::map<uint32_t, int> PlaysOfCalls(const song::Sequence& sequence, int grid,
                                     std::vector<std::vector<song::Part>>& parts)
{
    std::map<uint32_t, int> plays = sequence.calls;
    std::map<uint32_t, int> shown;
    for (const song::Track& track : sequence.tracks)
    {
        parts.push_back(song::SplitParts(sequence, track, grid, kPartGap));
        for (const song::Part& part : parts.back())
        {
            if (part.call)
            {
                shown[*part.call]++;
            }
        }
    }
    for (const auto& [offset, count] : shown)
    {
        plays[offset] = std::max(plays[offset], count);
    }

    return plays;
}

// The view of one part of a track.
PartView MakePartView(const song::Part& part, const song::Track& track, const std::map<uint32_t, std::string>& labels,
                      std::size_t shared, const std::map<uint32_t, int>& plays)
{
    PartView part_view;
    part_view.start = static_cast<int32_t>(part.start);
    part_view.length = static_cast<int32_t>(part.end - part.start);
    part_view.first = part.first;
    part_view.unstarted_first = part.unstarted_first;
    for (std::size_t n = part.first; n < part.first + part.count; n++)
    {
        const song::Note& note = track.notes[n];
        part_view.notes.push_back(
            {static_cast<int32_t>(note.start - part.start), static_cast<int32_t>(note.length), note.key, note.cut});
        part_view.psg = part_view.psg || note.psg != 0;
    }
    for (std::size_t n = part.unstarted_first; n < part.unstarted_first + part.unstarted_count; n++)
    {
        const song::Note& note = track.unstarted[n];
        part_view.unstarted.push_back(
            {static_cast<int32_t>(note.start - part.start), static_cast<int32_t>(note.length), note.key, false});
        part_view.psg = part_view.psg || note.psg != 0;
    }
    if (part.call)
    {
        part_view.name = SubroutineName(labels, shared, *part.call);
        part_view.linked = plays.at(*part.call) > 1;
    }

    return part_view;
}

// The view of one track and its parts.
TrackView MakeTrackView(const song::Track& track, const std::vector<song::Part>& parts,
                        const std::map<uint32_t, std::string>& labels, std::size_t shared,
                        const std::map<uint32_t, int>& plays, bool sequence_ds)
{
    TrackView track_view;
    track_view.name = track.name;
    track_view.bank = track.bank;
    track_view.program = track.program;
    track_view.slot = track.program >= 0 && !track.notes.empty() ? track.notes.front().bank_slot : -1;
    track_view.rainbow_colour =
        theme::kTrackColours[static_cast<std::size_t>(track.number) % std::size(theme::kTrackColours)];
    track_view.colour = track_view.rainbow_colour;
    for (const std::vector<song::Note>* notes : {&track.notes, &track.unstarted})
    {
        for (const song::Note& note : *notes)
        {
            track_view.psg_channels |= note.psg != 0 ? static_cast<uint8_t>(1 << (note.psg - 1)) : 0;
            track_view.cut_notes += note.cut && !note.cut_by_lock ? 1 : 0;
            track_view.locked_notes += note.cut_by_lock ? 1 : 0;
        }
    }
    track_view.unstarted_notes = track.unstarted.size();
    track_view.copies = std::popcount(track.copies);
    // DSE runs on the DS too. Only its tracks name a driver's channel.
    track_view.ds = sequence_ds || track.channel >= 0;
    for (const song::Part& part : parts)
    {
        track_view.parts.push_back(MakePartView(part, track, labels, shared, plays));
    }

    return track_view;
}

// The variables of the song and the changes that set them.
void AddSongVariables(SongView& view, const song::Sequence& sequence)
{
    // The variables that a game can set, at the values that the sequence starts with.
    for (const song::Variable& variable : sequence.variables)
    {
        const auto start = sequence.start_values.find(variable.number);
        const int initial = song::StartingValue(sequence, variable.number);
        view.variables.push_back({.number = variable.number,
                                  .choices = variable.choices,
                                  .written = variable.written,
                                  .start = start != sequence.start_values.end() ? start->second : initial,
                                  .initial = initial});
    }

    // The changes, each at its place in the arrangement, and the variables that they can set.
    for (const song::VariableChange& change : sequence.changes)
    {
        view.changes.push_back({change.time, change.variable, change.value, song::TickOfMs(sequence, change.time)});
        AddEveryTrackVariable(view, change.variable, sequence.start_values);
    }
    for (const auto& [number, value] : sequence.start_values)
    {
        AddEveryTrackVariable(view, number, sequence.start_values);
    }
    for (const song::Variable& variable : sequence.read_variables)
    {
        view.read_variables.push_back({.number = variable.number,
                                       .choices = variable.choices,
                                       .initial = song::StartingValue(sequence, variable.number)});
    }
}

} // namespace

void AddEveryTrackVariable(SongView& view, int number, const song::StartValues& values)
{
    const auto taken = [number](const VariableView& variable)
    {
        return variable.number == number;
    };
    if (number < format::kFirstTrackVariable || number >= format::kStartVariables ||
        std::ranges::any_of(view.variables, taken))
    {
        return;
    }

    const auto found = values.find(number);
    const auto after = std::ranges::find_if(
        view.variables, [number](const VariableView& variable) { return variable.number > number; });
    view.variables.insert(after, {.number = number, .start = found != values.end() ? found->second : -1});
}

SongView MakeSongView(const song::Sequence& sequence, const std::map<uint32_t, std::string>& labels)
{
    SongView view;
    view.name = sequence.name;
    SetSongTiming(view, sequence);

    // Each track's parts, and how many places play each subroutine: the calls in the file that a sound reaches, or the
    // parts that show it, whichever is more. A call that runs more than once makes a part each time.
    const int grid = kShowBars ? view.beats_per_bar : 1;
    std::vector<std::vector<song::Part>> parts;
    const std::map<uint32_t, int> plays = PlaysOfCalls(sequence, grid, parts);

    // Each track takes the colour of its number. A track that comes or goes leaves the others' colours as they were.
    // The track's notes go into parts that the arrangement draws. A call's part takes the subroutine's name, and it's
    // linked when the subroutine plays from more than one place.
    const std::size_t shared = SharedLabelStart(labels);
    for (std::size_t i = 0; i < sequence.tracks.size(); i++)
    {
        const song::Track& track = sequence.tracks[i];
        view.tracks.push_back(MakeTrackView(track, parts[i], labels, shared, plays, sequence.ds));
        TrackView& shown = view.tracks.back();
        shown.start_muted =
            track.number >= 0 && track.number < 16 && (format::QuietedTracks(sequence.start) >> track.number & 1) != 0;
        if (const auto volume = sequence.start.track_volumes.find(static_cast<uint8_t>(track.number));
            track.number >= 0 && volume != sequence.start.track_volumes.end())
        {
            shown.start_volume = volume->second;
        }
        for (const format::StartVariable& variable : sequence.start.variables)
        {
            if (variable.track && *variable.track == track.number && variable.time == 0)
            {
                shown.start_variables[variable.variable] = variable.value;
            }
        }
    }
    ShowMixerAt(view, sequence, 0.0);
    AddSongVariables(view, sequence);

    return view;
}

void ShowMixerAt(SongView& view, const song::Sequence& sequence, double ticks)
{
    const auto tick = static_cast<uint32_t>(std::clamp(ticks, 0.0, static_cast<double>(sequence.length)));
    for (std::size_t i = 0; i < view.tracks.size() && i < sequence.tracks.size(); i++)
    {
        TrackView& shown = view.tracks[i];
        const auto show = [&](MixControl control, float& value)
        {
            if (!shown.held || shown.held->control != control)
            {
                value = ShownValue(control, song::MixAt(sequence.tracks[i], MixOf(control), tick),
                                   sequence.gba || sequence.driver != nullptr,
                                   sequence.driver ? sequence.driver->MostVolume(sequence.tracks[i].number) : 127);
            }
        };
        show(MixControl::kVolume, shown.volume);
        show(MixControl::kPan, shown.pan);
        show(MixControl::kSendA, shown.sends[0]);
        show(MixControl::kSendB, shown.sends[1]);
        show(MixControl::kSendC, shown.sends[2]);
    }
}

song::Mix MixOf(MixControl control)
{
    switch (control)
    {
    case MixControl::kVolume:
        return song::Mix::kVolume;
    case MixControl::kPan:
        return song::Mix::kPan;
    case MixControl::kSendA:
        return song::Mix::kSendA;
    case MixControl::kSendB:
        return song::Mix::kSendB;
    case MixControl::kSendC:
        break;
    }

    return song::Mix::kSendC;
}

int MixValue(MixControl control, float shown, bool gba, int most)
{
    // A level of minus infinity is a value of 0.
    double value = 0.0;
    if (control == MixControl::kPan)
    {
        value = static_cast<double>(shown) * (shown < 0.0f ? 64.0 : 63.0);
    }
    else if (shown > kSilence)
    {
        value = (control == MixControl::kVolume ? most : 127) *
                std::pow(10.0, static_cast<double>(shown) / (control == MixControl::kVolume && !gba ? 40.0 : 20.0));
    }

    const song::Mix setting = MixOf(control);
    const int highest = control == MixControl::kVolume && most != 127 ? most : edit::MixHighest(setting, gba);
    return static_cast<int>(std::clamp<double>(std::round(value), edit::MixLowest(setting), highest));
}

float ShownValue(MixControl control, int value, bool gba, int most)
{
    switch (control)
    {
    case MixControl::kVolume:
        return VolumeLevel(value, gba, most);
    case MixControl::kPan:
        return std::clamp(static_cast<float>(value) / (value < 0 ? 64.0f : 63.0f), -1.0f, 1.0f);
    default:
        return SendLevel(value);
    }
}

float VolumeLevel(int volume, bool gba, int most)
{
    if (volume <= 0)
    {
        return kSilence;
    }

    return (gba ? 20.0f : 40.0f) * std::log10(static_cast<float>(volume) / static_cast<float>(most));
}

} // namespace hokuto::app
