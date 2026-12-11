// SPDX-License-Identifier: MIT

// Tests the streams of Rockstar's stream player in a file (format/archive.h, edit/rockstar_streams.h, song/rockstar.h
// and the Wave window's view in app/item_views.h) on a made-up cartridge image of ntdlib's testing/rockstar_files.h:
// three streams, of IMA-ADPCM, 8-bit PCM and IMA-ADPCM. The expected sizes and offsets come from the layout that
// ntdlib/rockstar/streams.h gives: chunks of 12 blocks of 0x804 bytes or of 0x18000 bytes, and each stream on whole
// sectors of 512 bytes after the stream before. No game data.

#include "song/rockstar.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/rockstar/game.h"
#include "ntdlib/rockstar/streams.h"
#include "ntdlib/rockstar/wad.h"
#include "ntdlib/sar/formats.h"
#include "ntdlib/testing/game_words.h"
#include "ntdlib/testing/nds_files.h"
#include "ntdlib/testing/rockstar_files.h"
#include "seqlib/wav.h"
#include "xsflib/testing/check.h"

#include "app/item_views.h"
#include "edit/rockstar_streams.h"
#include "format/archive.h"
#include "format/file.h"
#include "format/model.h"
#include "format/text.h"
#include "song/played.h"

namespace
{

namespace format = hokuto::format;
namespace edit = hokuto::edit;
namespace song = hokuto::song;
namespace rockstar = ntdlib::rockstar;

using xsflib::testing::ErrorOf;

constexpr uint32_t kRate = 16000;

// A sine of `count` samples at 441 Hz and half of full scale, at `rate`.
std::vector<int16_t> Sine(std::size_t count, uint32_t rate = kRate)
{
    std::vector<int16_t> samples(count);
    for (std::size_t i = 0; i < count; i++)
    {
        samples[i] = static_cast<int16_t>(std::lround(16000.0 * std::sin(2.0 * 3.14159265358979 * 441.0 * i / rate)));
    }

    return samples;
}

// A record of a stream of one channel at kRate, of IMA-ADPCM or of 8-bit PCM, with `bytes` of data.
rockstar::StreamRecord Record(bool adpcm, uint32_t bytes)
{
    const rockstar::StreamRecord format{.format_tag = static_cast<uint16_t>(adpcm ? 0x11 : 1),
                                        .channels = 1,
                                        .rate = kRate,
                                        .bytes_per_second = adpcm ? kRate / 2 : kRate,
                                        .block_align = static_cast<uint16_t>(adpcm ? rockstar::kAdpcmBlockBytes : 1),
                                        .bits = static_cast<uint16_t>(adpcm ? 4 : 8),
                                        .adpcm = adpcm};

    return rockstar::Resized(format, bytes);
}

// The files of the three streams: a chunk of IMA-ADPCM, a chunk of PCM and two chunks of IMA-ADPCM.
rockstar::StreamFiles ThreeStreams()
{
    const std::vector<std::vector<uint8_t>> data = {rockstar::EncodeStream(true, Sine(20000)),
                                                    rockstar::EncodeStream(false, Sine(30000)),
                                                    rockstar::EncodeStream(true, Sine(60000))};
    std::vector<rockstar::StreamRecord> records;
    for (std::size_t i = 0; i < data.size(); i++)
    {
        records.push_back(Record(i != 1, static_cast<uint32_t>(data[i].size())));
    }

    return rockstar::WriteStreams(records, data);
}

// The image of the three streams. Its ARM9 binary holds the words of the game's row, and the game's table of radio
// stations names stream 1 alone.
std::vector<uint8_t> ThreeStreamImage()
{
    const rockstar::Game& game = rockstar::Games()[0];
    std::vector<ntdlib::ntr::GameWord> words = rockstar::WordsOf(game);
    words.push_back({.address = game.stations, .value = 1});
    words.push_back({.address = game.stations + 4, .value = 0xFFFFFFFF});
    const rockstar::StreamFiles files = ThreeStreams();

    return ntdlib::testing::rockstar_files::StreamImage(files.streams, files.records,
                                                        ntdlib::testing::CodeWithWords(words).bytes);
}

// The set of the three streams that the file of the image builds.
std::shared_ptr<const song::RockstarSet> ThreeStreamSet()
{
    return edit::RockstarSetOfFile(format::ImportRockstarImage(ThreeStreamImage()));
}

// An image comes back byte for byte from its file without an edit, and its file holds the image's two files.
void TestImport()
{
    const std::vector<uint8_t> image = ThreeStreamImage();
    XSFLIB_CHECK(format::HoldsRockstarStreams(image));

    const format::File file = format::ImportRockstarImage(image);

    XSFLIB_CHECK(file.engine == format::Engine::kRockstar);
    XSFLIB_CHECK(format::ExportRockstarImage(file).image == image);
    const rockstar::StreamFiles files = format::RockstarFilesOf(file);
    XSFLIB_CHECK(files.records == ThreeStreams().records);
    XSFLIB_CHECK(files.streams == ThreeStreams().streams);

    // An image whose code is no release that ntdlib knows.
    const rockstar::StreamFiles three = ThreeStreams();
    const std::vector<uint8_t> unknown = ntdlib::testing::rockstar_files::StreamImage(three.streams, three.records);
    XSFLIB_CHECK(format::HoldsRockstarStreams(unknown));
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { format::ImportRockstarImage(unknown); }).empty());

    // Another game's ROM.TOC and ROM.WAD, which don't read as the container.
    ntdlib::testing::nds_files::Image other;
    other.files = {{"ROM.TOC", std::vector<uint8_t>(6, 0xFF)}, {"ROM.WAD", std::vector<uint8_t>(16, 1)}};
    XSFLIB_CHECK(!format::HoldsRockstarStreams(ntdlib::testing::nds_files::BuildImage(other).first));
}

