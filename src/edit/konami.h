// SPDX-License-Identifier: MIT

// The edits of a song of Konami's GBA driver, by the rules of its bytes (agblib/konami/commands.h). A track's bytes are
// a delay, then commands that each take a delay after them. A call's target is at a delay. The call plays a count of
// commands from the target, and comes back to the delay after the call.
//
// After an edit, a delay of 0 is inserted between two commands that are next to each other, and before a command where
// a track, or a call, starts. Two delays next to each other become one. The count of a call follows the commands that
// its part of the bytes contains after the edit.

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "agblib/konami/seqformat.h"
#include "ntdlib/commands/sequence.h"

#include "edit/bytecode.h"
#include "edit/commands.h"
#include "edit/drivers.h"
#include "edit/notes.h"
#include "edit/tracks.h"
#include "song/archive.h"
#include "song/konami.h"

namespace hokuto::edit
{

// The edits of Konami's driver (edit/drivers.h).
const DriverEdits& KonamiEdits();

// The message with which the mixer refuses a volume edit of a track of Konami's driver whose commands start no notes.
inline constexpr std::string_view kKonamiVolumeWithoutNotes =
    "This track starts no notes and has no volume to change. Another track can play notes on this channel through its "
    "pan setting. Change the volume on that track.";

// The revision of Konami's driver whose bytes `console` follows, or nothing for another driver or console.
inline std::optional<agblib::konami::Revision> KonamiOf(const song::Console& console)
{
    return song::KonamiRevisionOf(console.driver);
}

// The commands that a call of `commands` plays: the items from `first`, its target, up to `end`. Item `end` isn't one
// of the commands.
struct KonamiCallRange
{
    uint32_t call = 0;
    uint32_t first = 0;
    uint32_t end = 0;
};

// The range of each call of `commands` whose target is among the items.
std::vector<KonamiCallRange> KonamiCallRanges(const ntdlib::commands::Sequence& commands);

// The ranges of the calls of `old` among `after`, the commands of the same sequence after `edited`, an edit of its
// notes or its settings. A call's count follows its commands only when the edit is written (DriverEdits::Writable), and
// KonamiCallRanges can't give the ranges before that. A call that the edit removed has no range.
std::vector<KonamiCallRange> KonamiCallRangesAfter(const ntdlib::commands::Sequence& old,
                                                   const ntdlib::commands::Sequence& after, const Edited& edited);

// Whether `command`, a command of Konami's driver, plays a note on the next track: the revision without a mixer has
// such a note.
bool KonamiPlaysOnNextTrack(const ntdlib::commands::Command& command);

// Whether `command`, a command of `revision` of Konami's driver on a track whose notes are like `note`, starts the
// track's note again. A volume does on a PSG track, and on every track of the Dungeon Dice Monsters revision
// (agblib/konami/seqformat.h). The arrangement then shows a note that names the note command before it. After a PSG
// note command at volume 0, the note names the volume command (note_detail::KonamiSilentNote).
bool KonamiStartsNoteAgain(const ntdlib::commands::Command& command, const ntdlib::commands::Command& note,
                           agblib::konami::Revision revision);

// The longest delay that `revision`'s bytes hold, in ticks.
uint32_t KonamiLongestWait(agblib::konami::Revision revision);

// How many of the places that a song loop takes a track back to reach another song loop without a delay. Those places
// are `entries`, the items where tracks start, and the item after each loop point. After such a song loop, the driver
// never ends its frame, and the console hangs. A call's commands count where the call stands.
std::size_t KonamiLoopsWithoutWaits(const ntdlib::commands::Sequence& commands, std::span<const uint32_t> entries);

// `edited`, an edit of the notes or the settings of sequence `sequence` of `before`, a file of Konami's driver, with
// every note that the edit doesn't name at its key. A volume command (C0-CF) starts a PSG channel again at the key of
// the last note command that its track ran. A new, moved, removed or transposed note command before it, or a move of
// the volume command, can change that key. Where it would, a PSG note command at volume 0 with the key that the note
// had goes in right before the volume command, in the same tick: an emitted key. The two commands play what the
// volume command played alone, at that key (agblib src/konami/sequencer.cpp and sequencer_wct2004.cpp, Op::kPsgNote and
// Op::kVolume). `named` contains the volume commands whose notes the edit names, by their items before the edit, each
// with the semitones of its new key. Such a note takes the new key.
// No key is emitted, and std::invalid_argument is thrown with a message for the user, where a note command would
// change more than the key (song::KonamiRunStart::resets), where the passes of the track reach the volume command with
// different keys, and where an emitted key would change another start. The last check compares the walk of the tracks
// (KonamiWalkOf) before and after the edit, not a model of the driver. The walk agrees with the read of every song of
// the 30 Konami images (hokuto_check_konami_starts), but it doesn't run the driver's frames: a start that only the
// frames change can get past it. EditNotes, MoveSettings and AddSettings pass through here (DriverEdits::Placed).
// The List Editor's edits of single commands (ChangeCommand, InsertCommand, RemoveCommands) stay outside on purpose:
// they change the bytes as the user wrote them.
// The check walks each track's commands in the order in which the driver runs them. For a song that the walk doesn't
// follow, such as one with a call inside a call, it refuses every edit that adds, removes or moves a command.
Edited KeepKonamiVolumeStarts(const format::File& before, Edited edited, uint32_t sequence,
                              const std::map<uint32_t, int>& named);

// The volume commands (C0-CF) of sequence `sequence` of `file`, a file of Konami's driver, before which a key can be
// emitted (KeepKonamiVolumeStarts), by their items. Each time that a track runs one, it starts the note of the same PSG
// key again, with no attack or decay rate in force. Nothing for a song that the walk doesn't follow.
std::set<uint32_t> KonamiKeyedVolumes(const format::File& file, uint32_t sequence);

// Puts `command` into `changed`, the new sequence `sequence` of `edited`, at item `at`, before the command there. The
// later items of `edited`, the targets, the labels and the fields follow. Code that entered at the command enters at
// the new command.
void InsertKonamiCommand(Edited& edited, ntdlib::commands::Sequence& changed, uint32_t sequence, uint32_t at,
                         ntdlib::commands::Command command);

// Three of the messages of KeepKonamiVolumeStarts: a moved volume command or a new key would change the note of another
// volume command, and the song loops before one of its tracks has played all its notes.
inline constexpr std::string_view kKonamiVolumeStartsNote =
    "Can't move this volume there. It would change another note on the track.";
inline constexpr std::string_view kKonamiKeyChangesNote =
    "Can't transpose this note. It would change another note on the track.";
inline constexpr std::string_view kKonamiLoopCutsTrack =
    "Can't edit this song here. The song loops before one of its tracks has played all its notes. Edit its commands in "
    "the List Editor.";

// How the walk of KeepKonamiVolumeStarts takes a sequence. `starts` are the volume commands that a track runs, each
// with the note command at whose key it starts a note: on the track's first pass and, where the song's loop starts the
// track again, on its second pass, for the track of the commands and for the track after it. Sorted. A check compares
// them with the reader's (song::KonamiVolumeStarts): the walk and the driver's model have to agree.
// `stopped` is the message of a song that the walk doesn't follow. Such a song has no starts. `loop_cuts` is set
// where the reason is the song's loop: it comes before a note command or a loop point of a track. `later_loop_cuts` is
// set too where the first loop cuts no track that way, and a later one does. `ends_apart` is set where a track that
// the loop starts again ends at another time than the song loops. `restarts` counts the notes that a volume command
// starts again.
//
// KonamiRestarts counts each volume command (C0-CF) above volume 0 that starts a note again, once for each track that
// runs it. `after_silent` counts those that take the key of a PSG note command at volume 0 on every pass,
// `after_audible` those that take the key of a note command that sounds, and `without_note` those that follow no note
// command of the track on any pass. Of those after a note command that sounds, `level_differs` counts the ones whose
// level differs from that command. `rated` counts those that run with an attack or a decay rate in force on a pass
// (song::KonamiRunStart::resets), `programmed` those after a duty or a wave command (song::KonamiRunStart::program),
// and `keys_differ` those that take different keys on different passes. `groups` counts the notes that take their key
// from one note command on every pass, by their number: the volume commands, and the note command where it sounds.
struct KonamiRestarts
{
    std::size_t after_silent = 0;
    std::size_t after_audible = 0;
    std::size_t without_note = 0;
    std::size_t level_differs = 0;
    std::size_t rated = 0;
    std::size_t programmed = 0;
    std::size_t keys_differ = 0;
    std::map<std::size_t, std::size_t> groups;
};

struct KonamiWalked
{
    std::vector<song::KonamiVolumeStart> starts;
    std::optional<std::string> stopped;
    bool loop_cuts = false;
    bool later_loop_cuts = false;
    bool ends_apart = false;
    KonamiRestarts restarts;
};

KonamiWalked KonamiWalkOf(const format::File& file, uint32_t sequence);

// `edited`, an edit of the notes or the settings of sequence `sequence` of `before`, a file of Konami's driver, with
// each call as long as it was. A call returns after its last command, and the driver reads no delay after that command.
// When an edit moves or removes that command, the delay after the call makes up the difference. Where the edit puts a
// command at the tick where the call returns, a new delay is inserted before the command. Leaves an `Edited::items`
// without an entry for each item alone. Throws std::invalid_argument with a message for the user when that delay can't.
Edited KonamiKeepCallLengths(const format::File& before, Edited edited, uint32_t sequence);

// The message of KonamiKeepCallLengths for an edit whose call the delay after it can't keep as long as it was.
inline constexpr std::string_view kKonamiCallLengthRefusal =
    "This edit changes how long a call plays, and the delay after the call can't make up for it. Keep the last command "
    "of the call where it is.";

// `edits` and `additions` as Konami's driver stores them (konami_notes.cpp), with the notes that volume commands start
// kept (KeepKonamiVolumeStarts), before KonamiKeepCallLengths and Writable.
Edited EditKonamiNotes(const format::File& file, uint32_t sequence, std::span<const NoteEdit> edits,
                       std::span<const NewNote> additions);

// The note to add at `tick` of `stretch`, with the arrangement's `key`, on `track`, a track of a song of Konami's
// driver in sequence `sequence` of `file`. It plays what the note before it on the track's commands plays, or else the
// next one, and is as many semitones from that note. A track without notes plays its PSG channel, or the first sample.
// A copy of a sample's note on a sample track plays `copied` instead. Throws std::invalid_argument with kKonamiNoRoom
// for a track without notes whose commands in `stretch` end at the stretch's start, at `tick` or before it.
NewNote NewKonamiNote(const format::File& file, uint32_t sequence, const song::Track& track,
                      const song::Stretch& stretch, uint32_t tick, int key, int velocity, uint32_t length,
                      std::optional<KonamiSampleNote> copied = {});

// ArgumentRange on track `track` of revision `revision` of Konami's driver (command_ranges.cpp).
std::optional<ValueRange> KonamiRange(const ntdlib::commands::Command& command, ntdlib::commands::Source source,
                                      bool time, agblib::konami::Revision revision, int track);

// The Project menu's edits of tracks on Konami's driver (konami_tracks.cpp).
TrackEdit AddKonamiTrack(const format::File& file, std::span<const std::optional<SoundPlace>> places, uint32_t sound);
TrackEdit DuplicateKonamiTrack(const format::File& file, std::span<const std::optional<SoundPlace>> places,
                               uint32_t sound, int track);
CopiedTrack CopyKonamiTrack(const format::File& file, std::span<const std::optional<SoundPlace>> places, uint32_t sound,
                            const song::Sequence& song, int track);
TrackEdit PasteKonamiTrack(const format::File& file, std::span<const std::optional<SoundPlace>> places, uint32_t sound,
                           const CopiedTrack& copied);
format::File RemoveKonamiTrack(const format::File& file, std::span<const std::optional<SoundPlace>> places,
                               uint32_t sound, int track);

} // namespace hokuto::edit
