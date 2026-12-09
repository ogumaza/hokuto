// SPDX-License-Identifier: MIT

// The texts that more than one file of the edit layer writes, each at one site. A rewording changes them here.

#pragma once

#include <concepts>
#include <string>
#include <string_view>

namespace hokuto::edit
{

// The refusal of a file whose header gives `header_size` bytes, where the file has `file_size`.
template <std::integral HeaderSize, std::integral FileSize>
std::string SizeMismatch(HeaderSize header_size, FileSize file_size)
{
    return "Its header gives a size of " + std::to_string(header_size) + " bytes, but the file has " +
           std::to_string(file_size) + " bytes.";
}

// The refusal of a new item named `name`, a name that another item of the archive has.
inline std::string NameTakenRefusal(const std::string& name)
{
    return "The archive already has an item named " + name + ".";
}

// Why an import or a new item can't make its new `items`, such as "bank" or "sounds", without a name.
inline std::string NoNameRefusal(std::string_view items)
{
    return "Enter a name for the new " + std::string(items) + ".";
}

// The refusal of a key above `highest`, the highest key of the driver.
template <std::integral Key>
std::string KeyRangeRefusal(Key highest)
{
    return "Keys run from 0 to " + std::to_string(highest) + ".";
}

// The refusal of a new instrument at program `program`, where the bank has one.
template <std::integral Number>
std::string ProgramInUse(Number program)
{
    return "Program " + std::to_string(program) + " already has an instrument.";
}

// The refusal of a new length for a wave whose length must stay at `length` samples.
template <std::integral Count>
std::string FixedWaveLength(Count length)
{
    return "The wave length must stay at " + std::to_string(length) + " samples.";
}

// The refusal of `count` samples of a wave that holds only `held`.
template <std::integral Held, std::integral Count>
std::string ShortWave(Held held, Count count)
{
    return "The wave has only " + std::to_string(held) + " samples, not " + std::to_string(count) + ".";
}

inline constexpr char kNoCommandAtTick[] = "Can't add a command at that tick on this track.";
inline constexpr char kNoNoteAtTick[] = "Can't add a note at that tick on this track.";

inline constexpr char kNoFreeProgramLeft[] = "The bank has no free program for another instrument.";

inline constexpr char kNoSubroutineEdits[] = "Hokuto doesn't support editing calls or subroutines in songs of ";
inline constexpr char kDseNoSubroutines[] = "DSE tracks have no calls or subroutines.";

inline constexpr char kUnreadableArchiveWaves[] = "Can't read the waves in the wave archive file. ";

inline constexpr char kMissingBankFile[] = "The bank file or its wave data is missing from the archive.";

inline constexpr char kUnreadableBuiltTables[] =
    "Hokuto can't read the driver's tables of the ROM that the file builds.";

inline constexpr char kNoteUntilNextNote[] =
    "A note sounds until the track's next note at most. Move that note, or remove it, first.";

inline constexpr char kTargetInSequence[] = "A jump, call or track start must point to a command in this sequence.";

inline constexpr char kCommandNotInList[] = "The command isn't at the position that the List Editor shows.";

inline constexpr char kLoopBeforeStreamEnd[] = "The loop must start before the end of the stream.";

inline constexpr char kLoopBeforeWaveEnd[] = "The loop must start before the end of the wave.";
inline constexpr char kLoopStartMultiple[] = "The loop start of this wave must be a multiple of ";

inline constexpr char kTicksPerQuarterMismatch[] = " ticks per quarter note, but the sound uses ";

inline constexpr char kTrackNotStorable[] = "This console's sequence format can't store the commands of the new track.";

inline constexpr char kExistingSequencesLost[] =
    "After adding the items, can't find the existing sequences in the archive.";

inline constexpr char kOnlySequenceSounds[] = "Only a sequence sound can be sent to another console.";

inline constexpr char kLoopBeforeSampleEnd[] = "The loop must start before the end of the sample.";
inline constexpr char kRomEndsInSong[] = "The ROM ends inside a song. There's no room for new bytes.";

inline constexpr char kFixedPositions[] = "Can't add a command. Commands in this sequence must keep their positions.";

inline constexpr char kTrackHasNoChannel[] = "This track has no channel yet. Add a note to it first.";

inline constexpr char kNoNoteCommand[] = "Can't find the command of this note in the sequence.";

inline constexpr char kNoteNotInKeyEditor[] = "The note's command isn't where the Key Editor shows it.";

inline constexpr char kTablesUnreadableAfterAdd[] = "Can't read the archive tables after adding the sound.";

inline constexpr char kWriteNewCommands[] = "write the new commands for this console";

inline constexpr char kStartPastEnd[] = "The start is past the end of the new sequence.";

inline constexpr char kNoSoundPlayer[] = "The archive has no sound player for the new sound.";
inline constexpr char kCopyNotSequence[] = "The sound to copy isn't a sequence sound.";
inline constexpr char kCopyNotWaveOrSequence[] = "The sound to copy isn't a wave sound or a sequence sound.";
inline constexpr char kNoWaveSounds[] = "The wave sound file contains no wave sounds.";

inline constexpr char kNoSoundToCopyFound[] = "The sound to copy doesn't exist in the archive.";
inline constexpr char kFileTableHas[] = "The archive's file table already contains ";

inline constexpr char kNoteBeforeStart[] = "Can't place a note before the start of the track.";
inline constexpr char kCommandBeforeStart[] = "Can't place a command before the start of the track.";

inline constexpr char kFourBankSlots[] =
    "A sound has four bank slots. Each slot can contain a bank of the archive, or none.";

inline constexpr char kWiiOneBank[] = "A Wii sound uses only one bank, in slot 0.";

inline constexpr char kNoSequence[] =
    "This sound has no sequence that Hokuto can edit. Either it isn't a sequence sound, or its sequence file contains "
    "bytes that no command reaches.";

inline constexpr char kOnlySeparateStreams[] = "Only streams in separate files beside the archive can be replaced.";
inline constexpr char kApplyStreamValues[] = "apply these values to the stream";

inline constexpr char kAdpcmLoopFrame[] = "In DSP-ADPCM, a loop must start on a frame of 14 samples.";
inline constexpr char kNoWaveSoundNote[] = "The wave sound file has no note for this sound.";

} // namespace hokuto::edit