// A WAV file becomes the stream's encoding at its rate, in one channel, padded with silence to whole chunks: at least
// kLeastAdpcmChunks of IMA-ADPCM, whose shorter streams the game's channel cuts.
void TestIncoming()
{
    const rockstar::StreamRecord adpcm = Record(true, rockstar::kAdpcmChunkBytes);
    const rockstar::StreamRecord pcm = Record(false, rockstar::kPcmChunkSamples);

    const edit::IncomingRockstarStream mono =
        edit::ReadIncomingRockstarStream(seqlib::WavFile(Sine(10000), kRate), adpcm);

    XSFLIB_CHECK(mono.wave.bytes.size() == rockstar::kLeastAdpcmChunks * rockstar::kAdpcmChunkBytes);
    XSFLIB_CHECK(mono.wave.encoding == ntdlib::sar::WaveEncoding::kImaAdpcm);
    XSFLIB_CHECK(mono.wave.channels == 1 && mono.wav_channels == 1);
    XSFLIB_CHECK(mono.wave.rate == kRate && mono.wave.wav_rate == kRate);
    XSFLIB_CHECK(mono.samples == 10000);
    XSFLIB_CHECK(mono.padding == rockstar::kLeastAdpcmChunks * rockstar::kAdpcmChunkSamples - 10000);
    XSFLIB_CHECK(mono.wave.signal_to_noise.has_value());

    // Two chunks of PCM for more samples than one holds.
    const edit::IncomingRockstarStream longer =
        edit::ReadIncomingRockstarStream(seqlib::WavFile(Sine(100000), kRate), pcm);
    XSFLIB_CHECK(longer.wave.bytes.size() == 2 * rockstar::kPcmChunkSamples);
    XSFLIB_CHECK(longer.wave.encoding == ntdlib::sar::WaveEncoding::kPcm8);
    XSFLIB_CHECK(longer.padding == 2 * rockstar::kPcmChunkSamples - 100000);

    // A file of exactly one chunk of PCM takes that chunk, with no silence after it.
    const edit::IncomingRockstarStream whole =
        edit::ReadIncomingRockstarStream(seqlib::WavFile(Sine(rockstar::kPcmChunkSamples), kRate), pcm);
    XSFLIB_CHECK(whole.wave.bytes.size() == rockstar::kPcmChunkSamples);
    XSFLIB_CHECK(whole.samples == rockstar::kPcmChunkSamples && whole.padding == 0);

    // Two channels mix to one, and another rate takes the stream's rate.
    seqlib::Pcm stereo;
    stereo.channels = {Sine(8000, 32000), Sine(8000, 32000)};
    const edit::IncomingRockstarStream resampled =
        edit::ReadIncomingRockstarStream(seqlib::WavFile(stereo, 32000), adpcm);
    XSFLIB_CHECK(resampled.wav_channels == 2 && resampled.wave.channels == 1);
    XSFLIB_CHECK(resampled.wave.rate == kRate && resampled.wave.wav_rate == 32000);
    XSFLIB_CHECK(resampled.samples >= 3999 && resampled.samples <= 4001);

    // Three channels, and bytes that aren't a WAV file.
    seqlib::Pcm three;
    three.channels = {Sine(100), Sine(100), Sine(100)};
    XSFLIB_CHECK(
        !ErrorOf<std::invalid_argument>([&] { edit::ReadIncomingRockstarStream(seqlib::WavFile(three, kRate), adpcm); })
             .empty());
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>(
                      [&] { edit::ReadIncomingRockstarStream(std::vector<uint8_t>(64, 0x52), adpcm); })
                      .empty());
}

