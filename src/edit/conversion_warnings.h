// SPDX-License-Identifier: MIT

// The words that tell the kinds of warning of a conversion apart: a sound sent to another console, a bank or a wave
// that a console can't hold as it is, and a MIDI file or a SoundFont that goes into a console's sequence or bank. Each
// warning contains its words, and a check finds the kind of a warning by them, never by a copy of them. A rewording
// therefore changes them here.

#pragma once

namespace hokuto::edit
{

// A DS sequence from another console's sound (ds_conversion.cpp).
inline constexpr char kDsNoRamp[] = "The DS applies settings at once, without a ramp.";
inline constexpr char kDsOutOfRange[] = " out of range for the DS.";
inline constexpr char kTicksChange[] = "The sequence changes its ticks per quarter note during playback.";
inline constexpr char kDsTimebaseTempos[] = "The DS uses 48 ticks per quarter note, but the song uses ";
inline constexpr char kDsNoTrackVariables[] = "The DS has no track variables.";
inline constexpr char kDsDeepNests[] = "The calls and counted loops of the sequence nest more than ";

// A DS bank from another console's bank, and a DS sound's notes at once (ds_bank_conversion.cpp, to_ds.cpp).
inline constexpr char kDsMonoWaves[] = "DS waves are mono.";
inline constexpr char kDsNoVelocityRanges[] = "DS regions have no velocity ranges.";
inline constexpr char kDsNoHold[] = "DS regions have no hold.";
inline constexpr char kDsNoKeyGroups[] = "DS regions have no key groups.";
inline constexpr char kDsLoopLimit[] = " beyond the 65,535-word limit of a DS wave.";
inline constexpr char kDsAboveMaximum[] = " above the DS maximum ";
inline constexpr char kDsMixRateWarning[] = "The DS mixes at 32,728 Hz.";
inline constexpr char kDsLoweredRates[] = "The waves don't fit in Hokuto's DS model at their sample rates.";
inline constexpr char kDsDropsNotes[] = "NITRO-Composer drops the notes with the lowest priority.";

// A track of a MIDI file that a DS channel can't play loud enough (from_converters.cpp).
inline constexpr char kDsCopyTracks[] = " on two channels, through a copy track at a lower priority.";
inline constexpr char kNoTrackForCopy[] = "the sequence has no track left for ";

// The banks and the files of a sound sent to another console (other_console.cpp and the files beside it).
inline constexpr char kBankStart[] = "Bank ";
inline constexpr char kWaveArchiveStart[] = "Wave archive ";
inline constexpr char kLeftOut[] = " is left out.";
inline constexpr char kWrittenAsVersion[] = " is written as version ";
inline constexpr char kBanksTrimmed[] =
    "The banks keep only the instruments of program 0 and of the programs that the sound uses.";
inline constexpr char kNoOriginalLoopStart[] = "That version has no original loop start.";
inline constexpr char kNo8BitPcm[] = "The Switch audio renderer doesn't support 8-bit PCM.";
inline constexpr char kToMono[] = " converted to mono.";
inline constexpr char kSequenceVersion[] = "The sequence file is written as version ";
inline constexpr char kSharedSequenceFile[] = "The sequence file also contains the commands of ";
inline constexpr char kFixedOffsets[] = "The commands in the sequence file must stay at their offsets.";
inline constexpr char kCtrPlaysAtMost[] = "The 3DS plays at most ";
inline constexpr char kWiiCantPlay[] = "an encoding that the Wii can't play";

// The commands that stay out of a sequence, or that a console skips (console_commands.cpp).
inline constexpr char kLeavesOut[] = "The new file leaves out ";
inline constexpr char kCtrSkips[] = " The 3DS skips ";
inline constexpr char kCtrSkipped[] = " The 3DS skipped ";
inline constexpr char kGlobalsRead[] = "The sound reads global ";
inline constexpr char kWiiNoRamp[] =
    "NW4R SND applies volume2, main volume and pitch bend changes at once, without a ramp.";
inline constexpr char kCtrNoRamp[] = "The 3DS applies volume2 and main volume changes at once, without a ramp.";
inline constexpr char kRampsKept[] = " because the commands in the file must stay at their offsets.";

// The values and the settings of a sound sent to another console.
inline constexpr char kSoundStart[] = "The sound's ";
inline constexpr char kSoundSettingsStart[] = "The sound's 3D settings, single play";
inline constexpr char kVolumeLowered[] = "The sound's volume is lowered from ";
inline constexpr char kLoudRegions[] = "Some bank regions have a volume above 127, up to ";
inline constexpr char kDualPan[] = "The sound is set to the dual pan mode and the square-root pan curve.";
inline constexpr char kRemoteFilterLeft[] = "The sound's remote filter and user parameters are left out.";
inline constexpr char kWiiEffectsOnWii[] = "Hokuto plays Wii effects only on the Wii.";
inline constexpr char kWiiUsesAxfx[] = "The Wii uses AXFX effects instead.";

// The bank slots of a console whose sounds play one bank (single_bank.cpp, to_ds.cpp, to_wii.cpp).
inline constexpr char kOneBankOnly[] = " sound can use only one bank because ";
inline constexpr char kCantFollowSelects[] = "Hokuto can't follow the bank selects of the sequence.";
inline constexpr char kOnlyVariableSelects[] = " Only a variable or a random number selects ";
inline constexpr char kNoNotesUse[] = " None of the notes use ";
inline constexpr char kNoteCommand[] = " note command";
inline constexpr char kEmptyFirstSlot[] = "The sound's first bank slot is empty.";

// A MIDI file or a SoundFont that goes into a console's sequence or bank.
inline constexpr char kWholeTempos[] = " tempos must be whole BPM values.";
inline constexpr char kLeftOutList[] = " left out: ";
inline constexpr char kIgnoredAt[] = "Ignored at ";
inline constexpr char kReverbWithoutEffect[] =
    "The song sends reverb to bus A, but the new file has no effect on bus A.";

} // namespace hokuto::edit
