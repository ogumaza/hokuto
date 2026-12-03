// SPDX-License-Identifier: MIT

#include "song/midi_export.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "agblib/sequence_export/agb/settings.h"
#include "agblib/sequence_export/mp2k/convert.h"
#include "ntdlib/sequence_export/dse/convert.h"
#include "ntdlib/sequence_export/ntr/convert.h"
#include "ntdlib/sequence_export/sfz.h"
#include "seqlib/midi/encoder.h"
#include "xsflib/bytes.h"
#include "xsflib/files.h"

#include "song/archive.h"
#include "song/items.h"
#include "song/played.h"
#include "song/sequence_model.h"
#include "song/starts.h"

namespace hokuto::song
{
namespace
{

namespace export_ = ntdlib::sequence_export;

// The message of EmptyConversion for song `name`. With `quiet`, the song is silent on the GBA, and enhanced mixing
// plays its notes very quietly.
std::string EmptyConversionText(const std::string& name, bool quiet)
{
    if (quiet)
    {
        return name +
               " is silent on the GBA. Enhanced mixing plays its notes very quietly, but the conversion follows the "
               "GBA and would be empty.";
    }

    return name +
           " makes no sound. It has no notes, or all its notes play at a level of 0. The MIDI file would be empty.";
}

// The reason of EmptyConversion, after the song's name and a colon in a list of songs.
std::string EmptyConversionReason(bool quiet)
{
    return quiet ? "silent on the GBA, very quiet in enhanced mixing" : "silent";
}

// Whether song `song` of `rom` sounds in enhanced mixing within `seconds`: whether the model's output holds a sample
// other than 0 there. The model runs frame by frame and stops at the first such sample. The reverb of MP2K's mixer
// only follows the notes, and the model plays it. The model takes `rom` without a copy, through a shared_ptr that
// owns nothing: it lives only while this function runs, and `rom` outlives it.
bool SoundsInEnhancedMixing(const GbaRom& rom, int song, double seconds)
{
    const std::shared_ptr<const GbaRom> borrowed(std::shared_ptr<const GbaRom>(), &rom);
    SequenceModel model(
        borrowed, std::make_shared<const Sequence>(ReadSequence(rom, song)),
        ModelOptions{.mixing = Mixing::kEnhanced, .snapshot_interval = std::numeric_limits<uint32_t>::max()});
    const double frames = std::max(seconds, 0.0) * model.SampleRate() / static_cast<double>(model.FrameSamples());
    for (bool plays = model.SeekFrame(0); plays && static_cast<double>(model.Frames()) <= frames;
         plays = model.RunFrame())
    {
        const std::span<const float> output = model.FloatOutput();
        if (std::ranges::any_of(output, [](float sample) { return sample != 0.0f; }))
        {
            return true;
        }
    }

    return false;
}

// Writes `bytes` to `path`. Throws std::runtime_error with a message for the user if the write fails.
void Write(const std::filesystem::path& path, std::span<const uint8_t> bytes)
{
    if (xsflib::WriteFile(path, bytes))
    {
        throw std::runtime_error(WriteFailure(xsflib::Utf8(path.filename())));
    }
}

void Write(const std::filesystem::path& path, const std::string& text)
{
    Write(path, std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

// Makes the folder `folder` and the folders above it. Throws std::runtime_error with a message for the user if it
// can't.
void MakeFolder(const std::filesystem::path& folder)
{
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error)
    {
        throw std::runtime_error(FolderFailure(xsflib::Utf8(folder.filename()), error));
    }
}

// The samples of `samples` that the folder `folder` lacks. Exports share a folder of samples. A sample there with the
// same name and other bytes belongs to an earlier export from another archive. Writing over it would change how that
// export sounds. Throws std::runtime_error with a message for the user then. `where` names the folder in the message.
std::vector<const export_::SfzSample*> NewSamples(const std::vector<export_::SfzSample>& samples,
                                                  const std::filesystem::path& folder, const std::string& where)
{
    std::vector<const export_::SfzSample*> new_samples;
    for (const export_::SfzSample& sample : samples)
    {
        const std::filesystem::path path = folder / xsflib::PathFromUtf8(sample.name);
        std::error_code error;
        if (!std::filesystem::exists(path, error))
        {
            new_samples.push_back(&sample);
            continue;
        }

        std::vector<uint8_t> bytes;
        if (!xsflib::ReadFile(path, bytes) || bytes != sample.wav)
        {
            throw std::runtime_error("The folder " + where + " already contains a different " + sample.name +
                                     " from an earlier export. Export to another folder.");
        }
    }

    return new_samples;
}

// Writes `samples` into the folder `folder`. The folder is made when there are any.
void WriteSamples(const std::vector<const export_::SfzSample*>& samples, const std::filesystem::path& folder)
{
    if (!samples.empty())
    {
        MakeFolder(folder);
    }

    for (const export_::SfzSample* sample : samples)
    {
        Write(folder / xsflib::PathFromUtf8(sample->name), sample->wav);
    }
}

// A MIDI file's header chunk, of a size of 6, and the start of a chunk: its ID and its size.
constexpr std::size_t kMidiHeader = 14;
constexpr std::size_t kChunkStart = 8;

// The longest text that a meta event holds. Its length takes four bytes at most.
constexpr std::size_t kLongestMetaText = 0x0FFFFFFF;

// Whether `bytes` holds the four characters of `id` at `at`.
bool HasId(std::span<const uint8_t> bytes, std::size_t at, std::string_view id)
{
    return bytes.size() >= at + id.size() &&
           std::equal(id.begin(), id.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at));
}

// Reads the variable-length number at `at` in `data`: seven bits a byte, the highest first, with the top bit set in
// each byte but the last. Moves `at` past it. Nothing when it runs past the data or past four bytes.
std::optional<uint32_t> ReadVariable(std::span<const uint8_t> data, std::size_t& at)
{
    uint32_t value = 0;
    for (int i = 0; i < 4 && at < data.size(); i++)
    {
        const uint8_t byte = data[at++];
        value = value << 7 | (byte & 0x7Fu);
        if ((byte & 0x80) == 0)
        {
            return value;
        }
    }

    return std::nullopt;
}

// Appends a meta event of type `type` with `text` at a delta of 0 to `track`. Its length is a variable-length number.
void AppendMeta(std::vector<uint8_t>& track, uint8_t type, std::string_view text)
{
    seqlib::midi::AppendVlq(track, 0);
    const std::vector<uint8_t> event = seqlib::midi::MetaEvent(type, std::string(text));
    track.insert(track.end(), event.begin(), event.end());
}

// Converts sound `sound` of `archive`, a sound archive of the 3DS, the Switch, the Wii U or the Wii, with `options` and
// `settings`. `sequence` says whether the archive has such a sequence sound. The performer sets the variables and makes
// the changes as a model of the sequence does.
template <typename Archive>
export_::Conversion Convert(const Archive& archive, uint32_t sound, bool sequence,
                            const export_::PerformOptions& options, const export_::Settings& settings,
                            const std::string& program)
{
    if (!sequence)
    {
        throw std::runtime_error("The archive has no sequence sound " + std::to_string(sound) + ".");
    }

    try
    {
        return export_::ConvertSequence(archive, sound, options, settings, program);
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error("Can't convert " + archive.Sounds()[sound].name + ". " + error.what());
    }
}

} // namespace

export_::Conversion ConvertToMidi(const ntdlib::sar::SoundArchive& archive, uint32_t sound, const StartValues& values,
                                  const Changes& changes, const std::string& program, const format::SoundStart& start)
{
    const bool sequence =
        sound < archive.Sounds().size() && archive.Sounds()[sound].type == ntdlib::sar::SoundType::kSequence;
    export_::PerformOptions options = PerformOptionsOf(values, changes, archive.ReadOptions().flavor);
    export_::Settings settings = SettingsOf(archive);
    ApplyStart(options, settings, start);
    return Convert(archive, sound, sequence, options, settings, program);
}

export_::Conversion ConvertToMidi(const ntdlib::rsar::SoundArchive& archive, uint32_t sound, const StartValues& values,
                                  const Changes& changes, const std::string& program,
                                  const std::optional<ntdlib::SndBuild>& build)
{
    const bool sequence =
        sound < archive.Sounds().size() && archive.Sounds()[sound].type == ntdlib::rsar::SoundType::kSequence;
    // The Wii's frames last 3 ms. ntdlib's model of the Wii plays the first tick in its frame 0. So does the read.
    return Convert(archive, sound, sequence, PerformOptionsOf(values, changes, kWiiFrameMs, 0),
                   SettingsOf(archive, build), program);
}

export_::Conversion ConvertToMidi(const GbaRom& rom, int song, const std::string& program, FilesFor target,
                                  bool psg_exclusive, Mixing mixing)
{
    agblib::sequence_export::agb::ConvertSettings settings = AgbSettingsFor(program, target);
    settings.psg_exclusive = psg_exclusive;
    agblib::sequence_export::mp2k::SongFiles files =
        agblib::sequence_export::mp2k::ConvertSongFiles(rom.rom, rom.info, song, settings);

    // A song with tracks of notes is silent on the GBA when their levels round to 0. Enhanced mixing doesn't round. A
    // song without such tracks sounds in neither mode, and needs no render.
    const agblib::sequence_export::agb::SongReport& report = files.report;
    if (report.ok && report.silent && report.tracks > 0 && mixing == Mixing::kEnhanced &&
        SoundsInEnhancedMixing(rom, song, report.seconds))
    {
        throw EmptyConversion(GbaSongName(rom, song), true);
    }

    return AgbConversion(GbaSongName(rom, song), std::move(files));
}

export_::Conversion AgbConversion(const std::string& name, bool ok, bool silent, std::vector<std::string> warnings,
                                  std::vector<uint8_t> midi, std::vector<uint8_t> sf2)
{
    if (!ok)
    {
        // ntdlib's last warning says why, after the song's name, such as "its header can't be read".
        std::string why = warnings.empty() ? std::string() : warnings.back();
        if (!why.empty())
        {
            why = " " + std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(why[0])))) +
                  why.substr(1) + ".";
        }

        throw std::runtime_error("Can't convert " + name + "." + why);
    }

    if (silent)
    {
        throw EmptyConversion(name, false);
    }

    export_::Conversion conversion;
    conversion.midi = std::move(midi);
    conversion.sf2 = std::move(sf2);
    conversion.warnings = std::move(warnings);

    return conversion;
}

