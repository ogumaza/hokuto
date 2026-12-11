// SPDX-License-Identifier: MIT

// The words that the messages of several files or layers share, each written at one site: the names of tracks, the
// refusals of the GBA drivers, and the texts of the file and text formats. A rewording changes them here. The header
// contains only inline code. The song layer may include it without linking the format layer.

#pragma once

#include <concepts>
#include <string>
#include <string_view>

#include "format/engines.h"

namespace hokuto::format
{

// The name of track `number` where the sequence gives it none, as in the converters' MIDI files: "Track 3".
template <std::integral Number>
std::string TrackName(Number number)
{
    return "Track " + std::to_string(number);
}

// The message of a GBA ROM in which agblib finds no sign of the driver of `engine`.
inline std::string MissingDriver(Engine engine)
{
    const bool uses = engine == Engine::kGba || engine == Engine::kKonami;
    return (uses ? "the ROM doesn't use " : "the ROM shows no sign of ") + std::string(DriverTitle(engine));
}

// The message of a GBA ROM in which agblib's detection of the driver of `engine` fails with `error`: MissingDriver
// without an error, and the tables that Hokuto can't read with one. The import of a ROM and its player give this
// message, with three exceptions. The import words the error of the tables in another way for Rare's and Ubisoft
// Milan's drivers and Krawall. So does the player for Ubisoft Milan's driver and Krawall.
inline std::string DetectionFailure(Engine engine, const std::string& error)
{
    if (error.empty())
    {
        return MissingDriver(engine);
    }

    const std::string driver(DriverTitle(engine));
    switch (engine)
    {
    case Engine::kGba:
        return "the " + driver + " song table has no song that Hokuto can read";
    case Engine::kKonami:
        return "the song table of " + driver + " has no song that Hokuto can read: " + error;
    case Engine::kQuintet:
        return "Can't read the tables of " + driver + ": " + error;
    default:
        return "Hokuto can't read the tables of " + driver + ": " + error;
    }
}

// The refusal of revision `index` of the driver of `engine`. The driver has no such revision.
template <std::integral Number>
std::string NoRevision(Engine engine, Number index)
{
    return std::string(DriverTitle(engine)) + " has no revision " + std::to_string(index);
}

// The refusal of filler runs in a ROM of a driver that can't put songs into them, with the driver's `title`.
inline std::string NoFillerRuns(std::string_view title)
{
    return std::string(title) + " can't put songs into filler runs";
}

// The fault `problem` of the effect on the aux bus named `bus`, for the reader of a file or a text.
inline std::string BusEffectProblem(const std::string& bus, const std::string& problem)
{
    return "an effect on aux bus " + bus + " " + problem;
}

// The fault of a sequence, number `sequence`, whose last command runs past its end.
template <std::integral Number>
std::string CommandPastEnd(Number sequence)
{
    return "a command of sequence " + std::to_string(sequence) + " goes past its end";
}

// The fault of sound `sound` of a model, whose kind is none that Hokuto knows.
template <std::integral Number>
std::string UnknownSoundKind(Number sound)
{
    return "sound " + std::to_string(sound) + " is of an unknown kind";
}

inline constexpr char kReservedChunkId[] = "a chunk that Hokuto doesn't read can't have the ID ";

inline constexpr char kCartridgeOnDs[] =
    "a cartridge image belongs to a sound archive, a set of files or the streams of the DS";
inline constexpr char kUnnamedChoices[] =
    " holds the encoder's choices, and no sequence file of the native archive or its group files names it";
inline constexpr char kOtherConsoleChoices[] =
    " holds another console's choices of the encoder than the native archive's";

inline constexpr char kVersionsRead[] = " of the format. This version reads versions ";

inline constexpr char kWiiBuildOnly[] = "a build of the Wii's sound library belongs to an archive of the Wii";

inline constexpr char kMixingModeMismatch[] = "an archive's mixing mode isn't the file's";

inline constexpr char kMp2kArgumentBytes[] = "a note of MusicPlayer2000 reads 2 or 3 argument bytes";

inline constexpr char kFillerOnGbaOnly[] = "only a GBA ROM's songs can go into filler runs";

inline constexpr char kTwoByteNotesOnGba[] = "only a GBA ROM with MusicPlayer2000 holds notes of 2 argument bytes";

inline constexpr char kModelNamesNoFile[] = " of the model names no file or no sequence";
inline constexpr char kNoLayout[] = "Can't lay out the archive from the model: ";

inline constexpr char kBesideArchiveBytes[] = " contains the bytes of a file next to the archive";
inline constexpr char kStartWithoutSequence[] = " starts at an item, but its file contains no sequence";

// The refusal of an image whose streams of Rockstar's stream player play through code of a release that ntdlib doesn't
// know (ntdlib::rockstar::GameOf). The import and the set of streams refuse it.
inline constexpr char kUnknownRockstarRelease[] =
    "Hokuto supports only the North American release of Grand Theft Auto: Chinatown Wars";

} // namespace hokuto::format
