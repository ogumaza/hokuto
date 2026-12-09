// SPDX-License-Identifier: MIT

// The note edits of a song of Konami's GBA driver (edit/konami.h).

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ntdlib/commands/sequence.h"
#include "ntdlib/commands/units.h"

#include "edit/bytecode.h"
#include "edit/konami.h"
#include "edit/messages.h"
#include "edit/note_blocks.h"
#include "edit/note_edits.h"
#include "edit/notes.h"
#include "song/konami.h"

namespace hokuto::edit
{

namespace
{

using note_detail::Addition;
using note_detail::BlockOf;
using note_detail::BlockStarts;
using note_detail::BlockTicks;
using note_detail::CheckedByte;
using note_detail::Code;
using note_detail::EditNotesIn;
using note_detail::EndOf;
using note_detail::Examine;
using note_detail::KonamiEnd;
using note_detail::KonamiEndOf;
using note_detail::KonamiKey;
using note_detail::KonamiSilences;
using note_detail::KonamiSilentNote;
using note_detail::KonamiStartsAlone;
using note_detail::KonamiVolumesAfter;
using note_detail::NoteAt;
using note_detail::Spot;
using note_detail::SpotOf;
using note_detail::StretchEnd;
using ntdlib::commands::Command;
using ntdlib::commands::Kind;
using ntdlib::commands::kOne;

// The texts that more than one place of this file writes.
constexpr char kPastNextNote[] =
    "A note can't last past the next note on the track. Move or remove the next note first.";
constexpr char kPastSectionEnd[] = "A note can't last past the end of its section of the track.";
constexpr char kPastKeyCommand[] =
    "A note can't last past the command that sets the key of the next notes on the track.";
constexpr char kPastNoteOrRest[] =
    "Can't move this note past another note or a rest on the track. Move or remove that one first.";
constexpr char kKeyCommandEndsNote[] =
    "Can't move this note there. The command that sets the key of the next notes on the track would end it early.";

// Why an edit of Konami's driver is refused that would change another note: a volume command would start the note of
// another note command again (CheckVolumeStarts), or a note command at volume 0 would set the key of other notes
// (EditKonamiNote).
constexpr std::string_view kAddChangesNote = "Can't add a note there. It would change another note on the track.";
constexpr std::string_view kMoveChangesNote = "Can't move this note there. It would change another note on the track.";
constexpr std::string_view kRemoveChangesNote = "Can't remove this note. It would change another note on the track.";

} // namespace

namespace note_detail
{

uint8_t KonamiKey(const Command& note, int key, agblib::konami::Revision revision)
{
    if (note.sample && revision == agblib::konami::Revision::kDungeonDiceMonsters)
    {
        throw std::invalid_argument(
            "This note plays its sample at the original pitch and has no key. Can't transpose it.");
    }
    if (!note.sample)
    {
        return static_cast<uint8_t>(CheckedByte(key, "key"));
    }
    if (key < INT8_MIN || key > INT8_MAX)
    {
        throw std::invalid_argument(
            "A sample note can be at most 128 semitones below the original pitch and 127 above it.");
    }

    return static_cast<uint8_t>(key);
}

} // namespace note_detail

namespace
{

// Whether `command` of `code`, a sequence of Konami's driver, starts a note on a track whose notes are like `note`: a
// note command, or a command that starts the track's note again (KonamiStartsNoteAgain).
bool StartsKonamiNote(const Code& code, const Command& command, const Command& note)
{
    return command.kind == Kind::kNote || KonamiStartsNoteAgain(command, note, *code.konami);
}

// A volume command that starts a note, and the silent note command that moves with it (KonamiSilentNote).
struct MovedPair
{
    uint32_t silent = 0; // the item of the note command
    uint32_t volume = 0; // the item of the volume command
    song::Stretch stretch;
    int32_t shift = 0;
};

// The edit among `edits`, or else among `silent`, that names item `item` of `code` in stretch `stretch`.
const NoteEdit* EditOf(const Code& code, std::span<const NoteEdit> edits, std::span<const NoteEdit> silent,
                       uint32_t item, const song::Stretch& stretch)
{
    const auto names_item = [&](const NoteEdit& candidate)
    {
        return candidate.command == code.offsets[item] && candidate.stretch == stretch;
    };
    const auto edit = std::ranges::find_if(edits, names_item);
    if (edit != edits.end())
    {
        return &*edit;
    }

    const auto moved = std::ranges::find_if(silent, names_item);
    return moved != silent.end() ? &*moved : nullptr;
}

// The tick of item `i` of block `block` of `code` once `edits` apply: an edit of the stretch `stretch` that moves the
// item moves its tick. `ticks` contains the ticks of the block (BlockTicks). `silent` contains the moves of the silent
// note commands (TakeSilentNote).
int64_t MovedTick(const Code& code, std::size_t block, const std::vector<uint32_t>& ticks,
                  std::span<const NoteEdit> edits, std::span<const NoteEdit> silent, const song::Stretch& stretch,
                  uint32_t i)
{
    const NoteEdit* edit = EditOf(code, edits, silent, i, stretch);
    return int64_t{ticks[i - code.starts[block]]} + (edit != nullptr && !edit->remove ? edit->shift : 0);
}

// The first command of block `block` of `code` that starts a note after tick `start` and at or before tick `end` once
// `edits` apply: a note command, or a command that starts the track's note again. The note command `item`, the
// commands of `ends` and the commands that make no sound (KonamiSilences) don't count. Nor does a command that an
// edit of the same stretch removes. A command that such an edit moves counts at its new tick. `ticks` contains the
// ticks of the block (BlockTicks). `silent` contains the moves of the silent note commands (TakeSilentNote). Of two
// such commands, the one at the earlier tick comes first.
std::optional<uint32_t> StartBetween(const Code& code, std::size_t block, const std::vector<uint32_t>& ticks,
                                     std::span<const NoteEdit> edits, std::span<const NoteEdit> silent,
                                     const NoteEdit& edit, uint32_t item, std::span<const uint32_t> ends, int64_t start,
                                     int64_t end)
{
    const std::vector<Command>& items = *code.items;
    std::optional<uint32_t> first;
    int64_t first_tick = 0;
    for (uint32_t i = code.starts[block]; i < code.starts[block + 1]; ++i)
    {
        if (i == item || std::ranges::find(ends, i) != ends.end() || !StartsKonamiNote(code, items[i], items[item]) ||
            KonamiSilences(code, i, items[item]))
        {
            continue;
        }

        const NoteEdit* other = EditOf(code, edits, silent, i, edit.stretch);
        if (other != nullptr && other->remove)
        {
            continue;
        }

        const int64_t tick = MovedTick(code, block, ticks, edits, silent, edit.stretch, i);
        if (tick > start && tick <= end && (!first || tick < first_tick))
        {
            first = i;
            first_tick = tick;
        }
    }

    return first;
}

// Whether `edits` move or transpose every note that the volume commands after the silent note command `silent` of
// `code` start (KonamiVolumesAfter) as `edit` does: in its stretch, by its shift and its key. A volume command of
// volume 0 starts no note that sounds, and counts for none.
bool EveryStartEdited(const Code& code, uint32_t silent, std::span<const NoteEdit> edits, const NoteEdit& edit)
{
    for (const uint32_t i : KonamiVolumesAfter(code, silent).items)
    {
        if ((*code.items)[i].value.value == 0)
        {
            continue;
        }

        const NoteEdit* other = EditOf(code, edits, {}, i, edit.stretch);
        if (other == nullptr || other->remove || other->shift != edit.shift || other->transpose != edit.transpose)
        {
            return false;
        }
    }

    return true;
}

// Adds to `changes` the change of the silent note command of `edit`, one of `edits`, an edit of the note that the
// volume command at item `item` of `code` starts (KonamiSilentNote). The note command takes the change where it sets
// the key of this note alone (KonamiStartsAlone), or where `edits` move or transpose every note that it sets the key
// of as one (EveryStartEdited). The note command sets the notes' key. A move of the note takes the note command along
// and keeps the ticks between the two commands. `pairs` gains each pair that moves. Any other edit changes only the
// volume command: a new velocity, a new length, a removal and a move. A new key of such a note is emitted before the
// volume command (KeepVolumeStarts).
void TakeSilentNote(const Code& code, uint32_t item, std::span<const NoteEdit> edits, const NoteEdit& edit,
                    std::vector<NoteEdit>& changes, std::vector<MovedPair>& pairs)
{
    const std::optional<uint32_t> silent = KonamiSilentNote(code, item);
    const bool moves = !edit.remove && edit.shift != 0;
    const bool transposes = !edit.remove && edit.transpose != 0;
    if (!silent || (!moves && !transposes) ||
        (!KonamiStartsAlone(code, *silent) && !EveryStartEdited(code, *silent, edits, edit)))
    {
        return;
    }

    // Each note of a group names the note command once.
    if (EditOf(code, changes, {}, *silent, edit.stretch) == nullptr)
    {
        changes.push_back({.command = code.offsets[*silent],
                           .stretch = edit.stretch,
                           .shift = moves ? edit.shift : 0,
                           .transpose = transposes ? edit.transpose : 0});
    }
    if (moves)
    {
        pairs.push_back({*silent, item, edit.stretch, edit.shift});
    }
}

// Throws std::invalid_argument with a message for the user where one of `pairs` would move past another command of
// its block once `changes` apply:
// - a command that starts a note and came before the pair's note command would run at its tick or after it;
// - a command that starts a note and came after the pair's volume command would run at its tick or before it;
// - a rest that came before the volume command would run after it.
// The volume command would then start another key, another volume command would start the pair's key, or the rest
// would end the moved note. A command that moves by the same ticks keeps its place.
void CheckMovedPairs(const Code& code, std::span<const NoteEdit> changes, std::span<const MovedPair> pairs)
{
    const std::vector<Command>& items = *code.items;
    for (const MovedPair& pair : pairs)
    {
        const std::size_t block = BlockOf(code, pair.volume);
        const std::vector<uint32_t> ticks = BlockTicks(code, block);
        const int64_t from = int64_t{ticks[pair.silent - code.starts[block]]} + pair.shift;
        const int64_t to = int64_t{ticks[pair.volume - code.starts[block]]} + pair.shift;
        for (uint32_t i = code.starts[block]; i < code.starts[block + 1]; ++i)
        {
            const bool starts = StartsKonamiNote(code, items[i], items[pair.volume]);
            const bool rest = items[i].kind == Kind::kNoteOff && i < pair.volume;
            const NoteEdit* other = EditOf(code, changes, {}, i, pair.stretch);
            if (i == pair.silent || i == pair.volume || (!starts && !rest) ||
                (other && (other->remove || other->shift == pair.shift)))
            {
                continue;
            }

            const int64_t tick = int64_t{ticks[i - code.starts[block]]} + (other ? other->shift : 0);
            const bool passed = rest ? tick > to : i < pair.silent ? tick >= from : tick <= to;
            if (passed)
            {
                throw std::invalid_argument(kPastNoteOrRest);
            }
        }
    }
}

// Adds the new notes of `additions` to `added`, in their order, and to `rests` the rest after each note that no other
// note or rest cuts first (EditKonamiNotes). `rest` is the command of a rest.
void PlaceAdditions(const Code& code, const Command& rest, std::span<const NewNote> additions,
                    std::vector<Addition>& added, std::vector<Addition>& rests)
{
    const std::vector<Command>& items = *code.items;

    // The ticks of the new notes, by their stretches. Like a rest, a note cuts the note before it.
    std::map<uint32_t, std::set<uint32_t>> new_ticks;
    for (const NewNote& addition : additions)
    {
        new_ticks[addition.stretch.first].insert(addition.tick);
    }

    for (const NewNote& addition : additions)
    {
        Command note;
        note.kind = Kind::kNote;
        note.sample = addition.sample;
        note.index = addition.index;
        note.key = *code.konami == agblib::konami::Revision::kDungeonDiceMonsters && note.sample
                       ? uint8_t{0}
                       : KonamiKey(note, addition.key, *code.konami);
        note.velocity = int64_t{song::KonamiVolumeOf(CheckedByte(addition.velocity, "velocity"), *code.konami,
                                                     note.sample.has_value())} *
                        kOne;
        added.push_back({addition.stretch, addition.tick, note});

        const std::optional<Spot> spot = SpotOf(code, added.back());
        if (!spot)
        {
            continue;
        }

        const std::vector<uint32_t> ticks = BlockTicks(code, spot->block);
        const uint32_t end = spot->tick + addition.length;
        const std::set<uint32_t>& others = new_ticks.at(addition.stretch.first);
        const auto next_new = others.upper_bound(addition.tick);
        bool cut = end > ticks.back() || (next_new != others.end() && *next_new <= addition.tick + addition.length);
        for (uint32_t i = code.starts[spot->block]; i < code.starts[spot->block + 1] && !cut; ++i)
        {
            const uint32_t tick = ticks[i - code.starts[spot->block]];
            cut = (StartsKonamiNote(code, items[i], note) || items[i].kind == Kind::kNoteOff) && tick > spot->tick &&
                  tick <= end;
        }

        // A rest at the tick where the block ends is placed in a later block, behind the commands of that tick
        // (SpotOf). A command there that starts a note cuts the new note first, and the rest would end that command's
        // note.
        const Addition after{addition.stretch, addition.tick + addition.length, rest};
        const std::optional<Spot> rest_spot = cut ? std::nullopt : SpotOf(code, after);
        for (std::size_t block = spot->block + 1; rest_spot && block <= rest_spot->block && !cut; ++block)
        {
            const std::vector<uint32_t> block_ticks = BlockTicks(code, block);
            for (uint32_t i = code.starts[block]; i < code.starts[block + 1] && !cut; ++i)
            {
                cut = (StartsKonamiNote(code, items[i], note) || items[i].kind == Kind::kNoteOff) &&
                      (block < rest_spot->block || block_ticks[i - code.starts[block]] <= rest_spot->tick);
            }
        }
        if (!cut)
        {
            rests.push_back(after);
        }
    }
}

// The item of the volume command that `edit` names as its note in `code`: the command starts the note
// (KonamiSilentNote). Nothing for an edit that names another command.
std::optional<uint32_t> VolumeStartOf(const Code& code, const NoteEdit& edit)
{
    const std::optional<uint32_t> item = ItemAtOffset(code.offsets, edit.command);
    const bool volume = item && song::IsKonamiVolume((*code.items)[*item]);
    return volume ? item : std::nullopt;
}

// Adds to `rests` a rest `rest` at tick `end` of block `block` of `code`, in the stretch of `edit` (EditKonamiNote).
// Throws std::invalid_argument with a message for the user where the stretch doesn't run the block.
void AddRest(const Code& code, const NoteEdit& edit, std::size_t block, int64_t end, const Command& rest,
             std::vector<Addition>& rests)
{
    const std::map<std::size_t, uint32_t> starts = BlockStarts(code, edit.stretch);
    const auto block_start = starts.find(block);
    if (block_start == starts.end())
    {
        throw std::invalid_argument(kNoNoteCommand);
    }

    rests.push_back({edit.stretch, static_cast<uint32_t>(block_start->second + end), rest});
}

// Adds to `changes` the changes of the commands of other notes that make no sound and that the moved note at item
// `item` of `code`, the note of `edit`, now starts before (EditKonamiNote). Such a command ended the note before it,
// and would end the moved note. `end` contains the commands that end the moved note (KonamiEndOf), and the note runs
// from tick `start` to tick `new_end` after the edit. `ticks` contains the ticks of its block (BlockTicks). `silent`
// contains the moves of the silent note commands (TakeSilentNote).
//
// The first moved start between the note before and the command takes the command. A note command that came after the
// command takes it along to its new tick, where the command runs first: the moved note cuts the note before it at its
// start. A command that came after the moved note would run after it there. Before the moved note's new end, it moves
// to that end where no command ends that note and no other note starts first. Otherwise it is removed. At or after
// that end, it stays. In the Eternal Duelist revision, a PSG note command after a note that sounds may only move that
// note's pitch (agblib src/konami/sequencer_wct2004.cpp, Op::kPsgNote): a command after the moved note refuses the
// move there instead. A volume command that starts a note refuses the move: it stays after the rests and the note
// commands before it (VolumeGap). A command that ends a note that an edit moves or lengthens moves with that note,
// and the edit of that note places it.
void PassSilentCommands(const Code& code, const std::vector<uint32_t>& ticks, std::span<const NoteEdit> edits,
                        std::span<const NoteEdit> silent, const NoteEdit& edit, uint32_t item, const KonamiEnd& end,
                        int64_t start, int64_t new_end, std::vector<NoteEdit>& changes)
{
    const std::vector<Command>& items = *code.items;
    const Command& note = items[item];
    const std::size_t block = BlockOf(code, item);
    const uint32_t first = code.starts[block];
    const auto moving = [&](uint32_t i, bool shifts)
    {
        const NoteEdit* other = EditOf(code, edits, {}, i, edit.stretch);
        return other != nullptr && !other->remove && (other->shift != 0 || (!shifts && other->length));
    };
    // Whether another moved start comes first after tick `from`: before `start`, or at `start` and before the item.
    const auto taken_first = [&](int64_t from)
    {
        for (uint32_t j = first; j < code.starts[block + 1]; ++j)
        {
            if (j == item || !StartsKonamiNote(code, items[j], note) || !moving(j, true) ||
                KonamiSilences(code, j, note))
            {
                continue;
            }

            const int64_t moved = MovedTick(code, block, ticks, edits, silent, edit.stretch, j);
            if (moved > from && (moved < start || (moved == start && j < item)))
            {
                return true;
            }
        }
        return false;
    };
    if (edit.shift == 0)
    {
        return;
    }

    // The note that each command ends: the last start before it.
    std::optional<uint32_t> before;
    for (uint32_t i = first; i < code.starts[block + 1]; ++i)
    {
        if (!KonamiSilences(code, i, note))
        {
            before = StartsKonamiNote(code, items[i], note) ? std::optional<uint32_t>(i) : before;
            continue;
        }
        if (i == item || std::ranges::find(end.silent, i) != end.silent.end())
        {
            continue;
        }

        // The moved note takes the command where it is the first moved start after the note before the command and
        // before the command.
        const int64_t from = before ? int64_t{ticks[*before - first]} : -1;
        const int64_t tick = ticks[i - first];
        if (from >= start || start >= tick || (i > item && tick >= new_end) || (before && moving(*before, false)) ||
            taken_first(from))
        {
            continue;
        }

        const bool pitch_moves = *code.konami == agblib::konami::Revision::kEternalDuelist && !note.sample;
        if (note.kind != Kind::kNote || (i > item && pitch_moves))
        {
            throw std::invalid_argument(kPastNoteOrRest);
        }
        const bool ends_moved = i > item && end.silent.empty() &&
                                !StartBetween(code, block, ticks, edits, silent, edit, item, {}, start, new_end);
        if (i < item || ends_moved)
        {
            const int64_t to = i < item ? start : std::min<int64_t>(new_end, ticks.back());
            changes.push_back(
                {.command = code.offsets[i], .stretch = edit.stretch, .shift = static_cast<int32_t>(to - tick)});
            continue;
        }
        changes.push_back({.command = code.offsets[i], .stretch = edit.stretch, .remove = true});
    }
}

// Adds the change of `edit`, one of `edits`, to `changes`: the note's change without its length, then the changes of
// the commands that end it (KonamiEndOf). `rests` gains a new rest that the note's new length takes (EditKonamiNotes).
// `rest` is the command of a rest. `silent` contains the moves of the silent note commands (TakeSilentNote).
//
// The commands that end the note make no sound: a rest, a volume command of volume 0, or a PSG note command at volume
// 0 that sets no key. They move with the note, and after a new length they move to its new end. The note then keeps
// its length. One that would then follow the start of another note cuts that note. A rest or a volume command stops
// at the tick of a note command, and runs first there. Before a volume command that starts a note, it is removed. A
// note command that sets no key is refused there: it could then set a key. The commands of the other notes that the
// moved note now starts before move or are removed (PassSilentCommands). A note command at volume 0 that sets keys
// can't move with the note, and ends it early: that move is refused. Where such a command ends the note at once, a move
// earlier puts a rest at the note's new end.
//
// Throws std::invalid_argument with a message for the user for a length past the next note or the end of the note's
// part of the track, and for a move that the commands around the note refuse.
void EditKonamiNote(const Code& code, const Command& rest, std::span<const NoteEdit> edits,
                    std::span<const NoteEdit> silent, const NoteEdit& edit, std::vector<NoteEdit>& changes,
                    std::vector<Addition>& rests)
{
    const std::vector<Command>& items = *code.items;

    // The note command before a volume command that starts the note sets the key (TakeSilentNote).
    const std::optional<uint32_t> volume = VolumeStartOf(code, edit);
    NoteEdit change = edit;
    change.length.reset();
    change.transpose = volume ? 0 : change.transpose;
    changes.push_back(change);
    if (edit.remove || (!edit.length && edit.shift == 0))
    {
        return;
    }

    const uint32_t item = volume ? *volume : NoteAt(code, edit.command);
    const std::size_t block = BlockOf(code, item);
    const std::vector<uint32_t> ticks = BlockTicks(code, block);
    const auto tick_of = [&](uint32_t i)
    {
        return int64_t{ticks[i - code.starts[block]]};
    };
    const auto moved_tick = [&](uint32_t i)
    {
        return MovedTick(code, block, ticks, edits, silent, edit.stretch, i);
    };

    const int64_t last_tick = ticks.back();
    const int64_t start = tick_of(item) + edit.shift;
    const KonamiEnd end = KonamiEndOf(code, item);
    const auto start_between = [&](int64_t from, int64_t to)
    {
        return StartBetween(code, block, ticks, edits, silent, edit, item, end.silent, from, to);
    };

    // Where the note ends after the edit.
    const int64_t old_end = !end.silent.empty() ? tick_of(end.silent.front())
                            : end.next          ? tick_of(*end.next)
                                                : last_tick;
    int64_t new_end = old_end + edit.shift;
    if (edit.length)
    {
        new_end = start + *edit.length;
        const std::optional<uint32_t> next = start_between(start, new_end - 1);
        if (next)
        {
            throw std::invalid_argument(song::IsKonamiSilentNote(items[*next]) ? kPastKeyCommand : kPastNextNote);
        }
        if (new_end > last_tick)
        {
            throw std::invalid_argument(kPastSectionEnd);
        }
    }

    PassSilentCommands(code, ticks, edits, silent, edit, item, end, start, new_end, changes);

    if (end.silent.empty())
    {
        // A note command at volume 0 that sets keys ends the note at once. A new length or a move earlier puts a rest
        // at the note's new end. A later end can't pass the command while the note stays before it. A note that moves
        // past it ends at the next note.
        const bool key_end = end.next && song::IsKonamiSilentNote(items[*end.next]) && start < tick_of(*end.next) &&
                             EditOf(code, edits, silent, *end.next, edit.stretch) == nullptr;
        if (edit.length || key_end)
        {
            if (!edit.length && edit.shift > 0)
            {
                throw std::invalid_argument(kKeyCommandEndsNote);
            }
            if (new_end < (end.next ? moved_tick(*end.next) : last_tick) && !start_between(start, new_end))
            {
                AddRest(code, edit, block, new_end, rest, rests);
            }
        }

        return;
    }

    // The commands that end the note move with it, as far as the start of another note.
    for (const uint32_t ending : end.silent)
    {
        const int64_t to = std::min(tick_of(ending) + (new_end - old_end), last_tick);
        const std::optional<uint32_t> next = start_between(start, to);
        const auto move_to = [&](int64_t tick)
        {
            if (tick != tick_of(ending))
            {
                changes.push_back({.command = code.offsets[ending],
                                   .stretch = edit.stretch,
                                   .shift = static_cast<int32_t>(tick - tick_of(ending))});
            }
        };
        if (!next)
        {
            move_to(to);
            continue;
        }

        // A rest or a volume command runs before a note command of its tick. A moved note command that came before it
        // would run first.
        const int64_t next_tick = moved_tick(*next);
        const bool first = items[*next].kind == Kind::kNote && items[ending].kind != Kind::kNote &&
                           (*next > ending || EditOf(code, edits, silent, *next, edit.stretch) == nullptr);
        if (song::IsKonamiSilentNote(items[*next]) && ending == end.silent.front() && (next_tick < to || !first))
        {
            throw std::invalid_argument(edit.length ? kPastKeyCommand : kKeyCommandEndsNote);
        }
        if (first)
        {
            move_to(next_tick);
            continue;
        }
        if (items[ending].kind == Kind::kNote || items[*next].kind == Kind::kNote)
        {
            throw std::invalid_argument(std::string(kMoveChangesNote));
        }
        changes.push_back({.command = code.offsets[ending], .stretch = edit.stretch, .remove = true});
    }
}

// Why an edit of a song is refused: the check can't follow one of its tracks (WalkSong). Each text names what the
// walk met on the track.
constexpr std::string_view kCallInCall =
    "Can't edit this song here. One of its tracks calls inside a call. Edit its commands in the List Editor.";
constexpr std::string_view kCallOutside =
    "Can't edit this song here. One of its tracks calls commands outside the song. Edit its commands in the List "
    "Editor.";
constexpr std::string_view kLoopInCall =
    "Can't edit this song here. One of its tracks starts a loop inside a call. Edit its commands in the List Editor.";
constexpr std::string_view kRunsIntoBytes =
    "Can't edit this song here. One of its tracks runs into bytes that aren't "
    "commands. Edit its commands in the List Editor.";
constexpr std::string_view kNoEnd =
    "Can't edit this song here. One of its tracks has no end. Edit its commands in the List Editor.";

// Why an edit is refused that makes a loop of the song cut a track short, on a song whose loops cut no track before
// the edit (WalkSong). The first two are for a note command at the time of the song's first loop or later. The note
// would never play. The last two are for a note command that only the later loops cut. The note would play once,
// before the first loop, and never after it. Only a note command reaches these texts. No edit of notes or settings
// adds or moves a loop point (WhyFixedInTime in notes.cpp).
constexpr std::string_view kAddAfterLoop = "Can't add a note there. The song loops before it would play.";
constexpr std::string_view kMoveAfterLoop = "Can't move this note there. The song loops before it would play.";
constexpr std::string_view kAddInLaterLoop = "Can't add a note there. It wouldn't play after the song loops.";
constexpr std::string_view kMoveInLaterLoop = "Can't move this note there. It wouldn't play after the song loops.";

// Why an edit is refused that doesn't say where each command or each track's start went. No edit of notes or settings
// does that.
constexpr std::string_view kUnmapped = "Can't make this edit here. Edit the song's commands in the List Editor.";

// The commands that a track runs, in the driver's order: runs of items (song::KonamiRun). The first runs are the
// track's way from its start to its end or to the song's loop. Where the loop starts the track again, the runs of a
// second pass follow.
struct TrackWalk
{
    std::vector<song::KonamiRun> runs;
    std::optional<uint32_t> loop_point; // the item after the last loop point that the track passed
    bool ended = false;
    bool restarts = false;                   // the track's end leaves it ready for a loop of the song
    std::optional<std::string_view> stopped; // why the walk doesn't follow the track, as a message for the user