EmptyConversion::EmptyConversion(const std::string& name, bool quiet)
    : std::runtime_error(EmptyConversionText(name, quiet)), reason_(EmptyConversionReason(quiet))
{
}

const std::string& EmptyConversion::Reason() const
{
    return reason_;
}

export_::Conversion ConvertToMidi(const DsArchive& archive, uint32_t sound, const StartValues& values,
                                  const std::string& program)
{
    if (sound >= archive.sounds.size() || !archive.sounds[sound])
    {
        throw std::runtime_error("The archive has no sequence " + std::to_string(sound) + ".");
    }

    const export_::ntr::PerformOptions options = DsPerformOptions(archive, sound, values);
    const std::string name = DsSoundName(archive, sound);
    export_::ntr::Conversion converted;
    try
    {
        converted = export_::ntr::ConvertSequence(archive.archive, *archive.sounds[sound], name, options, program);
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error("Can't convert " + name + ". " + error.what());
    }

    return FrameConversion(std::move(converted));
}

export_::Conversion ConvertToMidi(const DseSet& set, uint32_t sound, const std::string& program, FilesFor target)
{
    if (sound >= set.sounds.size())
    {
        throw std::runtime_error("The image has no DSE sound " + std::to_string(sound) + ".");
    }

    export_::dse::PerformOptions options;
    options.build = set.build;
    options.tick_microseconds = DseSoundTick(set, sound);
    options.song_start = DseSoundStart(set, sound);
    options.held_voices = set.held_voices;
    options.linear_pans = target == FilesFor::kDsBank;
    options.volume_lfos_as_mean_power = target != FilesFor::kPlayers;
    options.one_velocity_range = target == FilesFor::kDsBank;
    const std::string name = DseSoundName(set, sound);
    export_::dse::Conversion converted;
    try
    {
        converted = export_::dse::ConvertSequence(set.sounds[sound].Files(), name, options, program);
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error("Can't convert " + name + ". " + error.what());
    }

    return FrameConversion(std::move(converted));
}

