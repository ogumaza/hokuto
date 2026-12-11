// SPDX-License-Identifier: MIT

// Checks the import, the playback and the export of the streams of Rockstar's stream player in DS cartridge images
// (format::ImportRockstarImage, song/rockstar.h, edit/rockstar_streams.h). For each image, it checks:
//
// - The import makes a piece of each stream, and the pieces give the image's two files back byte for byte.
// - The export of the unedited file reproduces the image byte for byte, with no stale hash.
// - The binary form reproduces the file. With --text, so does the text form.
// - Each stream plays the 8-bit samples that ntdlib's decoder gives of its pass (ntdlib::rockstar::PlayedSamples), and
//   the preview of the first stream sounds in both mixing modes.
// - Four replacements, each from a WAV file that the tool makes: a station with a shorter stream, a short stream of
//   IMA-ADPCM with a longer one, a stream of 8-bit PCM, and a stream that grows the image past 128 MiB. The export of
//   each edit imports again with the edited table and data. Every other stream keeps its bytes, every other file of
//   ROM.WAD and of the image keeps its bytes, and the replaced stream plays its new samples.
//
// With --write <folder>, the tool writes each edited image there, as <case>.nds, for the checks that run the game's
// code on it. It also writes the 8-bit samples that StreamPlayer plays of the replaced stream as <case>.wav, and the
// edited file's two files of ROM.WAD as <case>.strippedwav.bin and <case>.strippedwavheader.bin.
//
// The tool prints a line for each image and each case. It returns 1 when any check fails, and 2 without an image.
//
//     check_rockstar [--text] [--write <folder>] <image.nds>...

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "ntdlib/ntr/rom.h"
#include "ntdlib/rockstar/streams.h"
#include "ntdlib/rockstar/wad.h"
#include "xsflib/console.h"
#include "xsflib/files.h"
#include "xsflib/wav.h"

#include "audio/renderer.h"
#include "edit/rockstar_streams.h"
#include "format/archive.h"
#include "format/file.h"
#include "layout_problems.h"
#include "song/items.h"
#include "song/rockstar.h"
#include "song/sequence_model.h"