// A longer stream 0 takes the new size, and the streams after it move on whole sectors with their bytes.
void TestReplace()
{
    const format::File file = format::ImportRockstarImage(ThreeStreamImage());
    const rockstar::StreamFiles before = format::RockstarFilesOf(file);
    const std::vector<uint8_t> data = rockstar::EncodeStream(true, Sine(70000));

    const format::File edited = edit::WithRockstarStream(file, 0, data);

    const rockstar::StreamFiles after = format::RockstarFilesOf(edited);
    XSFLIB_CHECK(after.records.size() == 3);
    // The size of IMA-ADPCM is its blocks' bytes rounded up to a sector.
    XSFLIB_CHECK(after.records[0].size ==
                 (rockstar::kLeastAdpcmChunks * rockstar::kAdpcmChunkBytes + rockstar::kSectorBytes - 1) /
                     rockstar::kSectorBytes * rockstar::kSectorBytes);
    XSFLIB_CHECK(after.records[0].sector_size == after.records[0].size);
    XSFLIB_CHECK(after.records[0].blocks == rockstar::kLeastAdpcmChunks * rockstar::kAdpcmChunkBlocks - 12);
    const std::span<const uint8_t> held = rockstar::SectorsOf(after.records[0], after.streams);
    XSFLIB_CHECK(std::vector<uint8_t>(held.begin(), held.begin() + static_cast<std::ptrdiff_t>(data.size())) == data);
    for (std::size_t stream = 1; stream < 3; stream++)
    {
        const rockstar::StreamRecord& record = after.records[stream];
        const rockstar::StreamRecord& previous = after.records[stream - 1];
        XSFLIB_CHECK(record.offset == previous.offset + previous.sector_size);
        XSFLIB_CHECK(record.offset % rockstar::kSectorBytes == 0);
        XSFLIB_CHECK(record.size == before.records[stream].size);
        const std::span<const uint8_t> moved = rockstar::SectorsOf(record, after.streams);
        const std::span<const uint8_t> kept = rockstar::SectorsOf(before.records[stream], before.streams);
        XSFLIB_CHECK(std::vector<uint8_t>(moved.begin(), moved.end()) ==
                     std::vector<uint8_t>(kept.begin(), kept.end()));
    }

    // The edited image reads back with the same files.
    const format::File again = format::ImportRockstarImage(format::ExportRockstarImage(edited).image);
    XSFLIB_CHECK(format::RockstarFilesOf(again).records == after.records);
    XSFLIB_CHECK(format::RockstarFilesOf(again).streams == after.streams);

    // After the edit, the program builds the set of the new version and lists the browser's items again
    // (App::BuildArchive, App::FollowItems). The edit keeps the three streams, and no sequence places are read again.
    const song::Played played(edit::RockstarSetOfFile(edited));
    XSFLIB_CHECK(song::SequencePlacesStay(played, {.sounds = 3}));

    // A stream that the file doesn't have, and data that isn't whole blocks.
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>([&] { edit::WithRockstarStream(file, 3, data); }).empty());
    XSFLIB_CHECK(
        !ErrorOf<std::invalid_argument>([&] { edit::WithRockstarStream(file, 0, std::vector<uint8_t>(100)); }).empty());
}

// A smaller stream leaves the later files of ROM.WAD in their places: the image keeps its size, and zeros follow the
// smaller file of the streams up to the next file.
void TestShrink()
{
    const format::File file = format::ImportRockstarImage(ThreeStreamImage());
    const format::File grown = format::ImportRockstarImage(
        format::ExportRockstarImage(edit::WithRockstarStream(file, 1, rockstar::EncodeStream(false, Sine(100000))))
            .image);
    const std::vector<uint8_t> grown_image = format::ExportRockstarImage(grown).image;

    const format::File shrunk = edit::WithRockstarStream(grown, 1, rockstar::EncodeStream(false, Sine(1000)));
    const std::vector<uint8_t> image = format::ExportRockstarImage(shrunk).image;

    XSFLIB_CHECK(image.size() == grown_image.size());
    const format::File again = format::ImportRockstarImage(image);
    XSFLIB_CHECK(format::RockstarFilesOf(again).records == format::RockstarFilesOf(shrunk).records);
    XSFLIB_CHECK(format::RockstarFilesOf(again).streams == format::RockstarFilesOf(shrunk).streams);
    const ntdlib::ntr::Rom before = ntdlib::ntr::Rom::Parse(grown_image);
    const ntdlib::ntr::Rom after = ntdlib::ntr::Rom::Parse(image);
    const std::optional<rockstar::WadPlace> streams = rockstar::FindWadFile(after, rockstar::kStreamFile);
    const std::optional<rockstar::WadPlace> table = rockstar::FindWadFile(after, rockstar::kStreamTableFile);
    XSFLIB_CHECK(streams && table);
    XSFLIB_CHECK(streams->size < rockstar::FindWadFile(before, rockstar::kStreamFile)->size);
    XSFLIB_CHECK(table->image_offset == rockstar::FindWadFile(before, rockstar::kStreamTableFile)->image_offset);
    XSFLIB_CHECK(std::all_of(image.begin() + streams->image_offset + streams->size, image.begin() + table->image_offset,
                             [](uint8_t b) { return b == 0; }));
}