export_::BankConversion ConvertVoiceGroup(const GbaRom& rom, uint32_t voices, const std::vector<int>& programs,
                                          const std::string& program)
{
    agblib::sequence_export::agb::ConvertSettings settings;
    settings.program = program;
    const std::string name = GbaVoiceGroupName(voices);
    const std::string title = rom.rom.Title();
    agblib::sequence_export::mp2k::VoiceGroupFiles files = agblib::sequence_export::mp2k::ConvertVoiceGroup(
        rom.rom, rom.info, voices, programs, settings, title.empty() ? name : title + " " + name);
    if (!files.ok)
    {
        throw BankWithoutInstruments(name + " has no voices that make a sound.");
    }

    export_::BankConversion conversion;
    conversion.sound_fonts.push_back({static_cast<uint32_t>(*std::ranges::min_element(programs)),
                                      static_cast<uint32_t>(*std::ranges::max_element(programs)),
                                      std::move(files.sf2)});
    conversion.warnings = std::move(files.warnings);

    return conversion;
}

export_::BankConversion SamplesConversion(export_::BankConversion conversion,
                                          agblib::sequence_export::agb::Sf2File& file, std::span<const int> samples,
                                          const std::string& program, const std::string& title)
{
    if (file.presets.empty())
    {
        throw BankWithoutInstruments("None of the samples in the ROM make a sound.");
    }

    file.program = program;
    file.SetTitle(title.empty() ? "Samples" : title + " Samples");
    std::vector<uint8_t> bytes;
    std::string error;
    if (!file.Encode(bytes, error))
    {
        throw std::runtime_error("Can't write the SoundFont. " + error);
    }

    conversion.sound_fonts.push_back({static_cast<uint32_t>(*std::ranges::min_element(samples)),
                                      static_cast<uint32_t>(*std::ranges::max_element(samples)), std::move(bytes)});

    return conversion;
}