    // The times of the first pass, in the unit of the waits: the time that the pass took, the time of its last note
    // command or loop point, and the time at which it reached a loop of the song.
    bool first_pass = true;
    int64_t time = 0;
    std::optional<int64_t> last_state;
    uint32_t last_state_item = 0; // the item of that note command or loop point
    int64_t loop_time = 0;        // the time of `loop_point`, or 0 at the track's start
    std::optional<int64_t> loops_at;
};

// Adds to `walk` the runs of the items of `items` from `first` up to `end`, in the order in which a track of Konami's
// driver runs them. A call plays the commands of its range and returns (`ranges`). An end or a loop of the song ends
// the walk. A loop point moves the place where the track starts again. `called` is set inside a call. Returns false,
// with the reason in `walk.stopped`, for a way that the walk doesn't follow: a call inside a call, a call without a
// range, a loop point inside a call, and bytes that aren't commands. The driver keeps one return address, and a call
// inside a call replaces it.
bool WalkRange(const std::vector<Command>& items, std::span<const KonamiCallRange> ranges, uint32_t first, uint32_t end,
               bool called, TrackWalk& walk)
{
    uint32_t start = first;
    for (uint32_t item = first; item < end && item < items.size(); ++item)
    {
        const Command& command = items[item];
        if (command.kind == Kind::kData || (called && command.kind == Kind::kLoopStart))
        {
            walk.stopped = command.kind == Kind::kData ? kRunsIntoBytes : kLoopInCall;
            return false;
        }

        if (walk.first_pass)
        {
            walk.time += command.kind == Kind::kWait ? command.value.value : 0;
            if (command.kind == Kind::kNote || command.kind == Kind::kLoopStart)
            {
                walk.last_state = walk.time;
                walk.last_state_item = item;
            }
        }

        if (command.kind == Kind::kLoopStart)
        {
            walk.loop_point = item + 1;
            walk.loop_time = walk.first_pass ? walk.time : walk.loop_time;
        }
        else if (command.kind == Kind::kCall)
        {
            const auto range =
                std::ranges::find_if(ranges, [item](const KonamiCallRange& each) { return each.call == item; });
            if (called || range == ranges.end())
            {
                walk.stopped = called ? kCallInCall : kCallOutside;
                return false;
            }

            walk.runs.emplace_back(start, item + 1);
            if (!WalkRange(items, ranges, range->first, range->end, true, walk))
            {
                return false;
            }
            if (walk.ended)
            {
                return true;
            }

            start = item + 1;
        }
        else if (command.kind == Kind::kEnd || command.kind == Kind::kLoopEnd)
        {
            // An end with index 0 leaves the track ready for the song's loop. The others end it for good.
            walk.runs.emplace_back(start, item + 1);
            walk.ended = true;
            walk.restarts = command.kind == Kind::kLoopEnd || command.index == 0;
            walk.loops_at =
                walk.first_pass && command.kind == Kind::kLoopEnd ? std::optional(walk.time) : walk.loops_at;
            return true;
        }
    }

    walk.runs.emplace_back(start, end);
    return true;
}

// One pass of the track over `items` from item `from`, added to `walk` (WalkRange). `walk.stopped` is set for a way
// that the walk doesn't follow, and for a track that runs past the last command.
void WalkPass(const std::vector<Command>& items, std::span<const KonamiCallRange> ranges, uint32_t from,
              TrackWalk& walk)
{
    walk.ended = false;
    if (WalkRange(items, ranges, from, static_cast<uint32_t>(items.size()), false, walk) && !walk.ended)
    {
        walk.stopped = kNoEnd;
    }
}

// The walks of the tracks of a song, by the item where each track starts, and why the check doesn't follow the song,
// as a message for the user. `apart` is set where a track that the loop starts again ends at another time than the
// song loops.
struct SongWalk
{
    std::map<uint32_t, TrackWalk> tracks;
    std::optional<std::string_view> stopped;
    uint32_t cut_item =
        0; // for kKonamiLoopCutsTrack: the last note command or loop point of the track that the loop cuts
    bool later_cut = false; // for kKonamiLoopCutsTrack: the first loop cuts no track, and a later one does
    bool apart = false;
};

// The walk of the tracks that start at `entries` of `items`: the first pass of each and, where the song loops, a
// second pass.
// The first track that reaches a loop of the song starts every track again that hasn't ended for good. Each starts at
// the last loop point that it passed, or at its start, and keeps its key (agblib src/konami/sequencer.cpp, Step,
// ResetTracks and Op::kLoopPoint). A volume command at the top of the loop then starts the key of the last note command
// of the first pass. A third pass starts as the second one does.
// A loop cuts a longer track short. The walk follows each pass of a track to the track's end. That is right while the
// loop cuts the track after its last note command and loop point: its key and its loop point are then the ones that
// the driver has at the cut. The first loop comes at the earliest time at which a track reaches a loop of the song.
// Each later loop comes one loop length after the loop before it. The loop length is the shortest time from a track's
// loop point to its loop of the song. In a song with an intro, a track without a loop point starts every later pass
// at its start, and the later loops cut it earlier than the first one did. A song with a track that runs a note
// command or a loop point at the time of a cut or later is not followed (kKonamiLoopCutsTrack): the driver starts the
// next pass with another key or at another place than the walk would. The tracks of every song that the sequence
// contains count together here. The reader shows a song until the state of its tracks repeats (song::ReadSequence).
// That is the first pass, and the second pass too where a track starts it with another key. The walk checks both
// passes, whatever the reader shows.
SongWalk WalkSong(const std::vector<Command>& items, std::span<const KonamiCallRange> ranges,
                  std::span<const std::optional<uint32_t>> entries)
{
    SongWalk song;
    std::optional<int64_t> loop;
    for (const std::optional<uint32_t>& entry : entries)
    {
        if (!entry || song.tracks.contains(*entry))
        {
            continue;
        }

        TrackWalk& walk = song.tracks[*entry];
        WalkPass(items, ranges, *entry, walk);
        if (walk.stopped)
        {
            song.stopped = walk.stopped;
            return song;
        }

        walk.first_pass = false;
        loop = walk.loops_at && (!loop || *walk.loops_at < *loop) ? walk.loops_at : loop;
    }

    if (!loop)
    {
        return song;
    }

    // A track that ended for good before the loop stays ended.
    const auto restarted = [&loop](const TrackWalk& walk)
    {
        return walk.restarts || walk.time >= *loop;
    };
    int64_t length = *loop;
    for (const auto& [entry, walk] : song.tracks)
    {
        length = walk.loops_at ? std::min(length, *walk.loops_at - walk.loop_time) : length;
    }

    // The first loop cuts a track at the time `loop`, and each later one a loop length after the track's loop point.
    for (const bool later : {false, true})
    {
        for (const auto& [entry, walk] : song.tracks)
        {
            const int64_t cut = later ? walk.loop_time + length : *loop;
            if (restarted(walk) && walk.last_state && *walk.last_state >= cut && (!later || length > 0))
            {
                song.stopped = kKonamiLoopCutsTrack;
                song.cut_item = walk.last_state_item;
                song.later_cut = later;
                return song;
            }
        }
    }

    for (auto& [entry, walk] : song.tracks)
    {
        if (!restarted(walk))
        {
            continue;
        }

        song.apart = song.apart || walk.time != *loop;
        WalkPass(items, ranges, walk.loop_point.value_or(entry), walk);
        if (walk.stopped)
        {
            song.stopped = walk.stopped;
            return song;
        }
    }

    return song;
}

// The items where the tracks of sequence `sequence` of `file` start, by the fields of the song table. A field that
// names no item of the sequence has nothing.
std::vector<std::optional<uint32_t>> TrackEntries(const format::File& file, uint32_t sequence)
{
    std::vector<std::optional<uint32_t>> entries;
    for (const ntdlib::sar::Field& field : file.native->fields)
    {
        entries.push_back(NamesItemOf(*file.native, field.to, sequence) ? std::optional(field.to.offset)
                                                                        : std::nullopt);
    }

    return entries;
}

// Whether the edit `edited` of sequence `sequence` of `before` moved the volume command at item `item`. The command
// is item `now` after the edit. A moved command runs at another tick of its block, or in another block.
bool VolumeMoved(const format::File& before, const Edited& edited, uint32_t sequence, uint32_t item, uint32_t now)
{
    const Code was = Examine(before, sequence);
    const Code is = Examine(edited.file, sequence);
    const std::size_t block = BlockOf(was, item);
    return is.starts.size() != was.starts.size() || BlockOf(is, now) != block ||
           BlockTicks(was, block)[item - was.starts[block]] != BlockTicks(is, block)[now - is.starts[block]];
}

// Each time that a track runs each volume command (C0-CF) of `items` along `walk`, by the volume command's item and in
// the order of the walk (song::KonamiVolumeStartsAlong).
using VolumeTimes = std::map<uint32_t, std::vector<song::KonamiRunStart>>;

VolumeTimes VolumeTimesOf(const std::vector<Command>& items, const TrackWalk& walk, agblib::konami::Revision revision)
{
    VolumeTimes times;
    for (const song::KonamiRunStart& start : song::KonamiVolumeStartsAlong(items, walk.runs, revision))
    {
        times[start.volume].push_back(start);
    }

    return times;
}

// Whether `command` decides which note command a track runs before a volume command: a note command, a volume command
// that starts notes, a call, a loop point, a loop of the song or an end.
bool OrdersVolumeStarts(const Command& command)
{
    return command.kind == Kind::kNote || song::IsKonamiVolume(command) || command.kind == Kind::kCall ||
           command.kind == Kind::kLoopStart || command.kind == Kind::kLoopEnd || command.kind == Kind::kEnd;
}

// Whether the edit `edited` keeps every command in its order, and adds and removes none of those that order the volume
// starts (OrdersVolumeStarts). `was` are the items before the edit and `now` the items after it. `from` maps each item
// after the edit to its item before the edit. Such an edit changes values and lengths, and every volume command follows
// the note command that it followed before.
bool KeepsCommandOrder(const std::vector<Command>& was, const std::vector<Command>& now, const Edited& edited,
                       const std::vector<std::optional<uint32_t>>& from)
{
    std::optional<uint32_t> last;
    for (uint32_t i = 0; i < was.size(); ++i)
    {
        const std::optional<uint32_t> place = edited.items[i];
        if (place ? (last && *place <= *last) || *place >= now.size() || now[*place].kind != was[i].kind ||
                        now[*place].index != was[i].index
                  : OrdersVolumeStarts(was[i]))
        {
            return false;
        }

        last = place ? place : last;
    }

    for (uint32_t i = 0; i < now.size(); ++i)
    {
        if (!from[i] && OrdersVolumeStarts(now[i]))
        {
            return false;
        }
    }

    return true;
}

// The waits of `items` between the commands that order the volume starts (OrdersVolumeStarts), in the order of the
// items: the sum before each such command, and the sum after the last one. Two lists of items with those commands in
// the same order and with the same sums run each of them at the same time.
std::vector<int64_t> WaitsBetween(const std::vector<Command>& items)
{
    std::vector<int64_t> waits = {0};
    for (const Command& command : items)
    {
        if (OrdersVolumeStarts(command))
        {
            waits.push_back(0);
        }

        waits.back() += command.kind == Kind::kWait ? command.value.value : 0;
    }

    return waits;
}

// The item before the edit `edited` of each item after it, for `size` items after it. A new command has none.
std::vector<std::optional<uint32_t>> ItemsBefore(const Edited& edited, std::size_t size)
{
    std::vector<std::optional<uint32_t>> from(size);
    for (uint32_t i = 0; i < edited.items.size(); ++i)
    {
        if (edited.items[i] && *edited.items[i] < from.size())
        {
            from[*edited.items[i]] = i;
        }
    }

    return from;
}

// Whether each note command of `was` that the edit `edited` keeps has its key, sample and index in `now`.
bool KeepsKeys(const std::vector<Command>& was, const std::vector<Command>& now, const Edited& edited)
{
    for (uint32_t i = 0; i < was.size(); ++i)
    {
        const std::optional<uint32_t> place = edited.items[i];
        if (place && was[i].kind == Kind::kNote &&
            (now[*place].key != was[i].key || now[*place].sample != was[i].sample || now[*place].index != was[i].index))
        {
            return false;
        }
    }

    return true;
}

// Looks for a note command among the items `first` up to `end` of `items` that a track runs in one frame
// (NoteAfterInFrame). `note` gets the first one. A call runs the commands of its range (`ranges`) in the same frame,
// and the track then goes on after the call. `called` is set inside a call. Returns false where the scan ends before
// `end`: at a note command, a wait that isn't 0, an end, a jump, a return, a loop of the song, bytes that aren't
// commands, a call without a range or a call inside a call.
bool NoteInFrame(const std::vector<Command>& items, std::span<const KonamiCallRange> ranges, uint32_t first,
                 uint32_t end, bool called, std::optional<uint32_t>& note)
{
    for (uint32_t i = first; i < end && i < items.size(); ++i)
    {
        const Kind kind = items[i].kind;
        if (kind == Kind::kNote)
        {
            note = i;
            return false;
        }
        if (kind == Kind::kCall)
        {
            const auto range = std::ranges::find(ranges, i, &KonamiCallRange::call);
            if (called || range == ranges.end() || !NoteInFrame(items, ranges, range->first, range->end, true, note))
            {
                return false;
            }
        }
        else if ((kind == Kind::kWait && items[i].value.value != 0) || kind == Kind::kEnd || kind == Kind::kJump ||
                 kind == Kind::kReturn || kind == Kind::kLoopEnd || kind == Kind::kData)
        {
            return false;
        }
    }

    return true;
}

// The note command that runs after the volume command at item `volume` of `items` in the same frame, before the next
// wait that isn't 0: in the commands after it, or at the start of the commands of a call (NoteInFrame). `ranges` are
// the ranges of the calls of `items`. The note command then starts its note or moves its pitch, and the note of the
// volume command doesn't play. Nothing where a wait, an end, a jump or a return comes first.
std::optional<uint32_t> NoteAfterInFrame(const std::vector<Command>& items, std::span<const KonamiCallRange> ranges,
                                         uint32_t volume)
{
    std::optional<uint32_t> note;
    NoteInFrame(items, ranges, volume + 1, static_cast<uint32_t>(items.size()), false, note);
    return note;
}

// The key to emit before a volume command that a track runs at the times `times` before an edit, and at `now_times`
// after it, for its note on track `number` of the two (song::KonamiNoteStartsOn): a PSG note command at volume 0 with
// the key of `old_note` and `transpose` semitones more. Nothing where no key can be emitted there: a note command
// would change more than the key at one of the times (song::KonamiRunStart::resets), the times have different keys,
// or the note isn't a PSG note.
std::optional<Command> EmittedKey(const std::vector<Command>& was, std::span<const song::KonamiRunStart> times,
                                  std::span<const song::KonamiRunStart> now_times, std::size_t number,
                                  const Command& old_note, int transpose, agblib::konami::Revision revision)
{
    if (old_note.sample)
    {
        return std::nullopt;
    }

    const auto resets = [](const song::KonamiRunStart& start)
    {
        return start.resets;
    };
    if (std::ranges::any_of(times, resets) || std::ranges::any_of(now_times, resets))
    {
        return std::nullopt;
    }

    for (const song::KonamiRunStart& time : times)
    {
        const std::optional<uint32_t> note = time.notes[number];
        if (!note || was[*note].kind != Kind::kNote || was[*note].sample || was[*note].key != old_note.key)
        {
            return std::nullopt;
        }
    }

    Command key = old_note;
    key.key = note_detail::KonamiKey(key, old_note.key + transpose, revision);
    key.velocity = 0;
    key.encoding = {};
    key.bytes.clear();
    return key;
}

// The most rounds of emitted keys (KeepVolumeStarts). An emitted key sets the key of the volume commands after it, up
// to the next note command, and the next of them can take one too. A round puts in every key that the round before it
// made necessary.
constexpr int kMostKeyRounds = 8;

// KeepKonamiVolumeStarts. Each volume command after the edit takes the key of the last note command that its track ran
// before it (song::KonamiNoteCommandBefore, the rule of the reader), each time that the track runs it. That key, with
// its sample and index, has to be the one before the edit, with the new key where the edit names the note. Where a
// note command would change more than the key at the volume command (song::KonamiRunStart::resets), it also has to be
// the same note command as before. A volume command of volume 0 starts its channel at no level, and the reader shows
// no note for it. It is left out, before and after the edit.
// A song without a volume command after the edit has nothing to keep. Neither has an edit that keeps the commands in
// their order, adds or removes no note command and no volume command (KeepsCommandOrder), keeps the time of each of
// them (WaitsBetween), keeps the key of each note command (KeepsKeys) and names no new key of a volume command's note:
// a new velocity, a new length or a setting's new value. For any other edit, the check walks each track's commands in
// the driver's order, before and after the edit (WalkSong), and takes the rule's note command for each time that the
// track runs a volume command (song::KonamiVolumeStartsAlong). Commands that two tracks run count for each of them.
// Such an edit of a song with a track that the walk doesn't follow is refused. So is an edit that doesn't say where
// each command went. An edit after which a track runs a volume command more or fewer times is refused as a move. So is
// an edit that puts a note command after a volume command that starts a note in one frame, by a move of either
// (NoteAfterInFrame). Where a key differs, a key is emitted before the volume command (EmittedKey). The walk after the
// keys goes in again, until no key differs. Where an emitted key would change another start, the walk shows it, not a
// model of the driver: the walk doesn't run the driver's frames, and a start that only the frames change can get past
// it.
Edited KeepVolumeStarts(const format::File& before, Edited edited, uint32_t sequence,
                        const std::map<uint32_t, int>& named)
{
    const ntdlib::commands::Sequence& old = *before.sequences[sequence];
    const std::vector<Command>& was = old.items;
    if (std::ranges::none_of(edited.file.sequences[sequence]->items, song::IsKonamiVolume))
    {
        return edited;
    }

    if (edited.items.size() != was.size())
    {
        throw std::invalid_argument(std::string(kUnmapped));
    }

    const agblib::konami::Revision revision = *KonamiOf(ConsoleOf(before));
    const std::vector<Command>& edited_items = edited.file.sequences[sequence]->items;
    const bool keeps_order = KeepsCommandOrder(was, edited_items, edited, ItemsBefore(edited, edited_items.size())) &&
                             WaitsBetween(was) == WaitsBetween(edited_items);
    const bool no_new_keys = std::ranges::all_of(named, [](const auto& entry) { return entry.second == 0; });
    const bool transposes = !no_new_keys || !KeepsKeys(was, edited_items, edited);
    if (keeps_order && !transposes)
    {
        return edited;
    }

    // A note that a volume command starts doesn't play before a note command in one frame (NoteAfterInFrame). An edit
    // that moves a note command there, or moves such a note there, is refused. A new note there takes the place of the
    // note, as a new note at the tick of any note does. A volume point moved there sets the level that the note command
    // then replaces.
    const std::vector<std::optional<uint32_t>> came_from = ItemsBefore(edited, edited_items.size());
    const std::vector<KonamiCallRange> was_ranges = KonamiCallRanges(old);
    const std::vector<KonamiCallRange> edited_ranges =
        KonamiCallRangesAfter(old, *edited.file.sequences[sequence], edited);
    for (uint32_t volume = 0; volume < edited_items.size(); ++volume)
    {
        const std::optional<uint32_t> old_volume = came_from[volume];
        const std::optional<uint32_t> note = old_volume && song::IsKonamiVolume(edited_items[volume]) &&
                                                     edited_items[volume].value.value != 0 &&
                                                     !NoteAfterInFrame(was, was_ranges, *old_volume)
                                                 ? NoteAfterInFrame(edited_items, edited_ranges, volume)
                                                 : std::nullopt;
        if (!note || !came_from[*note] || !KonamiStartsNoteAgain(edited_items[volume], edited_items[*note], revision))
        {
            continue;
        }
        if (!VolumeMoved(before, edited, sequence, *old_volume, volume))
        {
            throw std::invalid_argument(std::string(kMoveChangesNote));
        }
        if (named.contains(*old_volume))
        {
            throw std::invalid_argument(std::string(kKonamiVolumeStartsNote));
        }
    }

    // In a song that the walk doesn't follow, a new key of a note command changes the notes that volume commands start
    // at that key too.
    const std::vector<std::optional<uint32_t>> entries = TrackEntries(before, sequence);
    const SongWalk old_song = WalkSong(was, KonamiCallRanges(old), entries);
    if (old_song.stopped && keeps_order)
    {
        return edited;
    }
    if (old_song.stopped)
    {
        throw std::invalid_argument(std::string(*old_song.stopped));
    }

    for (int round = 0;; ++round)
    {
        const ntdlib::commands::Sequence& changed = *edited.file.sequences[sequence];
        const std::vector<Command>& now = changed.items;
        const std::vector<std::optional<uint32_t>> from = ItemsBefore(edited, now.size());
        const std::vector<std::optional<uint32_t>> new_entries = TrackEntries(edited.file, sequence);
        if (new_entries.size() != entries.size())
        {
            throw std::invalid_argument(std::string(kUnmapped));
        }

        // Refuses the edit that took the volume command at item `volume` from the note command `old_command` to
        // `new_command`. A new note in front of a call's commands shortens their first wait. The volume command then
        // runs at another tick of its block, and the new note is still the cause. A key that an earlier round wrote is
        // new too, and the edit that made it write the key is the cause.
        const auto refuse =
            [&](uint32_t volume, std::optional<uint32_t> old_command, std::optional<uint32_t> new_command)
        {
            const auto name = named.find(*from[volume]);
            if ((name != named.end() && name->second != 0) ||
                (old_command && new_command && from[*new_command] == old_command))
            {
                throw std::invalid_argument(std::string(kKonamiKeyChangesNote));
            }
            if (new_command && !from[*new_command] &&
                std::ranges::find(edited.added, *new_command) != edited.added.end())
            {
                throw std::invalid_argument(std::string(kAddChangesNote));
            }
            if (new_command && !from[*new_command] && transposes)
            {
                throw std::invalid_argument(std::string(kKonamiKeyChangesNote));
            }
            if (old_command && !edited.items[*old_command])
            {
                throw std::invalid_argument(std::string(kRemoveChangesNote));
            }
            if (VolumeMoved(before, edited, sequence, *from[volume], volume))
            {
                throw std::invalid_argument(std::string(kKonamiVolumeStartsNote));
            }

            throw std::invalid_argument(std::string(kMoveChangesNote));
        };

        // Whether the note command `new_command` gives the volume command the note that `old_command` gave it before
        // the edit, with `transpose` semitones more.
        const auto keeps =
            [&](std::optional<uint32_t> old_command, std::optional<uint32_t> new_command, bool resets, int transpose)
        {
            if (!old_command || !new_command)
            {
                return !old_command && !new_command;
            }

            const Command& old_note = was[*old_command];
            const Command& new_note = now[*new_command];
            return new_note.key == old_note.key + transpose && old_note.sample == new_note.sample &&
                   old_note.index == new_note.index && (!resets || from[*new_command] == old_command);
        };

        const SongWalk new_song = WalkSong(now, KonamiCallRangesAfter(old, changed, edited), new_entries);
        if (new_song.stopped)
        {
            // The song is followed as it is, and the edit would make its loop cut a track: the text is about the edit.
            const bool cuts = *new_song.stopped == kKonamiLoopCutsTrack;
            const bool added = cuts && now[new_song.cut_item].kind == Kind::kNote && !from[new_song.cut_item];
            const std::string_view add = new_song.later_cut ? kAddInLaterLoop : kAddAfterLoop;
            const std::string_view move = new_song.later_cut ? kMoveInLaterLoop : kMoveAfterLoop;
            throw std::invalid_argument(std::string(!cuts ? *new_song.stopped : added ? add : move));
        }

        // The key to emit before each volume command, by its item after the edit.
        std::map<uint32_t, Command> keys;
        std::set<std::pair<uint32_t, uint32_t>> walked;
        for (std::size_t field = 0; field < entries.size(); ++field)
        {
            if (!entries[field] && !new_entries[field])
            {
                continue;
            }
            if (!entries[field] || !new_entries[field])
            {
                throw std::invalid_argument(std::string(kUnmapped));
            }
            if (!walked.emplace(*entries[field], *new_entries[field]).second)
            {
                continue;
            }

            const TrackWalk& old_walk = old_song.tracks.at(*entries[field]);
            const TrackWalk& new_walk = new_song.tracks.at(*new_entries[field]);

            // The track can run a volume command more than once: in a call's commands, and on the second pass. Each
            // time after the edit is compared with the same time before it. An edit that moves a volume command into
            // a call's commands or out of them changes how often the command runs, and how often its note starts.
            const VolumeTimes old_times = VolumeTimesOf(was, old_walk, revision);
            for (const auto& [volume, new_notes] : VolumeTimesOf(now, new_walk, revision))
            {
                // A volume command of volume 0 starts no note that sounds, before and after the edit.
                if (!from[volume] || (now[volume].value.value == 0 && was[*from[volume]].value.value == 0))
                {
                    continue;
                }

                const auto old_notes = old_times.find(*from[volume]);
                if (old_notes == old_times.end() || old_notes->second.size() != new_notes.size())
                {
                    throw std::invalid_argument(std::string(VolumeMoved(before, edited, sequence, *from[volume], volume)
                                                                ? kKonamiVolumeStartsNote
                                                                : kMoveChangesNote));
                }

                const auto name = named.find(*from[volume]);
                const int transpose = name != named.end() ? name->second : 0;
                for (std::size_t time = 0; time < new_notes.size(); ++time)
                {
                    // A note command of the track, or of the track before it, can set the key
                    // (song::KonamiNoteStartsOn).
                    const bool resets = old_notes->second[time].resets || new_notes[time].resets;
                    for (const std::size_t number : {0U, 1U})
                    {
                        const std::optional<uint32_t> old_command = old_notes->second[time].notes[number];
                        const std::optional<uint32_t> new_command = new_notes[time].notes[number];
                        if ((!old_command && !new_command) || keeps(old_command, new_command, resets, transpose) ||
                            !KonamiStartsNoteAgain(now[volume], new_command ? now[*new_command] : was[*old_command],
                                                   revision))
                        {
                            continue;
                        }

                        const std::optional<Command> key = old_command && round < kMostKeyRounds
                                                               ? EmittedKey(was, old_notes->second, new_notes, number,
                                                                            was[*old_command], transpose, revision)
                                                               : std::nullopt;
                        if (!key)
                        {
                            refuse(volume, old_command, new_command);
                        }

                        const auto [placed, added] = keys.emplace(volume, *key);
                        if (!added && placed->second.key != key->key)
                        {
                            refuse(volume, old_command, new_command);
                        }
                    }
                }
            }
        }

        if (keys.empty())
        {
            return edited;
        }

        // A key sets the key of the volume commands after it up to the next note command. A later key that is the same,
        // with no note command, call or jump between, is left out. The next round checks every volume command again.
        for (auto key = keys.begin(); key != keys.end() && std::next(key) != keys.end();)
        {
            const auto next = std::next(key);
            const bool same = next->second.key == key->second.key && next->second.sample == key->second.sample &&
                              next->second.index == key->second.index;
            const bool apart =
                std::any_of(now.begin() + key->first + 1, now.begin() + next->first, [](const Command& command)
                            { return command.kind == Kind::kNote || ntdlib::commands::HasTarget(command.kind); });
            if (same && !apart)
            {
                keys.erase(next);
            }
            else
            {
                key = next;
            }
        }

        // The keys go in from the last one back, and the items before each stay where they are.
        ntdlib::commands::Sequence keyed = changed;
        for (auto key = keys.rbegin(); key != keys.rend(); ++key)
        {
            InsertKonamiCommand(edited, keyed, sequence, key->first, key->second);
        }

        edited.file.sequences[sequence] = std::move(keyed);
    }
}

// Adds the notes that the volume commands of `times`, the volume commands that one track runs, start again to
// `restarts` (KonamiRestarts).
void CountRestarts(const std::vector<Command>& items, const VolumeTimes& times, agblib::konami::Revision revision,
                   KonamiRestarts& restarts)
{
    const auto silent = [&items](uint32_t note)
    {
        return song::IsKonamiSilentNote(items[note]);
    };
    const auto same_key = [&items](uint32_t one, uint32_t other)
    {
        return items[one].key == items[other].key && items[one].sample == items[other].sample &&
               items[one].index == items[other].index;
    };
    std::map<uint32_t, std::size_t> groups;
    for (const auto& [volume, runs] : times)
    {
        if (items[volume].value.value == 0)
        {
            continue;
        }

        // Outside the Dungeon Dice Monsters revision, a note command starts its note on the track after it too
        // (song::KonamiNoteStartsOn). Each volume command counts once: for its track where a note command of the track
        // came before it, and else for the track after it.
        const auto with_note = [&runs](std::size_t number)
        {
            return std::ranges::find_if(
                runs, [number](const song::KonamiRunStart& start) { return start.notes[number].has_value(); });
        };
        const std::size_t number = with_note(0) != runs.end() ? 0 : 1;
        if (with_note(number) == runs.end())
        {
            ++restarts.without_note;
            continue;
        }

        const uint32_t first = *with_note(number)->notes[number];
        if (!KonamiStartsNoteAgain(items[volume], items[first], revision))
        {
            continue;
        }

        bool all_silent = true;
        bool one_command = true;
        bool differ = false;
        bool rated = false;
        bool programmed = false;
        for (const song::KonamiRunStart& start : runs)
        {
            const std::optional<uint32_t> note = start.notes[number];
            all_silent = all_silent && (!note || silent(*note));
            one_command = one_command && note == first;
            differ = differ || !note || !same_key(*note, first);
            rated = rated || start.resets;
            programmed = programmed || start.program;
        }

        ++(all_silent ? restarts.after_silent : restarts.after_audible);
        restarts.level_differs += !all_silent && items[volume].value.value != items[first].velocity ? 1 : 0;
        restarts.keys_differ += differ ? 1 : 0;
        restarts.rated += rated ? 1 : 0;
        restarts.programmed += programmed ? 1 : 0;
        if (one_command)
        {
            ++groups[first];
        }
    }

    for (const auto& [note, size] : groups)
    {
        ++restarts.groups[size + (silent(note) ? 0 : 1)];
    }
}

} // namespace

Edited KeepKonamiVolumeStarts(const format::File& before, Edited edited, uint32_t sequence,
                              const std::map<uint32_t, int>& named)
{
    return KeepVolumeStarts(before, std::move(edited), sequence, named);
}

KonamiWalked KonamiWalkOf(const format::File& file, uint32_t sequence)
{
    const Code code = Examine(file, sequence);
    const std::vector<Command>& items = *code.items;
    const std::vector<KonamiCallRange> ranges = KonamiCallRanges(*file.sequences[sequence]);
    const SongWalk song = WalkSong(items, ranges, TrackEntries(file, sequence));
    KonamiWalked walked;
    walked.ends_apart = song.apart;
    if (song.stopped)
    {
        walked.stopped = std::string(*song.stopped);
        walked.loop_cuts = *song.stopped == kKonamiLoopCutsTrack;
        walked.later_loop_cuts = song.later_cut;
        return walked;
    }

    std::set<song::KonamiVolumeStart> starts;
    for (const auto& [entry, walk] : song.tracks)
    {
        for (const song::KonamiRunStart& start : song::KonamiVolumeStartsAlong(items, walk.runs, *code.konami))
        {
            for (const std::size_t number : {0U, 1U})
            {
                const std::optional<uint32_t> note = start.notes[number];
                starts.insert({code.offsets[start.volume], note ? std::optional(code.offsets[*note]) : std::nullopt,
                               number == 1});
            }
        }

        CountRestarts(items, VolumeTimesOf(items, walk, *code.konami), *code.konami, walked.restarts);
    }

    walked.starts.assign(starts.begin(), starts.end());
    return walked;
}

// `edits` and `additions` as Konami's driver stores them, then EditNotesIn. The command of a note has no length: the
// note sounds until the track's next note or rest. A command that starts the track's note again, such as a volume on a
// PSG track, counts as a note here. A new length moves the rest after the note, or puts a new one in before the next
// note. It can't take the note past the next note, or past its part of the track's commands. A moved note's rest moves
// with it. The rest is placed where another note would start before it. A new note takes a rest after its length,
// unless a note or a rest comes sooner. A PSG note command at volume 0 starts no note. A volume command after it starts
// one, and the note names the volume command (agblib src/konami/sequencer.cpp and sequencer_wct2004.cpp, Op::kPsgNote
// and Op::kVolume). A volume command starts the note again after a note command that sounds too. A new velocity of such
// a note changes the volume command. Where the note command at volume 0 sets the key of this note alone, a new key
// changes that command, and a move moves both commands (TakeSilentNote, CheckMovedPairs). So does an edit that moves or
// transposes every note whose key the command sets as one. Otherwise a move moves the volume command, and a new key is
// emitted before it. A removal takes the volume command out. A new length moves or
// adds the rest after the volume command. Last, every note that the edit doesn't name keeps its key
// (KeepVolumeStarts).
Edited EditKonamiNotes(const format::File& file, uint32_t sequence, std::span<const NoteEdit> edits,
                       std::span<const NewNote> additions)
{
    const Code code = Examine(file, sequence);
    Command rest;
    rest.kind = Kind::kNoteOff;

    // The new notes come first: Edited::added then follows `additions`.
    std::vector<Addition> added;
    std::vector<Addition> rests;
    PlaceAdditions(code, rest, additions, added, rests);

    // The silent note commands first: the rests of the other notes follow where those commands move. `named` contains
    // the new key of each note that a volume command starts (KeepVolumeStarts).
    std::vector<NoteEdit> changes;
    std::vector<MovedPair> pairs;
    std::map<uint32_t, int> named;
    for (const NoteEdit& edit : edits)
    {
        if (const std::optional<uint32_t> volume = VolumeStartOf(code, edit))
        {
            TakeSilentNote(code, *volume, edits, edit, changes, pairs);
            named[*volume] = edit.remove ? 0 : edit.transpose;
        }
    }

    const std::vector<NoteEdit> silent = changes;
    for (const NoteEdit& edit : edits)
    {
        EditKonamiNote(code, rest, edits, silent, edit, changes, rests);
    }

    CheckMovedPairs(code, changes, pairs);
    added.insert(added.end(), rests.begin(), rests.end());

    return KeepVolumeStarts(file, EditNotesIn(file, sequence, changes, added, false, false), sequence, named);
}

std::set<uint32_t> KonamiKeyedVolumes(const format::File& file, uint32_t sequence)
{
    const Code code = Examine(file, sequence);
    const std::vector<Command>& items = *code.items;
    const SongWalk song = WalkSong(items, KonamiCallRanges(*file.sequences[sequence]), TrackEntries(file, sequence));
    std::set<uint32_t> keyed;
    if (song.stopped)
    {
        return keyed;
    }

    std::set<uint32_t> refused;
    for (const auto& [entry, walk] : song.tracks)
    {
        for (const auto& [volume, times] : VolumeTimesOf(items, walk, *code.konami))
        {
            const std::optional<uint32_t> first = times.front().notes[0];
            const bool keys = first && std::ranges::none_of(times,
                                                            [&](const song::KonamiRunStart& time)
                                                            {
                                                                return time.resets || !time.notes[0] ||
                                                                       items[*time.notes[0]].sample ||
                                                                       items[*time.notes[0]].key != items[*first].key;
                                                            });
            (keys ? keyed : refused).insert(volume);
        }
    }

    for (const uint32_t volume : refused)
    {
        keyed.erase(volume);
    }

    return keyed;
}

NewNote NewKonamiNote(const format::File& file, uint32_t sequence, const song::Track& track,
                      const song::Stretch& stretch, uint32_t tick, int key, int velocity, uint32_t length,
                      std::optional<KonamiSampleNote> copied)
{
    // A track without notes whose commands end where they start has no place for a note. Other empty tracks of the song
    // often run the same commands: a wait of 0 and an end.
    if (track.notes.empty())
    {
        const Code empty = Examine(file, sequence);
        const std::map<std::size_t, uint32_t> starts = BlockStarts(empty, stretch);
        const std::optional<StretchEnd> end = starts.empty() ? std::nullopt : std::optional(EndOf(empty, starts));
        if (end && end->ends && end->tick <= stretch.tick && tick >= end->tick)
        {
            throw std::invalid_argument(std::string(kKonamiNoRoom));
        }
    }

    if (copied && !agblib::konami::IsPsgTrack(track.number))
    {
        return {stretch, tick, copied->semitones, velocity, length, copied->sample, 0};
    }

    const Code code = Examine(file, sequence);

    // The note before it on the track's commands, or else the next one.
    const song::Note* like = nullptr;
    for (const song::Note& note : track.notes)
    {
        if (note.command == song::kNoCommand || note.command_track >= 0)
        {
            continue;
        }
        if (note.start > tick && like != nullptr)
        {
            break;
        }

        like = &note;
    }

    if (like != nullptr)
    {
        // A note that a volume command starts takes its key from the note command before it (KonamiKeyNote).
        const std::optional<uint32_t> named = ItemAtOffset(code.offsets, like->command);
        const bool volume = named && (*code.items)[*named].kind == Kind::kVolume;
        const std::optional<uint32_t> item = volume ? note_detail::KonamiKeyNote(code, *named) : named;
        if (item && (*code.items)[*item].kind == Kind::kNote)
        {
            const Command& command = (*code.items)[*item];
            const int base = command.sample ? static_cast<int8_t>(command.key) : command.key;
            return {stretch, tick, base + key - like->key, velocity, length, command.sample, command.index};
        }
    }

    // A PSG track without notes plays note 0 at C2, MIDI's key 36, and a sample track its first sample at its pitch.
    if (agblib::konami::IsPsgTrack(track.number))
    {
        return {stretch, tick, std::max(key - kKonamiLowestPsgKey, 0), velocity, length, std::nullopt, 0};
    }

    return {stretch, tick, key - kKonamiSampleKey, velocity, length, uint16_t{0}, 0};
}

} // namespace hokuto::edit