// A file of the engine reads back from its binary form and its text form. The model form refuses it.
void TestForms()
{
    const format::File file = edit::WithRockstarStream(format::ImportRockstarImage(ThreeStreamImage()), 0,
                                                       rockstar::EncodeStream(true, Sine(70000)));

    const std::vector<uint8_t> binary = format::Write(file);
    const std::string text = format::WriteText(file);

    XSFLIB_CHECK(format::Read(binary) == file);
    XSFLIB_CHECK(format::ReadText(text) == file);
    XSFLIB_CHECK(format::ExportRockstarImage(format::Read(binary)).image == format::ExportRockstarImage(file).image);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { format::ModelOf(file); }).find("Rockstar") != std::string::npos);
}

// The set reads the game's row and its stations. A station's slot shows beside its stream.
void TestNames()
{
    const std::shared_ptr<const song::RockstarSet> set = ThreeStreamSet();

    XSFLIB_CHECK(set->game == &rockstar::Games()[0]);
    XSFLIB_CHECK(set->stations == (std::vector<std::optional<uint32_t>>{std::nullopt, 0u, std::nullopt}));

    XSFLIB_CHECK(song::RockstarStreams(*set) == (std::vector<uint32_t>{0, 1, 2}));
    XSFLIB_CHECK(song::RockstarStreamName(2) == "STRM_2");
    XSFLIB_CHECK(song::RockstarStreamLabel(*set, 0) == "STRM_0");
    XSFLIB_CHECK(song::RockstarStreamLabel(*set, 1) == "STRM_1 (Station 1)");
    XSFLIB_CHECK(song::RockstarWavFileName(*set, 2) == "STRM_2.wav");
}

// The Wave window shows the 8-bit samples that the game plays of a pass, read-only, with the stream's encoding and
// rate.
void TestWaveView()
{
    const std::shared_ptr<const song::RockstarSet> set = ThreeStreamSet();

    const hokuto::app::WaveView adpcm = hokuto::app::MakeRockstarStreamView(*set, 2);
    const hokuto::app::WaveView pcm = hokuto::app::MakeRockstarStreamView(*set, 1);

    XSFLIB_CHECK(adpcm.rockstar && adpcm.stream);
    XSFLIB_CHECK(adpcm.name == "STRM_2");
    XSFLIB_CHECK(adpcm.values.encoding == ntdlib::sar::WaveEncoding::kImaAdpcm);
    XSFLIB_CHECK(adpcm.values.rate == kRate);
    const std::vector<int8_t> played = song::RockstarPlayedSamples(*set, 2);
    XSFLIB_CHECK(adpcm.samples.size() == 1 && adpcm.samples[0].size() == played.size());
    XSFLIB_CHECK(adpcm.held == played.size() && !played.empty());
    XSFLIB_CHECK(adpcm.samples[0][1000] == played[1000] * 256);
    XSFLIB_CHECK(adpcm.encodings == (std::vector<ntdlib::sar::WaveEncoding>{ntdlib::sar::WaveEncoding::kImaAdpcm}));
    XSFLIB_CHECK(pcm.name == "STRM_1 (Station 1)");
    XSFLIB_CHECK(pcm.values.encoding == ntdlib::sar::WaveEncoding::kPcm8);
    XSFLIB_CHECK(pcm.held == song::RockstarPlayedSamples(*set, 1).size());
    XSFLIB_CHECK(!ErrorOf<std::out_of_range>([&] { hokuto::app::MakeRockstarStreamView(*set, 3); }).empty());
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("rockstar",
                                    []
                                    {
                                        TestImport();
                                        TestIncoming();
                                        TestReplace();
                                        TestShrink();
                                        TestForms();
                                        TestNames();
                                        TestWaveView();
                                    });
}