std::vector<std::string> ConversionReport(const export_::Conversion& conversion)
{
    std::vector<std::string> lines;
    for (const auto& [what, count] : conversion.performance.approximations)
    {
        lines.push_back("Approximated " + (count == 1 ? std::string("once") : std::to_string(count) + " times") + ": " +
                        what);
    }

    lines.insert(lines.end(), conversion.warnings.begin(), conversion.warnings.end());

    return lines;
}

std::vector<std::string> ReportFor(std::vector<std::string> report, bool sfz)
{
    const auto other_format = [sfz](const std::string& line)
    {
        const bool sound_font = line.find("SoundFont") != std::string::npos;
        const bool sfz_named = line.find("SFZ") != std::string::npos;
        return sfz ? sound_font && !sfz_named : sfz_named && !sound_font;
    };
    std::erase_if(report, other_format);

    return report;
}

std::vector<uint8_t> WithMidiTags(std::span<const uint8_t> midi, const MidiTags& tags)
{
    if (tags.title.empty() && tags.copyright.empty())
    {
        return {midi.begin(), midi.end()};
    }
    if (tags.title.size() > kLongestMetaText || tags.copyright.size() > kLongestMetaText)
    {
        throw std::runtime_error("A tag is too long for a MIDI file.");
    }

    // The header, then the first track's chunk. The track's first event names the sequence.
    const std::runtime_error unnamed(
        "Can't add the tags to the MIDI file. Its first track doesn't start with a sequence name.");
    if (!HasId(midi, 0, "MThd") || midi.size() < kMidiHeader + kChunkStart || xsflib::LoadBe32(&midi[4]) != 6 ||
        !HasId(midi, kMidiHeader, "MTrk"))
    {
        throw unnamed;
    }

    const std::size_t kTrackStart = kMidiHeader + kChunkStart;
    const uint32_t size = xsflib::LoadBe32(&midi[kMidiHeader + 4]);
    if (size > midi.size() - kTrackStart)
    {
        throw unnamed;
    }

    const std::span<const uint8_t> data = midi.subspan(kTrackStart, size);
    std::size_t at = 3;
    const bool named = data.size() >= at && data[0] == 0x00 && data[1] == 0xFF && data[2] == 0x03;
    const std::optional<uint32_t> length = named ? ReadVariable(data, at) : std::nullopt;
    if (!length || *length > data.size() - at)
    {
        throw unnamed;
    }

    const std::string_view name(reinterpret_cast<const char*>(data.data() + at), *length);

    // The notice, the title or the old name, then the track's other events.
    std::vector<uint8_t> track;
    if (!tags.copyright.empty())
    {
        AppendMeta(track, 0x02, tags.copyright);
    }

    AppendMeta(track, 0x03, tags.title.empty() ? name : std::string_view(tags.title));
    track.insert(track.end(), data.begin() + static_cast<std::ptrdiff_t>(at + *length), data.end());
    if (track.size() > UINT32_MAX)
    {
        throw std::runtime_error("A tag is too long for a MIDI file.");
    }

    // The header, the track with its new size, and the other tracks as they were.
    std::vector<uint8_t> result(midi.begin(), midi.begin() + static_cast<std::ptrdiff_t>(kMidiHeader));
    seqlib::midi::AppendTrack(result, track);
    result.insert(result.end(), midi.begin() + static_cast<std::ptrdiff_t>(kTrackStart + size), midi.end());

    return result;
}