namespace
{

namespace rockstar = ntdlib::rockstar;
using hokuto::format::File;
using hokuto::tools::layout::CheckForms;
using hokuto::tools::layout::Problem;

// The rate of the WAV file of the first case. The other cases make their WAV files at the stream's rate.
constexpr uint32_t kWavRate = 44100;

// The growth of strippedwav.bin in the last case, past the image's free bytes.
constexpr uint32_t kGrowthBytes = 12 * 1024 * 1024;

// Counts a problem for each file of `edited` other than ROM.TOC and ROM.WAD, and for each file of ROM.WAD other than
// the two files of the streams, whose bytes differ from those in `original`.
void CheckOtherFiles(const std::string& what, std::span<const uint8_t> original, std::span<const uint8_t> edited)
{
    const ntdlib::ntr::Rom before = ntdlib::ntr::Rom::Parse(original);
    const ntdlib::ntr::Rom after = ntdlib::ntr::Rom::Parse(edited);
    // The files keep their IDs. An overlay's file has no path.
    for (const ntdlib::ntr::RomFile& file : before.Files())
    {
        if (file.path == "ROM.TOC" || file.path == "ROM.WAD")
        {
            continue;
        }

        if (!std::ranges::equal(before.FileData(file.id), after.FileData(file.id)))
        {
            Problem(what, "file " + std::to_string(file.id) + " (" + file.path + ") doesn't keep its bytes");
        }
    }

    const std::map<uint32_t, std::span<const uint8_t>> wad_before = rockstar::WadFilesByHash(before);
    const std::map<uint32_t, std::span<const uint8_t>> wad_after = rockstar::WadFilesByHash(after);
    if (wad_before.empty() || wad_after.empty())
    {
        Problem(what, "an image has no ROM.TOC and ROM.WAD");
    }
    const uint32_t streams = rockstar::NameHash(rockstar::kStreamFile);
    const uint32_t table = rockstar::NameHash(rockstar::kStreamTableFile);
    std::size_t changed = 0;
    for (const auto& [hash, bytes] : wad_before)
    {
        const auto found = wad_after.find(hash);
        if (hash != streams && hash != table && (found == wad_after.end() || !std::ranges::equal(bytes, found->second)))
        {
            changed++;
        }
    }
    if (changed > 0 || wad_after.size() != wad_before.size())
    {
        Problem(what, std::to_string(changed) + " files of ROM.WAD don't keep their bytes");
    }
}

// A WAV file of `seconds` seconds at `rate` in `channels` channels: a tone that glides from 220 Hz to 880 Hz, with a
// quieter tone a fifth above it in the second channel.
std::vector<uint8_t> MadeWav(double seconds, uint32_t rate, uint16_t channels)
{
    const auto frames = static_cast<std::size_t>(seconds * rate);
    std::vector<int16_t> samples(frames * channels);
    double phase = 0.0;
    for (std::size_t i = 0; i < frames; i++)
    {
        const double t = static_cast<double>(i) / static_cast<double>(frames);
        phase += 2.0 * std::numbers::pi * (220.0 + 660.0 * t) / rate;
        samples[i * channels] = static_cast<int16_t>(std::lround(12000.0 * std::sin(phase)));
        if (channels == 2)
        {
            samples[i * channels + 1] = static_cast<int16_t>(std::lround(6000.0 * std::sin(1.5 * phase)));
        }
    }

    return xsflib::WavFile(samples, channels, rate);
}

// The seconds of a WAV file at the stream's rate whose data takes `bytes` bytes in the encoding of `record`. A part of
// a block counts its part of the block's samples: rockstar::SamplesIn counts whole blocks only, and the cases' WAV
// files, on which the anchors ran, take these lengths.
double SecondsFor(const rockstar::StreamRecord& record, uint64_t bytes)
{
    const double samples = record.adpcm
                               ? static_cast<double>(bytes) / rockstar::kAdpcmBlockBytes * rockstar::kAdpcmBlockSamples
                               : static_cast<double>(bytes);
    return samples / record.rate;
}

// Whether the samples that `set` plays of each stream are those of ntdlib's decoder over the stream's pass. Returns the
// samples of every stream.
std::size_t CheckSamples(const std::string& what, const hokuto::song::RockstarSet& set)
{
    std::size_t total = 0;
    for (const uint32_t stream : hokuto::song::RockstarStreams(set))
    {
        const rockstar::StreamRecord& record = set.records[stream];
        const std::vector<int8_t> played = hokuto::song::RockstarPlayedSamples(set, stream);
        const rockstar::StreamPass pass = rockstar::PassOf(record);
        const std::vector<int8_t> decoded =
            rockstar::PlayedSamples(record, hokuto::song::RockstarStreamBytes(set, stream), pass.samples);
        const std::size_t compared = std::min(played.size(), decoded.size());
        if (compared == 0 ||
            !std::equal(played.begin(), played.begin() + static_cast<std::ptrdiff_t>(compared), decoded.begin()))
        {
            Problem(what, hokuto::song::RockstarStreamName(stream) + " doesn't play the decoder's samples");
        }
        total += played.size();
    }

    return total;
}

// Whether the preview of stream `stream` of `set` sounds in `mixing` within its first second.
bool PreviewSounds(const std::shared_ptr<const hokuto::song::RockstarSet>& set, uint32_t stream,
                   hokuto::song::Mixing mixing)
{
    hokuto::song::RockstarStreamPreview preview(set, stream, mixing);
    std::vector<float> out(static_cast<std::size_t>(preview.SampleRate()) * 2);
    const std::size_t frames = preview.Render(out.data(), out.size() / 2);

    return std::any_of(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(frames * 2),
                       [](float sample) { return sample != 0.0f; });
}

// One replacement: a name, the stream and the WAV file that takes its place.
struct Case
{
    std::string name;
    uint32_t stream = 0;
    std::vector<uint8_t> wav;
};

// The cases of `set`: a station replaced at kWavRate in stereo, the shortest stream of IMA-ADPCM that isn't a station
// replaced with a stream eight times as long, the first stream of 8-bit PCM, and the longest stream grown by
// kGrowthBytes. A case without a stream of its kind stays out.
std::vector<Case> CasesOf(const hokuto::song::RockstarSet& set)
{
    std::vector<Case> cases;
    const std::vector<rockstar::StreamRecord>& records = set.records;
    const auto station = std::ranges::find_if(set.stations, [](const auto& slot) { return slot.has_value(); });
    if (station != set.stations.end())
    {
        const auto stream = static_cast<uint32_t>(station - set.stations.begin());
        cases.push_back({"shorter_station", stream, MadeWav(20.0, kWavRate, 2)});
    }

    std::optional<uint32_t> shortest;
    std::optional<uint32_t> pcm;
    uint32_t longest = 0;
    for (uint32_t s = 0; s < records.size(); s++)
    {
        if (records[s].adpcm && !set.stations[s] && (!shortest || records[s].size < records[*shortest].size))
        {
            shortest = s;
        }
        if (!records[s].adpcm && !pcm)
        {
            pcm = s;
        }
        if (records[s].size > records[longest].size)
        {
            longest = s;
        }
    }

    if (shortest)
    {
        const rockstar::StreamRecord& record = records[*shortest];
        cases.push_back({"longer_stream", *shortest, MadeWav(8.0 * SecondsFor(record, record.size), record.rate, 1)});
    }
    if (pcm)
    {
        const rockstar::StreamRecord& record = records[*pcm];
        cases.push_back({"pcm_stream", *pcm, MadeWav(std::max(SecondsFor(record, record.size), 1.0), record.rate, 1)});
    }

    const rockstar::StreamRecord& record = records[longest];
    cases.push_back(
        {"past_128_mib", longest, MadeWav(SecondsFor(record, uint64_t{record.size} + kGrowthBytes), record.rate, 1)});

    return cases;
}

// Replaces the stream of `replaced` in `file`, the import of `image`, and checks the export. Writes the edited image
// and the replaced stream's samples to `folder` when it has one.
void CheckCase(const std::string& path, const File& file, std::span<const uint8_t> image, const Case& replaced,
               const std::optional<std::filesystem::path>& folder)
{
    const std::string what = path + " " + replaced.name;
    const std::shared_ptr<const hokuto::song::RockstarSet> set = hokuto::edit::RockstarSetOfFile(file);
    const rockstar::StreamRecord& record = set->records.at(replaced.stream);

    // The edit and its export.
    const hokuto::edit::IncomingRockstarStream incoming =
        hokuto::edit::ReadIncomingRockstarStream(replaced.wav, record);
    const File edited = hokuto::edit::WithRockstarStream(file, replaced.stream, incoming.wave.bytes);
    const hokuto::format::DsImageExport exported = hokuto::format::ExportRockstarImage(edited);

    // The export imports again with the edited table and data.
    const File again = hokuto::format::ImportRockstarImage(exported.image);
    const rockstar::StreamFiles edited_files = hokuto::format::RockstarFilesOf(edited);
    const rockstar::StreamFiles again_files = hokuto::format::RockstarFilesOf(again);
    if (again_files.table != edited_files.table || again_files.streams != edited_files.streams)
    {
        Problem(what, "the export doesn't import again as the edited file");
    }

    // The replaced stream holds its new data, and every other stream keeps its bytes.
    const std::vector<rockstar::StreamRecord>& records = again_files.records;
    const std::span<const uint8_t> held = rockstar::SectorsOf(records[replaced.stream], again_files.streams);
    if (!std::ranges::equal(held.first(incoming.wave.bytes.size()), incoming.wave.bytes))
    {
        Problem(what, "the replaced stream doesn't hold its new data");
    }
    for (uint32_t s = 0; s < records.size(); s++)
    {
        if (s != replaced.stream && !std::ranges::equal(rockstar::SectorsOf(set->records[s], set->streams),
                                                        rockstar::SectorsOf(records[s], again_files.streams)))
        {
            Problem(what, hokuto::song::RockstarStreamName(s) + " doesn't keep its bytes");
        }
    }
    CheckOtherFiles(what, image, exported.image);
    CheckForms(what, edited, false);

    // The replaced stream plays the WAV file's samples, then the silence that pads them.
    const std::shared_ptr<const hokuto::song::RockstarSet> played = hokuto::edit::RockstarSetOfFile(again);
    const std::vector<int8_t> samples = hokuto::song::RockstarPlayedSamples(*played, replaced.stream);
    if (samples.size() < incoming.samples)
    {
        Problem(what, "the replaced stream plays " + std::to_string(samples.size()) + " of its " +
                          std::to_string(incoming.samples) + " samples");
    }

    if (folder)
    {
        const std::filesystem::path image_path = *folder / (replaced.name + ".nds");
        const std::filesystem::path wav_path = *folder / (replaced.name + ".wav");
        const std::filesystem::path streams_path = *folder / (replaced.name + "." + std::string(rockstar::kStreamFile));
        const std::filesystem::path table_path =
            *folder / (replaced.name + "." + std::string(rockstar::kStreamTableFile));
        const std::vector<uint8_t> wav =
            hokuto::song::PcmAsWav(hokuto::song::RockstarStreamPcm(*played, replaced.stream), replaced.name);
        if (xsflib::WriteFile(image_path, exported.image) || xsflib::WriteFile(wav_path, wav) ||
            xsflib::WriteFile(streams_path, edited_files.streams) || xsflib::WriteFile(table_path, edited_files.table))
        {
            Problem(what, "the files can't be written");
        }
    }

    std::printf(
        "%s: STRM_%u, %zu samples and %zu of padding, %.1f dB signal to noise; image of %zu bytes, %zu stale "
        "hashes\n",
        what.c_str(), replaced.stream, incoming.samples, incoming.padding, incoming.wave.signal_to_noise.value_or(0.0),
        exported.image.size(), exported.stale.size());
    for (const ntdlib::ntr::StaleHash& stale : exported.stale)
    {
        std::printf("  stale: %s\n", stale.what.c_str());
    }
}

void CheckImage(const std::string& path, std::span<const uint8_t> image, bool text,
                const std::optional<std::filesystem::path>& folder)
{
    // The import: a piece of each stream, which gives the image's two files back.
    const File file = hokuto::format::ImportRockstarImage(image);
    const rockstar::StreamFiles files = hokuto::format::RockstarFilesOf(file);
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);
    const std::optional<rockstar::WadPlace> table = rockstar::FindWadFile(rom, rockstar::kStreamTableFile);
    const std::optional<rockstar::WadPlace> streams = rockstar::FindWadFile(rom, rockstar::kStreamFile);
    if (!std::ranges::equal(files.table, image.subspan(table->image_offset, table->size)) ||
        !std::ranges::equal(files.streams, image.subspan(streams->image_offset, streams->size)))
    {
        Problem(path, "the pieces don't give the image's files back");
    }

