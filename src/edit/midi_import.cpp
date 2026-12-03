// SPDX-License-Identifier: MIT

// The import of a MIDI file as a song (SongOfMidi in edit/midi_songs.h): the MidiImport class and its steps, the
// joins of layers, and the writer of the song's code.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "ntdlib/commands/sequence.h"
#include "ntdlib/commands/units.h"
#include "ntdlib/sequence_export/filter.h"
#include "seqlib/midi/controllers.h"
#include "seqlib/midi/performance.h"
#include "seqlib/midi/reader.h"

#include "edit/converter.h"
#include "edit/midi_events.h"
#include "edit/midi_songs.h"
#include "edit/midi_songs_parts.h"
#include "format/file.h"
#include "format/kinds.h"

namespace hokuto::edit
{
namespace
{

using midi_songs_parts::Holds;
using midi_songs_parts::MidiTrack;
using midi_songs_parts::PlaceControlChange;
using midi_songs_parts::Placed;
using midi_songs_parts::PlaceNoteOff;
using midi_songs_parts::PlaceNoteOn;
using midi_songs_parts::PlacePitchBend;
using midi_songs_parts::PlaceProgramChange;
using midi_songs_parts::Setting;
using midi_songs_parts::StopsSounds;
using midi_songs_parts::TimeKeepingTempos;
using midi_songs_parts::WithUnbentNotes;
using ntdlib::commands::Command;
using ntdlib::commands::Kind;
using ntdlib::commands::kOne;
using ntdlib::commands::Sequence;

// The most tracks that a song of NintendoWare's engines has.
constexpr std::size_t kMostTracks = 16;

// The priority of every copy of a track (MidiOptions::second_channels). A track plays at 64 by default.
constexpr uint8_t kCopyPriority = 63;

// The timebase that a song without a timebase command plays at: NintendoWare's default.
constexpr uint32_t kDefaultTimebase = 48;

// The MIDI file's microseconds a quarter note before its first tempo event: 120 beats a minute.
constexpr uint32_t kDefaultTempo = seqlib::midi::kDefaultMicrosPerQuarter;

// The beats of a held note: ntdlib's kHeldTicks (nwsnd/sequence.h) at the default timebase. Such a note sounds until
// the game stops the sound.
constexpr uint32_t kHeldBeats = 200;

// The controller that RPG Maker reads as the start of the loop without a marker.
constexpr uint8_t kLoopStart = seqlib::midi::cc::kLoopStart;

// Joins the layers of `tracks`, channels of the MIDI file's tracks with `names`: a MIDI track named after an earlier
// one and " (layer n)" goes into the track of the earlier one. The joined track's commands keep the order of their
// ticks, the earlier track's first. A setting of a layer that only repeats the value that its track has there is left
// out. Returns the number of layers that joined.
std::size_t JoinLayers(std::vector<MidiTrack>& tracks, const std::vector<std::string>& names)
{
    std::size_t joined = 0;
    for (std::size_t t = 0; t < tracks.size();)
    {
        // The name of the track that the layer joins.
        const std::string& name = names[tracks[t].midi_track];
        const std::size_t open = name.rfind(" (layer ");
        const bool layer = open != std::string::npos && name.ends_with(')') && open + 9 < name.size() &&
                           std::all_of(name.begin() + static_cast<std::ptrdiff_t>(open + 8), name.end() - 1,
                                       [](char c) { return c >= '0' && c <= '9'; });
        const std::string first = layer ? name.substr(0, open) : std::string();
        const auto end = tracks.begin() + static_cast<std::ptrdiff_t>(t);
        const auto into = std::find_if(
            tracks.begin(), end, [&](const MidiTrack& track) { return layer && names[track.midi_track] == first; });
        if (into == end)
        {
            ++t;
            continue;
        }

        into->layers.emplace_back(tracks[t].midi_track, tracks[t].channel);
        into->layers.insert(into->layers.end(), tracks[t].layers.begin(), tracks[t].layers.end());
        std::vector<Placed> placed = std::move(into->placed);
        for (Placed command : tracks[t].placed)
        {
            command.layer = true;
            placed.push_back(std::move(command));
        }

        std::stable_sort(placed.begin(), placed.end(),
                         [](const Placed& a, const Placed& b) { return a.tick < b.tick; });
        std::map<std::pair<Kind, uint8_t>, int64_t> values;
        into->placed.clear();
        for (Placed& command : placed)
        {
            if (command.command.kind != Kind::kNote)
            {
                const auto [value, added] =
                    values.try_emplace(std::pair(command.command.kind, command.command.index), 0);
                if (!added && command.layer && value->second == command.command.value.value)
                {
                    continue;
                }

                value->second = command.command.value.value;
            }

            into->placed.push_back(std::move(command));
        }

        into->end = std::max(into->end, tracks[t].end);
        tracks.erase(end);
        ++joined;
    }

    return joined;
}

// Whether `track` plays a note.
bool PlaysNotes(const MidiTrack& track)
{
    return std::ranges::any_of(track.placed, [](const Placed& p) { return p.command.kind == Kind::kNote; });
}

// A setting of a channel in a track of the MIDI file (MidiImport::ShareChannelSettings).
struct SharedSetting
{
    std::size_t midi_track = 0;
    Placed placed;
};

// A command of a track, or a copy of a setting of another track of its channel.
struct Merged
{
    Placed placed;
    bool copy = false;
};

// The commands of `track` with `copies`, settings of other tracks of its channel in the order of their ticks. A copy
// from an earlier track of the MIDI file goes before the commands of `track` at its tick, and one from a later track
// after them.
std::vector<Merged> WithCopies(const MidiTrack& track, const std::vector<SharedSetting>& copies)
{
    std::vector<Merged> merged;
    std::size_t next = 0;
    for (const Placed& own : track.placed)
    {
        for (; next < copies.size() &&
               (copies[next].placed.tick < own.tick ||
                (copies[next].placed.tick == own.tick && copies[next].midi_track < track.midi_track));
             ++next)
        {
            merged.push_back({copies[next].placed, true});
        }

        merged.push_back({own, false});
    }

    for (; next < copies.size(); ++next)
    {
        merged.push_back({copies[next].placed, true});
    }

    return merged;
}

// The commands of `merged`, without a setting that repeats the value that the track has there where it or the setting
// before it is a copy. From the second pass of a loop that starts at MIDI tick `loop_start`, the track arrives at the
// loop's start with the values of the loop's end. The first setting of each kind at or after the loop's start therefore
// stays. A portamento's starting key acts on the next note alone, and always stays.
std::vector<Placed> WithoutRepeats(std::vector<Merged> merged, std::optional<uint64_t> loop_start)
{
    std::map<std::pair<Kind, uint8_t>, std::pair<int64_t, bool>> values;
    std::vector<Placed> placed;
    for (Merged& command : merged)
    {
        if (loop_start && command.placed.tick >= *loop_start)
        {
            values.clear();
            loop_start.reset();
        }

        const Command& setting = command.placed.command;
        if (setting.kind != Kind::kNote && setting.kind != Kind::kPortamentoFrom)
        {
            const auto [value, added] =
                values.try_emplace(std::pair(setting.kind, setting.index), setting.value.value, command.copy);
            if (!added && value->second.first == setting.value.value && (command.copy || value->second.second))
            {
                continue;
            }

            value->second = {setting.value.value, command.copy};
        }

        placed.push_back(std::move(command.placed));
    }

    return placed;
}

// `placed`, the commands of a track of MIDI's drum channel, with the notes that `pairs` names played by the program and
// the key of their pairing. A program change before such a note selects its program, and one after it selects the
// program of the file again for a note without a pairing. A program command of the file or of another track of the
// channel sets the file's program.
std::vector<Placed> WithDrumPairs(const std::vector<Placed>& placed, const format::MidiDrumNotes& pairs)
{
    std::vector<Placed> paired;
    int64_t file_program = 0;
    int64_t played_program = 0;
    for (Placed command : placed)
    {
        if (command.command.kind == Kind::kProgram)
        {
            file_program = command.command.value.value / kOne;
            played_program = file_program;
        }
        else if (command.command.kind == Kind::kNote)
        {
            const auto pair = pairs.find(command.command.key);
            const int64_t program = pair != pairs.end() ? pair->second.program : file_program;
            if (program != played_program)
            {
                paired.push_back({command.tick, Setting(Kind::kProgram, program * kOne), std::nullopt});
                played_program = program;
            }

            command.command.key = pair != pairs.end() ? static_cast<uint8_t>(pair->second.key) : command.command.key;
        }

        paired.push_back(std::move(command));
    }

    return paired;
}

// Writes the waits and the loop of one track's code (SongOfMidi). `loop` contains the start and the end of the loop in
// ticks of the song, and `label` the label of the track.
class TrackCode
{
public:
    TrackCode(LabelWriter& writer, const std::optional<std::pair<uint32_t, uint32_t>>& loop, const std::string& label)
        : writer_(writer), loop_(loop), label_(label)
    {
    }