void WriteMidiAndSoundFont(const export_::Conversion& conversion, const std::filesystem::path& midi)
{
    std::filesystem::path sound_font = midi;
    sound_font.replace_extension(".sf2");
    Write(midi, conversion.midi);
    Write(sound_font, conversion.sf2);
}

namespace
{

// The samples of `conversion` that the folder of samples beside the MIDI file `midi` lacks (NewSamples). The message
// names the folder with the system's separator. The question about replacing files uses the same separator.
std::vector<const export_::SfzSample*> NewSfzSamples(const export_::Conversion& conversion,
                                                     const std::filesystem::path& midi)
{
    const std::filesystem::path in_sfz =
        std::filesystem::path("sfz") / xsflib::PathFromUtf8(export_::kSfzSamplesFolder);
    return NewSamples(conversion.sfz.samples, midi.parent_path() / in_sfz,
                      xsflib::Utf8(in_sfz) + " next to " + xsflib::Utf8(midi.filename()));
}

} // namespace

void CheckSfzSamples(const export_::Conversion& conversion, const std::filesystem::path& midi)
{
    NewSfzSamples(conversion, midi);
}

void WriteMidiAndSfz(const export_::Conversion& conversion, const std::filesystem::path& midi)
{
    // Each sequence's files go in a folder of its own. The sequences share the samples' folder. A sample there with the
    // same name and other bytes stops the export before it writes anything.
    const std::filesystem::path sfz = midi.parent_path() / "sfz";
    const std::filesystem::path files = sfz / midi.stem();
    const std::filesystem::path samples = sfz / xsflib::PathFromUtf8(export_::kSfzSamplesFolder);
    const std::vector<const export_::SfzSample*> new_samples = NewSfzSamples(conversion, midi);

    Write(midi, conversion.midi);
    if (!conversion.sfz.files.empty())
    {
        MakeFolder(files);
    }

    for (const export_::SfzFile& file : conversion.sfz.files)
    {
        Write(files / xsflib::PathFromUtf8(file.name), file.text);
    }

    WriteSamples(new_samples, samples);
}

