// SPDX-License-Identifier: MIT

// The texts that more than one file of the song layer writes, each at one site. A rewording changes them here.

#pragma once

#include <concepts>
#include <string>

namespace hokuto::song
{

inline constexpr char kDiskFullOrReadOnly[] = ". The disk may be full, or the file or folder may be read-only.";

inline constexpr char kBrownieNoVelocity[] =
    "A note of Brownie Brown's driver holds no velocity. Command F2 sets its channel's volume.";

inline constexpr char kUnreadableAacHeader[] =
    "The AAC stream header has a sample rate or channel count that Hokuto can't read.";

inline constexpr char kMissingSoundWave[] = " is missing the wave that the sound uses.";
inline constexpr char kWaveSoundSetsComplete[] = "WaveSoundSets lists the file of every wave sound";

// The refusals of a number that names nothing: "The ROM has no song 3."
template <std::integral Number>
std::string NoRomSong(Number song)
{
    return "The ROM has no song " + std::to_string(song) + ".";
}

template <std::integral Number>
std::string NoArchiveSound(Number sound)
{
    return "The archive has no sound " + std::to_string(sound) + ".";
}

template <std::integral Number>
std::string NoArchiveSequence(Number sound)
{
    return "The archive has no sequence " + std::to_string(sound) + ".";
}

template <std::integral Number>
std::string NoSequenceSound(Number sound)
{
    return "The archive has no sequence sound " + std::to_string(sound) + ".";
}

template <std::integral Number>
std::string NoArchiveBank(Number bank)
{
    return "The archive has no bank " + std::to_string(bank) + ".";
}

template <std::integral Number>
std::string NoImageBank(Number bank)
{
    return "The image has no bank " + std::to_string(bank) + ".";
}

template <std::integral Number>
std::string NoDseSound(Number sound)
{
    return "The image has no DSE sound " + std::to_string(sound) + ".";
}

// The refusal of `item`, such as "bank 3". The archive doesn't contain the item.
inline std::string NoItemRefusal(const std::string& item)
{
    return "The archive has no " + item + ".";
}

// The refusals of an item of the archive of the 3DS, the Wii U, the Switch or the Wii, by its name.
inline std::string StreamOutside(const std::string& sound)
{
    return "The stream of " + sound + " is stored outside the archive.";
}

inline std::string NoFileFor(const std::string& name)
{
    return "The archive has no file for " + name + ".";
}

inline std::string UnreadableWaveSoundFile(const std::string& sound, const std::string& error)
{
    return "Can't read the wave sound file of " + sound + ". " + error;
}

template <std::integral Number>
std::string NoWaveSound(const std::string& sound, Number index)
{
    return "The wave sound file of " + sound + " has no wave sound " + std::to_string(index) + ".";
}

// The message of wave `wave` of the wave archive `name`. The archive can't give the wave, for `error`.
template <std::integral Number>
std::string UnreadableWave(Number wave, const std::string& name, const std::string& error)
{
    return "Can't read wave " + std::to_string(wave) + " of " + name + ". " + error;
}

inline std::string MissingSoundWave(const std::string& sound)
{
    return "The wave sound file of " + sound + kMissingSoundWave;
}

} // namespace hokuto::song