    // Writes a wait from the current tick up to `to`, when `to` is later.
    void WaitTo(uint32_t to)
    {
        if (to > tick_)
        {
            writer_.Item(Setting(Kind::kWait, int64_t{to - tick_} * kOne));
            tick_ = to;
        }
    }

    // Writes the loop's start label and then its jump, each once, when it comes at or before `to`.
    void LoopTo(uint32_t to)
    {
        if (loop_ && !looped_ && loop_->first <= to)
        {
            WaitTo(loop_->first);
            writer_.Label(label_ + "_LoopStart");
            looped_ = true;
        }

        if (loop_ && !jumped_ && loop_->second <= to)
        {
            WaitTo(loop_->second);
            writer_.Item(Setting(Kind::kJump, 0), label_ + "_LoopStart");
            jumped_ = true;
        }
    }

    bool Jumped() const
    {
        return jumped_;
    }

    // The tick that the code has reached.
    uint32_t Tick() const
    {
        return tick_;
    }

private:
    LabelWriter& writer_;
    const std::optional<std::pair<uint32_t, uint32_t>>& loop_;
    const std::string& label_;
    uint32_t tick_ = 0;
    bool looped_ = false;
    bool jumped_ = false;
};

// The tracks of a MIDI file and the ports and channels whose events a track of the song takes (MidiImport::Sources).
struct TrackSources
{
    std::set<std::size_t> midi_tracks;
    std::set<std::pair<uint8_t, uint8_t>> channels;
};

// Reads a MIDI file into a song (SongOfMidi). Import runs the steps in order, and each step uses the members that the
// steps before it set.
class MidiImport
{
public:
    MidiImport(const seqlib::midi::File& file, const MidiOptions& options) : file_(file), options_(options)
    {
    }

    // The song, with `name` in its labels.
    MidiSong Import(const std::string& name);

    // The song's tracks as Import makes them, each with the tracks of the MIDI file and the ports and channels whose
    // events it takes (CopiedTracks).
    std::vector<TrackSources> Sources();

private:
    // The tracks of the song that hold low-pass control changes of a converter's MIDI file, the file's end, the loop's
    // start and end, and the tracks' names.
    void ScanFile();

    // Places the events of each channel in its track.
    void PlaceEvents();

    // Places `event` of track `t` of the MIDI file in the track of its channel.
    void PlaceEvent(std::size_t t, const seqlib::midi::Event& event);

    // Gives each track of a channel that two or more MIDI tracks play the settings of the channel's other tracks.
    void ShareChannelSettings();

    // Gives the notes of MIDI's drum channel the programs and keys of their pairings (MidiOptions::drum_notes).
    void PairDrumNotes();

    // Places the channel message `event` in `track` by its status: a note, a control change, a program change or a
    // pitch bend. `data` and `value` are the message's data bytes.
    void PlaceChannelMessage(MidiTrack& track, const seqlib::midi::Event& event, uint8_t status, uint8_t data,
                             uint8_t value);

    // Keeps the time signature or the marker of `event`, a meta event.
    void PlaceMeta(const seqlib::midi::Event& event);

    // Whether `tick` comes at or after the loop's end, with `ends_at_loop`.
    bool PastLoop(uint64_t tick) const;

    // Joins layers or leaves out channels where the file has more than 16.
    void LimitTracks();