export_::BankConversion ConvertBank(const ntdlib::sar::SoundArchive& archive, uint32_t bank, const std::string& program)
{
    // The converter makes empty files of a bank that it can't read. The export stops instead.
    ItemFile(archive, {ItemKind::kBank, bank, 0});
    const std::string& name = archive.Banks()[bank].name;
    std::vector<uint32_t> programs;
    try
    {
        programs = ProgramsOf(archive, bank);
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error("Can't read " + name + ". " + error.what());
    }

    if (programs.empty())
    {
        throw BankWithoutInstruments(name + " has no instruments.");
    }

    try
    {
        return export_::ConvertBank(archive, bank, SettingsOf(archive), program);
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error("Can't convert " + name + ". " + error.what());
    }
}

export_::BankConversion ConvertBank(const ntdlib::rsar::SoundArchive& archive, uint32_t bank,
                                    const std::string& program, const std::optional<ntdlib::SndBuild>& build)
{
    // The converter makes empty files of a bank that it can't read. The export stops instead.
    ItemFile(archive, {ItemKind::kBank, bank, 0});
    const std::string& name = archive.Banks()[bank].name;
    std::vector<uint32_t> programs;
    try
    {
        programs = ProgramsOf(archive, bank);
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error("Can't read " + name + ". " + error.what());
    }

    if (programs.empty())
    {
        throw BankWithoutInstruments(name + " has no instruments.");
    }

    const auto plays = [bank](const ntdlib::rsar::SoundInfo& sound)
    {
        return sound.type == ntdlib::rsar::SoundType::kSequence && sound.bank == bank;
    };
    const auto first = std::ranges::find_if(archive.Sounds(), plays);
    const uint8_t pan_mode = first != archive.Sounds().end() ? first->pan_mode : 1;
    try
    {
        return export_::ConvertBank(archive, bank, pan_mode, SettingsOf(archive, build), program);
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error("Can't convert " + name + ". " + error.what());
    }
}

std::vector<std::string> SoundFontNames(const export_::BankConversion& conversion, const std::string& stem)
{
    if (conversion.sound_fonts.size() == 1)
    {
        return {stem + ".sf2"};
    }

    // Each program takes the digits of the last one.
    const std::size_t digits =
        conversion.sound_fonts.empty() ? 1 : std::to_string(conversion.sound_fonts.back().last).size();
    const auto padded = [digits](uint32_t program)
    {
        std::string number = std::to_string(program);
        number.insert(0, digits - number.size(), '0');
        return number;
    };

    std::vector<std::string> names;
    for (const export_::BankSoundFont& sound_font : conversion.sound_fonts)
    {
        names.push_back(stem + "_" + padded(sound_font.first) + "-" + padded(sound_font.last) + ".sf2");
    }

    return names;
}

bool WriteBankSfz(const export_::BankConversion& conversion, const std::filesystem::path& folder,
                  const std::string& name, const std::function<bool(const std::vector<std::string>&)>& replace)
{
    // A sample with other bytes stops the export first. The user then decides about the instruments' files that the
    // folder holds already.
    const std::filesystem::path files = folder / xsflib::PathFromUtf8(name);
    const std::filesystem::path samples = folder / xsflib::PathFromUtf8(export_::kSfzSamplesFolder);
    const std::vector<const export_::SfzSample*> new_samples =
        NewSamples(conversion.sfz.samples, samples, export_::kSfzSamplesFolder + " next to " + name);
    std::vector<std::string> existing;
    for (const export_::SfzFile& file : conversion.sfz.files)
    {
        std::error_code error;
        if (std::filesystem::exists(files / xsflib::PathFromUtf8(file.name), error))
        {
            existing.push_back(file.name);
        }
    }
    if (!existing.empty() && !replace(existing))
    {
        return false;
    }

    MakeFolder(files);
    for (const export_::SfzFile& file : conversion.sfz.files)
    {
        Write(files / xsflib::PathFromUtf8(file.name), file.text);
    }

    WriteSamples(new_samples, samples);

    return true;
}

} // namespace hokuto::song