    // The export of the unedited file, and the forms.
    const hokuto::format::DsImageExport exported = hokuto::format::ExportDsImage(file);
    if (!std::ranges::equal(exported.image, image))
    {
        Problem(path, "the export doesn't give the image back");
    }
    if (!exported.stale.empty())
    {
        Problem(path, "the export leaves hashes stale, and changes nothing");
    }
    CheckForms(path, file, text);

    // The samples of every stream, and the preview of the first.
    const std::shared_ptr<const hokuto::song::RockstarSet> set = hokuto::edit::RockstarSetOfFile(file);
    const std::size_t samples = CheckSamples(path, *set);
    for (const hokuto::song::Mixing mixing : {hokuto::song::Mixing::kStrict, hokuto::song::Mixing::kEnhanced})
    {
        if (!PreviewSounds(set, 0, mixing))
        {
            Problem(path, "the preview of STRM_0 is silent");
        }
    }

    const std::size_t stations = static_cast<std::size_t>(
        std::ranges::count_if(set->stations, [](const auto& slot) { return slot.has_value(); }));
    std::printf("%s: %zu streams, %zu of them stations, %zu samples played\n", path.c_str(), set->records.size(),
                stations, samples);

    for (const Case& replaced : CasesOf(*set))
    {
        try
        {
            CheckCase(path, file, image, replaced, folder);
        }
        catch (const std::exception& error)
        {
            Problem(path + " " + replaced.name, error.what());
        }
    }
}

} // namespace

int main(int argc, char** argv)
{
    const std::vector<std::string> arguments = xsflib::console::Arguments(argc, argv);
    bool text = false;
    std::optional<std::filesystem::path> folder;
    std::vector<std::string> paths;
    for (std::size_t a = 1; a < arguments.size(); a++)
    {
        if (arguments[a] == "--text")
        {
            text = true;
        }
        else if (arguments[a] == "--write" && a + 1 < arguments.size())
        {
            folder = xsflib::PathFromUtf8(arguments[++a]);
        }
        else
        {
            paths.push_back(arguments[a]);
        }
    }

    if (paths.empty())
    {
        std::fputs("Usage: check_rockstar [--text] [--write <folder>] <image.nds>...\n", stderr);
        return 2;
    }

    const auto check = [&](const std::string& path, const std::vector<uint8_t>& image)
    {
        CheckImage(path, image, text, folder);
    };
    return hokuto::tools::layout::CheckFiles(paths, check);
}