    // Marks the notes that hold past the MIDI file's end.
    void MarkHeldNotes();

    // Leaves out the notes that never end.
    void DropEndlessNotes();

    // Holds the pitch bend at 0 for the notes that the bank plays without it (MidiOptions::unbent).
    void HoldUnbentBends();

    // Sets the song's first MIDI tick.
    void FindStart();

    // MIDI tick `tick` in the song's ticks.
    uint32_t Ticks(uint64_t tick) const;

    // Counts the events between two of the song's ticks, with `imports`.
    void CountMoved();

    // Sets the bar lines of the MIDI file.
    void FindBarLines();

    // Sets the bars of the song's hints.
    void AddBars();

    // Sets the loop in the song's ticks.
    void FindLoop();

    // Puts the tempo commands into the first track.
    void AddTempos();

    // The song's code: the header, then each track.
    Sequence WriteCode(const std::string& name);

    // The hints of track `t`'s blocks before the song's start.
    format::TrackHints OpeningHints(std::size_t t) const;

    // Writes the code of `track`, with `label`.
    void WriteTrack(LabelWriter& writer, const MidiTrack& track, const std::string& label);

    // The MIDI tick at which `placed`, a command of `track`, stops (MidiOptions::cuts): none for a command that isn't a
    // note, a note of a layer, or a note that the option doesn't name.
    std::optional<uint64_t> CutOf(const MidiTrack& track, const Placed& placed) const;

    // Adds the warnings that count what the song changed or left out.
    void AddWarnings();

    const seqlib::midi::File& file_;
    const MidiOptions& options_;
    MidiSong song_;
    std::map<std::string, std::size_t> left_out_;

    // The tracks, the tempo, the time signatures and the markers, in the order of the file.
    std::vector<MidiTrack> tracks_;
    std::map<std::pair<std::size_t, uint8_t>, std::size_t> track_of_;

    // The places in each track's commands of the settings of its channel: the commands of program changes, control
    // changes and pitch bends.
    std::vector<std::vector<std::size_t>> channel_settings_;

    std::vector<std::pair<uint64_t, uint32_t>> tempos_;
    std::vector<std::pair<uint64_t, std::pair<uint8_t, uint8_t>>> signatures_;
    std::vector<uint64_t> markers_;
    std::vector<std::string> names_;
    std::vector<uint8_t> ports_; // the MIDI port of each track of the MIDI file, from its first port meta event
    std::optional<uint64_t> loop_start_;
    std::optional<uint64_t> loop_end_;
    uint64_t file_end_ = 0;
    uint64_t midi_end_ = 0;
    bool exact_low_pass_ = false;

    // The song's first MIDI tick, the MIDI file's bar lines and the loop in the song's ticks.
    uint64_t start_ = UINT64_MAX;
    std::vector<uint64_t> lines_;
    std::optional<std::pair<uint32_t, uint32_t>> loop_;

    std::size_t endless_ = 0;
    std::size_t bent_ = 0; // the notes of MidiOptions::unbent that bend with other notes
    std::size_t biquad_values_ = 0;
    std::size_t outlasting_ = 0;
};

std::vector<TrackSources> MidiImport::Sources()
{
    ScanFile();
    PlaceEvents();
    LimitTracks();

    // A track takes the settings of every track of its port and channel (ShareChannelSettings).
    std::vector<TrackSources> sources(tracks_.size());
    for (std::size_t t = 0; t < tracks_.size(); ++t)
    {
        std::vector<std::pair<std::size_t, uint8_t>> channels = {{tracks_[t].midi_track, tracks_[t].channel}};
        channels.insert(channels.end(), tracks_[t].layers.begin(), tracks_[t].layers.end());
        for (const auto& [midi_track, channel] : channels)
        {
            sources[t].midi_tracks.insert(midi_track);
            sources[t].channels.insert(std::pair(ports_[midi_track], channel));
        }
    }

    return sources;
}

MidiSong MidiImport::Import(const std::string& name)
{
    ScanFile();
    PlaceEvents();
    ShareChannelSettings();
    PairDrumNotes();
    LimitTracks();
    MarkHeldNotes();
    DropEndlessNotes();
    HoldUnbentBends();
    FindStart();
    CountMoved();
    FindBarLines();
    AddBars();
    FindLoop();
    AddTempos();

    // The converter's layout puts the song's labels in order, and checks that the song is one that it lays out.
    song_.timeline = LayOutConverted(WriteCode(name), song_.hints, false);
    AddWarnings();

    return std::move(song_);
}

void MidiImport::ScanFile()
{
    const auto low_pass_track = [](const seqlib::midi::Track& track)
    {
        const auto sets_low_pass = [](const seqlib::midi::Event& event)
        {
            return event.bytes.size() > 2 && (event.bytes[0] & 0xF0) == 0xB0 &&
                   event.bytes[1] == ntdlib::sequence_export::kSfzLowPassController;
        };
        return std::ranges::any_of(track.events, sets_low_pass);
    };
    exact_low_pass_ = options_.imports && std::ranges::any_of(file_.tracks, low_pass_track);

    // The file's end, the first markers of the loop's start and end, the first control change 111, and the tracks'
    // names.
    std::optional<uint64_t> loop_controller;
    names_.assign(file_.tracks.size(), std::string());
    ports_.assign(file_.tracks.size(), 0);
    for (std::size_t t = 0; t < file_.tracks.size(); ++t)
    {
        const seqlib::midi::Track& track = file_.tracks[t];
        file_end_ = std::max(file_end_, track.end_tick);
        bool port_set = false;
        for (const seqlib::midi::Event& event : track.events)
        {
            if (event.bytes.size() >= 3 && event.bytes[0] == 0xFF)
            {
                const auto [type, data] = MetaOf(event);
                if (type == 0x06 && NamesLoop(data, false) && !loop_start_)
                {
                    loop_start_ = event.tick;
                }
                else if (type == 0x06 && NamesLoop(data, true) && !loop_end_)
                {
                    loop_end_ = event.tick;
                }
                else if (type == 0x03 && names_[t].empty())
                {
                    names_[t].assign(data.begin(), data.end());
                }
                else if (type == 0x21 && !data.empty() && !port_set)
                {
                    ports_[t] = data[0];
                    port_set = true;
                }
            }
            else if (event.bytes.size() >= 3 && (event.bytes[0] & 0xF0) == 0xB0 && event.bytes[1] == kLoopStart &&
                     (!loop_controller || event.tick < *loop_controller))
            {
                loop_controller = event.tick;
            }
        }
    }
    if (!loop_start_)
    {
        loop_start_ = loop_controller;
    }
}

void MidiImport::PlaceEvents()
{
    // With `ends_at_loop`, the song ends at the loop's end, and the events from there on stay out. A note-off there
    // still ends its note.
    midi_end_ = file_end_;
    if (options_.ends_at_loop && loop_end_)
    {
        file_end_ = std::min(file_end_, *loop_end_);
    }

    for (std::size_t t = 0; t < file_.tracks.size(); ++t)
    {
        for (const seqlib::midi::Event& event : file_.tracks[t].events)
        {
            PlaceEvent(t, event);
        }
    }

    for (const seqlib::midi::Tempo& tempo : seqlib::midi::Tempos(file_))
    {
        if (!PastLoop(tempo.tick))
        {
            tempos_.emplace_back(tempo.tick, tempo.micros_per_quarter);
        }
    }
}

void MidiImport::PlaceMeta(const seqlib::midi::Event& event)
{
    const auto [type, data] = MetaOf(event);
    if (type == 0x58 && data.size() >= 2)
    {
        signatures_.emplace_back(event.tick, std::pair(data[0], data[1]));
    }
    else if (type == 0x06)
    {
        markers_.push_back(event.tick);
    }
}

bool MidiImport::PastLoop(uint64_t tick) const
{
    return options_.ends_at_loop && loop_end_ && tick >= *loop_end_;
}

void MidiImport::PlaceEvent(std::size_t t, const seqlib::midi::Event& event)
{
    const uint8_t status = event.bytes.empty() ? 0 : event.bytes[0];
    const bool note_off =
        event.bytes.size() > 2 && ((status & 0xF0) == 0x80 || ((status & 0xF0) == 0x90 && event.bytes[2] == 0));
    if (PastLoop(event.tick) && !(note_off && track_of_.contains(std::pair(t, static_cast<uint8_t>(status & 0x0F)))))
    {
        return;
    }

    if (status == 0xFF && event.bytes.size() >= 3)
    {
        PlaceMeta(event);
        return;
    }

    if (status == 0xF0 || status == 0xF7)
    {
        ++left_out_["system exclusive"];
        return;
    }

    if (status < 0x80 || status >= 0xF0 || event.bytes.size() < 2)
    {
        return;
    }

    // A channel gets a track at the first of its events that the song keeps. Control change 111 starts the loop where
    // no marker does.
    const auto channel = static_cast<uint8_t>(status & 0x0F);
    const uint8_t data = event.bytes[1];
    const uint8_t value = event.bytes.size() > 2 ? event.bytes[2] : 0;
    if ((status & 0xF0) == 0xB0 && data == kLoopStart)
    {
        return;
    }

    auto found = track_of_.find(std::pair(t, channel));
    if (found == track_of_.end() && note_off)
    {
        return;
    }

    if (found == track_of_.end() && !Holds(status, data, value, options_))
    {
        ++left_out_[LeftOut(status, data)];
        return;
    }

    if (found == track_of_.end())
    {
        found = track_of_.emplace(std::pair(t, channel), tracks_.size()).first;
        MidiTrack& added = tracks_.emplace_back();
        added.midi_track = t;
        added.channel = channel;
        channel_settings_.emplace_back();
    }

    MidiTrack& track = tracks_[found->second];
    track.end = std::max(track.end, event.tick);
    const std::size_t placed = track.placed.size();
    PlaceChannelMessage(track, event, status, data, value);
    if ((status & 0xF0) != 0x90 && (status & 0xF0) != 0x80)
    {
        for (std::size_t added = placed; added < track.placed.size(); ++added)
        {
            channel_settings_[found->second].push_back(added);
        }
    }
}

void MidiImport::ShareChannelSettings()
{
    // In a MIDI file, a setting holds for the channel of its port, whichever track contains it. A converter's MIDI file
    // of a driver whose tracks share a channel sets the channel in one of them.
    std::map<std::pair<uint8_t, uint8_t>, std::vector<std::size_t>> tracks_of_channel;
    for (const auto& [pair, track] : track_of_)
    {
        tracks_of_channel[std::pair(ports_[pair.first], pair.second)].push_back(track);
    }

    std::vector<std::vector<Placed>> shared(tracks_.size());
    for (const auto& [channel, tracks] : tracks_of_channel)
    {
        if (tracks.size() < 2)
        {
            continue;
        }

        for (const std::size_t into : tracks)
        {
            // The settings of the channel's other tracks, in the order of their ticks, then of the MIDI file's tracks.
            std::vector<SharedSetting> copies;
            for (const std::size_t from : tracks)
            {
                if (from == into)
                {
                    continue;
                }

                for (const std::size_t place : channel_settings_[from])
                {
                    copies.push_back({tracks_[from].midi_track, tracks_[from].placed[place]});
                }
            }

            const auto earlier = [](const SharedSetting& a, const SharedSetting& b)
            {
                return a.placed.tick < b.placed.tick;
            };
            std::ranges::stable_sort(copies, earlier);
            shared[into] = WithoutRepeats(WithCopies(tracks_[into], copies), loop_start_);
        }
    }

    for (std::size_t t = 0; t < tracks_.size(); ++t)
    {
        if (!shared[t].empty())
        {
            tracks_[t].end = std::max(tracks_[t].end, std::ranges::max(shared[t], {}, &Placed::tick).tick);
            tracks_[t].placed = std::move(shared[t]);
        }
    }
}

void MidiImport::PairDrumNotes()
{
    if (options_.drum_notes == nullptr || options_.drum_notes->empty())
    {
        return;
    }

    for (const auto& [pair, track] : track_of_)
    {
        if (pair.second == seqlib::midi::kDrumChannel)
        {
            tracks_[track].placed = WithDrumPairs(tracks_[track].placed, *options_.drum_notes);
        }
    }
}

void MidiImport::PlaceChannelMessage(MidiTrack& track, const seqlib::midi::Event& event, uint8_t status, uint8_t data,
                                     uint8_t value)
{
    switch (status & 0xF0)
    {
    case 0x90:
        if (value > 0)
        {
            PlaceNoteOn(track, event.tick, data, value);
            break;
        }
        [[fallthrough]];

    case 0x80:
        PlaceNoteOff(track, event.tick, data);
        break;

    case 0xB0:
        PlaceControlChange(track, event.tick, status, data, value, options_, exact_low_pass_, left_out_,
                           biquad_values_);
        break;

    case 0xC0:
        PlaceProgramChange(track, event.tick, data);
        break;

    case 0xE0:
        PlacePitchBend(track, event.tick, data, value);
        break;

    default:
        ++left_out_[LeftOut(status, data)];
        break;
    }
}

void MidiImport::LimitTracks()
{
    // A song has 16 tracks at most. With `joins_layers`, a file of more channels joins its layers.
    if (tracks_.size() > kMostTracks && options_.joins_layers)
    {
        const std::size_t channels = tracks_.size();
        const std::size_t joined = JoinLayers(tracks_, names_);
        if (joined > 0)
        {
            song_.warnings.push_back(
                "The MIDI file uses " + std::to_string(channels) +
                " channels, but NintendoWare sequences have at most 16 tracks. " +
                (joined == 1 ? std::string("1 layer was merged back into the track it came from.")
                             : std::to_string(joined) + " layers were merged back into the tracks they came from."));
        }
    }

    if (tracks_.size() > kMostTracks && options_.imports)
    {
        // The first 16 channels that play notes stay. The warnings name the others that do.
        const std::size_t channels = tracks_.size();
        std::erase_if(tracks_, std::not_fn(PlaysNotes));
        std::vector<std::string> others;
        for (std::size_t t = kMostTracks; t < tracks_.size(); ++t)
        {
            const std::string& track_name = names_[tracks_[t].midi_track];
            others.push_back(track_name.empty() ? "track " + std::to_string(tracks_[t].midi_track + 1) : track_name);
        }

        if (tracks_.size() > kMostTracks)
        {
            tracks_.resize(kMostTracks);
        }

        if (!others.empty())
        {
            std::string list;
            for (std::size_t other = 0; other < others.size(); ++other)
            {
                list += (other == 0 ? "" : ", ") + others[other];
            }

            song_.warnings.push_back("The MIDI file uses " + std::to_string(channels) +
                                     " channels, but a sequence has at most 16 tracks. The first 16 channels with "
                                     "notes are kept. Left out: " +
                                     list + ".");
        }
    }
    if (tracks_.size() > kMostTracks)
    {
        throw std::invalid_argument(
            "The MIDI file has events for more than 16 tracks. NintendoWare sequences have at most 16 tracks.");
    }
}

void MidiImport::MarkHeldNotes()
{
    // With `ends_at_loop`, a note before the loop's start whose note-off comes at the MIDI file's end sounds on past
    // it: the file's end cut it. The note holds.
    for (MidiTrack& track : tracks_)
    {
        for (Placed& placed : track.placed)
        {
            placed.held = options_.ends_at_loop && loop_start_ && loop_end_ && placed.command.kind == Kind::kNote &&
                          placed.tick < *loop_start_ && placed.off && *placed.off >= midi_end_ &&
                          *placed.off > *loop_end_;
        }
    }
}

void MidiImport::DropEndlessNotes()
{
    // The notes that never end stay out.
    for (MidiTrack& track : tracks_)
    {
        const auto ends = [](const Placed& placed)
        {
            return placed.command.kind != Kind::kNote || placed.off;
        };
        endless_ += static_cast<std::size_t>(std::ranges::count_if(track.placed, std::not_fn(ends)));
        std::erase_if(track.placed, std::not_fn(ends));
    }

    if (std::ranges::none_of(tracks_, PlaysNotes))
    {
        throw std::invalid_argument(std::string(kMidiWithoutNotes));
    }
}

void MidiImport::HoldUnbentBends()
{
    if (options_.unbent == nullptr || options_.unbent->empty())
    {
        return;
    }

    for (MidiTrack& track : tracks_)
    {
        track.placed = WithUnbentNotes(track.placed, *options_.unbent, loop_start_, bent_);
    }
}

void MidiImport::FindStart()
{
    // The song starts at its first note, or at a marker before it. The ticks then count from there.
    for (const MidiTrack& track : tracks_)
    {
        for (const Placed& placed : track.placed)
        {
            if (placed.command.kind == Kind::kNote)
            {
                start_ = std::min(start_, placed.tick);
                break;
            }
        }
    }

    for (const uint64_t marker : markers_)
    {
        start_ = std::min(start_, marker);
    }

    if (options_.from_tick_0)
    {
        start_ = 0;
    }
}

uint32_t MidiImport::Ticks(uint64_t tick) const
{
    const uint64_t half = options_.imports ? file_.division / 2 : 0;

    return tick <= start_ ? 0u : static_cast<uint32_t>(((tick - start_) * options_.timebase + half) / file_.division);
}

void MidiImport::CountMoved()
{
    // The events between two of the song's ticks move to the nearer one. The tempos follow the bars.
    if (!options_.imports)
    {
        return;
    }

    const auto between = [&](uint64_t tick)
    {
        return tick > start_ && (tick - start_) * options_.timebase % file_.division != 0;
    };
    for (const MidiTrack& track : tracks_)
    {
        for (const Placed& placed : track.placed)
        {
            song_.moved += between(placed.tick) ? 1 : 0;
            song_.moved += placed.off && between(*placed.off) ? 1 : 0;
        }
    }
    if (song_.moved > 0)
    {
        song_.warnings.push_back(
            std::to_string(song_.moved) +
            (song_.moved == 1 ? " event falls between ticks and is" : " events fall between ticks and are") +
            " moved to the nearest tick. The song uses " + std::to_string(options_.timebase) +
            " ticks per quarter note.");
    }
}

void MidiImport::FindBarLines()
{
    // The bar lines of the MIDI file, from tick 0 to past its end. A time signature starts a bar.
    std::stable_sort(signatures_.begin(), signatures_.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    uint64_t tick = 0;
    uint64_t length = uint64_t{file_.division} * 4;
    std::size_t next = 0;
    while (tick <= file_end_ || lines_.empty())
    {
        while (next < signatures_.size() && signatures_[next].first <= tick)
        {
            const auto [numerator, power] = signatures_[next].second;
            const uint64_t bar = uint64_t{numerator} * file_.division * 4 >> std::min<uint8_t>(power, 31);
            length = bar > 0 ? bar : length;
            ++next;
        }

        lines_.push_back(tick);
        const uint64_t following = next < signatures_.size() ? signatures_[next].first : UINT64_MAX;
        tick = std::min(tick + length, following);
    }

    lines_.push_back(tick);
}

void MidiImport::AddBars()
{
    // The bars from the song's start in runs of one length. A start between bar lines makes the first bar short.
    std::vector<uint32_t> starts = {0};
    for (const uint64_t line : lines_)
    {
        if (line > start_ && Ticks(line) > starts.back())
        {
            starts.push_back(Ticks(line));
        }
    }

    for (std::size_t bar = 0; bar + 1 < starts.size(); ++bar)
    {
        const uint32_t length = starts[bar + 1] - starts[bar];
        if (!song_.hints.bars.empty() && song_.hints.bars.back().length == length)
        {
            ++song_.hints.bars.back().count;
        }
        else
        {
            song_.hints.bars.push_back({length, 1});
        }
    }
    if (song_.hints.bars.empty())
    {
        song_.hints.bars.push_back({options_.timebase * 4, 1});
    }
}

void MidiImport::FindLoop()
{
    // The loop, in the song's ticks.
    if (!loop_start_ && !loop_end_)
    {
        return;
    }

    uint64_t song_end = 0;
    for (const MidiTrack& track : tracks_)
    {
        song_end = std::max(song_end, track.end);
    }

    const uint32_t from = Ticks(loop_start_.value_or(0));
    const uint32_t to = Ticks(loop_end_.value_or(std::max(song_end, file_end_)));
    if (to <= from)
    {
        throw std::invalid_argument("The loop end in the MIDI file doesn't come after the loop start.");
    }

    loop_ = std::pair(from, to);
}

void MidiImport::AddTempos()
{
    // The tempo goes into the first track. seqlib gives the tempos in order of tick.
    if (tempos_.empty() || tempos_.front().first > 0)
    {
        tempos_.insert(tempos_.begin(), {0, kDefaultTempo});
    }

    // The tempo commands of NITRO-Composer and DSE store a whole number of beats a minute too.
    const std::string whole_tempos = std::string(options_.engine) + " tempos must be whole BPM values.";
    std::vector<Placed> tempo_commands;
    if (options_.keeps_time)
    {
        tempo_commands = TimeKeepingTempos(tempos_, lines_, start_, loop_start_, loop_end_, file_end_, file_.division,
                                           options_.timebase);
        const auto whole = [](const std::pair<uint64_t, uint32_t>& tempo)
        {
            return 60'000'000 % std::max<uint32_t>(tempo.second, 1) == 0;
        };
        if (!std::ranges::all_of(tempos_, whole))
        {
            song_.warnings.push_back(whole_tempos +
                                     " From bar to bar, the song alternates between the whole tempos below and above "
                                     "each MIDI tempo, and keeps the timing.");
        }
    }
    else
    {
        bool rounded = false;
        for (const auto& [tick, micros] : tempos_)
        {
            // The nearest whole number of beats a minute.
            const uint32_t quarter = std::max<uint32_t>(micros, 1);
            const int64_t bpm = std::clamp<int64_t>((60'000'000 + quarter / 2) / quarter, 1, 0xFFFF);
            rounded = rounded || 60'000'000 % quarter != 0;
            tempo_commands.push_back({tick, Setting(Kind::kTempo, bpm * kOne), std::nullopt});
        }
        if (rounded)
        {
            song_.warnings.push_back(whole_tempos + " The MIDI tempos are rounded to the nearest whole BPM.");
        }
    }

    tracks_[0].placed.insert(tracks_[0].placed.begin(), tempo_commands.begin(), tempo_commands.end());
    std::stable_sort(tracks_[0].placed.begin(), tracks_[0].placed.end(),
                     [](const Placed& a, const Placed& b) { return a.tick < b.tick; });
}

Sequence MidiImport::WriteCode(const std::string& name)
{
    const std::string prefix = SongLabelPrefix(name);
    const auto track_label = [&prefix](std::size_t track)
    {
        return prefix + "Track_" + std::to_string(track);
    };
    Sequence code;
    LabelWriter writer(code);
    writer.Label(prefix + "Begin");
    writer.Item(Setting(Kind::kAllocateTracks, int64_t{(1 << tracks_.size()) - 1} * kOne));
    writer.Label(prefix + "Start");
    if (options_.timebase != kDefaultTimebase)
    {
        writer.Item(Setting(Kind::kTimebase, int64_t{options_.timebase} * kOne));
    }

    for (std::size_t t = 1; t < tracks_.size(); ++t)
    {
        Command open;
        open.kind = Kind::kOpenTrack;
        open.index = static_cast<uint8_t>(t);
        writer.Item(open, track_label(t));
    }

    for (std::size_t t = 0; t < tracks_.size(); ++t)
    {
        song_.hints.tracks.push_back(OpeningHints(t));
        WriteTrack(writer, tracks_[t], track_label(t));
    }

    writer.Label(prefix + "End");
    writer.Item(Setting(Kind::kEnd, 0));
    writer.Finish();

    return code;
}

format::TrackHints MidiImport::OpeningHints(std::size_t t) const
{
    format::TrackHints hints;
    hints.track = static_cast<uint8_t>(t);

    // The blocks before the song's start: a block for each bar of the MIDI file.
    std::optional<std::size_t> block_bar;
    for (const Placed& placed : tracks_[t].placed)
    {
        if (placed.tick >= start_)
        {
            break;
        }

        const auto bar =
            static_cast<std::size_t>(std::upper_bound(lines_.begin(), lines_.end(), placed.tick) - lines_.begin());
        if (bar != block_bar)
        {
            hints.opening.push_back(0);
            block_bar = bar;
        }

        ++hints.opening.back();
    }

    return hints;
}

void MidiImport::WriteTrack(LabelWriter& writer, const MidiTrack& track, const std::string& label)
{
    writer.Label(label);
    writer.Item(Setting(Kind::kNoteWait, 0));
    TrackCode code(writer, loop_, label);
    uint32_t end = Ticks(track.end);
    bool after_jump = false;

    // The notes that last longer than the MIDI file gives them, at least a tick: the tick of each one's end, and the
    // MIDI tick of its note-off.
    std::vector<std::pair<uint32_t, uint64_t>> lengthened;

    // The track's release: kRegionRelease, or kFastestRelease from a note that stops at a cut (CutOf) up to the last of
    // the notes that follow it straight away in its tick. The track's other commands then come with the regions'
    // releases, the loop's label and jump among them.
    uint8_t release = kRegionRelease;
    for (std::size_t p = 0; p < track.placed.size(); ++p)
    {
        const Placed& placed = track.placed[p];
        // An event that moves to the nearer tick stays on its side of the loop's start and end.
        uint32_t placed_at = Ticks(placed.tick);
        if (options_.imports && loop_ && loop_start_ && placed.tick < *loop_start_ && loop_->first > 0)
        {
            placed_at = std::min(placed_at, loop_->first - 1);
        }

        if (options_.imports && loop_ && loop_end_ && placed.tick < *loop_end_ && loop_->second > 0)
        {
            placed_at = std::min(placed_at, loop_->second - 1);
        }

        // The command goes in at its tick, or after a stop that came before it and waited. A note's length counts from
        // there.
        code.LoopTo(placed_at);
        uint32_t at = std::max(placed_at, code.Tick());
        std::erase_if(lengthened, [at](const std::pair<uint32_t, uint64_t>& note) { return note.first <= at; });

        // A stop of the track's channels follows the notes that the MIDI file ended before it. Where such a note
        // lasts a tick that the MIDI file doesn't give it, the stop and the commands after it wait for the note's
        // end. At the loop's start or end, they go in before the label or the jump. The stop then runs once before
        // the loop, or at the end of each pass.
        if (StopsSounds(placed.command))
        {
            for (const auto& [note_end, off] : lengthened)
            {
                at = off <= placed.tick ? std::max(at, note_end) : at;
            }

            if (loop_ && placed_at < loop_->second)
            {
                at = std::min(at, placed_at < loop_->first ? loop_->first : loop_->second);
            }
        }

        code.WaitTo(at);
        Command command = placed.command;
        const std::optional<uint64_t> cut = CutOf(track, placed);
        if (command.kind == Kind::kNote && placed.held && !cut)
        {
            command.value.value = int64_t{kHeldBeats} * options_.timebase * kOne;
        }
        else if (command.kind == Kind::kNote)
        {
            // A note that stops at a cut ends at the cut's tick. Its fastest release falls to silence in a millisecond.
            const uint64_t midi_off = cut ? *cut : *placed.off;
            const uint32_t off = cut ? Ticks(*cut) : Ticks(*placed.off);
            uint32_t length = std::max(off, at + 1) - at;
            // Such a note would still sound when its next pass starts, and the voices would pile up pass by pass.
            if (options_.imports && loop_ && placed_at >= loop_->first && length > loop_->second - loop_->first)
            {
                length = loop_->second - loop_->first;
                outlasting_++;
            }

            command.value.value = int64_t{length} * kOne;
            end = std::max(end, std::max(off, at + 1));
            if (at + length > off)
            {
                lengthened.emplace_back(at + length, midi_off);
            }
        }

        // A note that stops at a cut takes the fastest release. The notes after it take their regions' releases again.
        const uint8_t note_release = cut ? kFastestRelease : kRegionRelease;
        if (command.kind == Kind::kNote && note_release != release)
        {
            release = note_release;
            writer.Item(Setting(Kind::kRelease, int64_t{release} * kOne));
        }

        writer.Item(command);
        const bool note_follows = p + 1 < track.placed.size() && track.placed[p + 1].tick == placed.tick &&
                                  track.placed[p + 1].command.kind == Kind::kNote;
        if (release != kRegionRelease && !note_follows)
        {
            release = kRegionRelease;
            writer.Item(Setting(Kind::kRelease, int64_t{release} * kOne));
        }
        after_jump = code.Jumped();
    }

    if (loop_)
    {
        code.LoopTo(UINT32_MAX);
        if (after_jump)
        {
            // Music after the loop's end: the track ends where the MIDI file's track ends.
            code.WaitTo(end);
            writer.Item(Setting(Kind::kEnd, 0));
        }
    }
    else
    {
        code.WaitTo(end);
        writer.Item(Setting(Kind::kEnd, 0));
    }
}

std::optional<uint64_t> MidiImport::CutOf(const MidiTrack& track, const Placed& placed) const
{
    if (options_.cuts == nullptr || placed.command.kind != Kind::kNote || placed.layer)
    {
        return std::nullopt;
    }

    const auto found = options_.cuts->find({track.midi_track, placed.tick, placed.command.key});
    return found == options_.cuts->end() ? std::nullopt : std::optional<uint64_t>(found->second);
}

void MidiImport::AddWarnings()
{
    if (biquad_values_ > 0)
    {
        song_.warnings.push_back(
            std::to_string(biquad_values_) +
            (biquad_values_ == 1 ? " control change 104 event sets" : " control change 104 events set") +
            " the biquad filter value. The MIDI file sets no filter type. The filter stays off "
            "until you set a type in the List Editor.");
    }

    if (outlasting_ > 0)
    {
        song_.warnings.push_back(std::to_string(outlasting_) +
                                 (outlasting_ == 1 ? " note lasts longer than one pass of the loop. It ends"
                                                   : " notes last longer than one pass of the loop. They end") +
                                 " where the next pass starts.");
    }

    if (bent_ > 0)
    {
        song_.warnings.push_back(
            std::to_string(bent_) +
            (bent_ == 1
                 ? " fixed-pitch note sounds under a pitch bend with other notes on its track. It bends with them."
                 : " fixed-pitch notes sound under a pitch bend with other notes on their tracks. They bend with "
                   "them."));
    }

    if (endless_ > 0)
    {
        song_.warnings.push_back(std::to_string(endless_) +
                                 (endless_ == 1 ? " note in the MIDI file never ends. It's left out."
                                                : " notes in the MIDI file never end. They're left out."));
    }

    AddLeftOutWarnings(left_out_, song_.warnings);
}

// The copies of a song's tracks (MidiOptions::second_channels): the tracks of the MIDI file that take the second file's
// events, the copies and the loud tracks that stay on one channel.
struct CopyPlan
{
    std::set<std::size_t> midi_tracks;
    std::vector<TrackCopy> copies;
    std::vector<LoudTrack> clamped;
    std::vector<LoudTrack> uncopied;
};

// The copies of the song's tracks whose sources are `sources`, with `second` (MidiOptions::second_channels).
CopyPlan PlanCopies(const std::vector<TrackSources>& sources, const SecondChannels& second)
{
    // The groups of tracks that share a track of the MIDI file or a channel, by their first tracks.
    std::vector<std::size_t> group(sources.size());
    for (std::size_t t = 0; t < sources.size(); ++t)
    {
        group[t] = t;
        for (std::size_t before = 0; before < t; ++before)
        {
            const auto shares = [&](const auto& set_a, const auto& set_b)
            {
                return std::ranges::any_of(set_a, [&set_b](const auto& value) { return set_b.contains(value); });
            };
            if (shares(sources[t].midi_tracks, sources[before].midi_tracks) ||
                shares(sources[t].channels, sources[before].channels))
            {
                const std::size_t from = group[t];
                const std::size_t into = group[before];
                std::ranges::replace(group, from, into);
            }
        }
    }

    // Each track's level and each group's, from the loudest of their MIDI tracks.
    std::vector<double> levels(sources.size());
    std::map<std::size_t, std::pair<double, std::vector<std::size_t>>> groups;
    for (std::size_t t = 0; t < sources.size(); ++t)
    {
        for (const std::size_t midi_track : sources[t].midi_tracks)
        {
            levels[t] = midi_track < second.levels.size() ? std::max(levels[t], second.levels[midi_track]) : levels[t];
        }

        auto& [level, members] = groups[group[t]];
        level = std::max(level, levels[t]);
        members.push_back(t);
    }

    // The loudest groups first, while the song has room for their copies.
    std::vector<std::pair<double, std::size_t>> loud;
    for (const auto& [first, value] : groups)
    {
        if (value.first > second.above)
        {
            loud.emplace_back(value.first, first);
        }
    }

    std::ranges::stable_sort(loud, std::greater<>(), &std::pair<double, std::size_t>::first);
    CopyPlan plan;
    std::size_t next = sources.size();
    for (const auto& [level, first] : loud)
    {
        const std::vector<std::size_t>& members = groups[first].second;
        const bool fits = next + members.size() <= kMostTracks;
        for (const std::size_t t : members)
        {
            if (fits)
            {
                plan.copies.push_back(
                    {static_cast<uint8_t>(t), static_cast<uint8_t>(next++), kCopyPriority, levels[t]});
                plan.midi_tracks.insert(sources[t].midi_tracks.begin(), sources[t].midi_tracks.end());
            }
            else if (levels[t] > second.above)
            {
                plan.clamped.push_back({static_cast<uint8_t>(t), levels[t]});
            }
        }
    }

    return plan;
}

// Whether `a` and `b` hold the same notes and program changes in the same order: their ticks, channels, keys and
// programs. The levels of the two files differ in their controllers and velocities. A controller that repeats its
// value stays out of a file, so the files can hold other counts of controllers.
bool SameNotes(const seqlib::midi::Track& a, const seqlib::midi::Track& b)
{
    const auto notes = [](const seqlib::midi::Track& track)
    {
        std::vector<std::tuple<uint64_t, uint8_t, uint8_t>> kept;
        for (const seqlib::midi::Event& event : track.events)
        {
            const int kind = event.bytes.size() >= 2 ? event.bytes[0] & 0xF0 : 0;
            const bool off = kind == 0x80 || (kind == 0x90 && event.bytes.size() > 2 && event.bytes[2] == 0);
            if (kind == 0x80 || kind == 0x90 || kind == 0xC0)
            {
                const auto status = static_cast<uint8_t>(off ? (event.bytes[0] & 0x0F) | 0x80 : event.bytes[0]);
                kept.emplace_back(event.tick, status, event.bytes[1]);
            }
        }

        return kept;
    };
    return notes(a) == notes(b);
}

} // namespace

MidiSong SongOfMidi(std::span<const uint8_t> midi, const std::string& name, const MidiOptions& options)
{
    const seqlib::midi::File file = ReadMidiToImport(midi);
    if (options.second_channels == nullptr)
    {
        return MidiImport(file, options).Import(name);
    }

    // The copies, and the MIDI file with the second file's tracks in place of those that take them.
    MidiOptions first = options;
    first.second_channels = nullptr;
    CopyPlan plan = PlanCopies(MidiImport(file, first).Sources(), *options.second_channels);
    seqlib::midi::File merged = file;
    if (!plan.midi_tracks.empty())
    {
        const seqlib::midi::File second = ReadMidiToImport(options.second_channels->midi);
        const bool same = second.tracks.size() == file.tracks.size() &&
                          std::ranges::all_of(plan.midi_tracks, [&](std::size_t t)
                                              { return SameNotes(file.tracks[t], second.tracks[t]); });
        for (const std::size_t t : plan.midi_tracks)
        {
            merged.tracks[t] = same ? second.tracks[t] : file.tracks[t];
        }

        // A member of a loud group that is no louder than one channel needs no copy.
        if (!same)
        {
            for (const TrackCopy& copy : plan.copies)
            {
                if (copy.level > options.second_channels->above)
                {
                    plan.uncopied.push_back({copy.track, copy.level});
                }
            }

            plan.copies.clear();
        }
    }

    MidiSong song = MidiImport(merged, first).Import(name);
    song.copies = std::move(plan.copies);
    song.clamped = std::move(plan.clamped);
    song.uncopied = std::move(plan.uncopied);

    return song;
}

} // namespace hokuto::edit
