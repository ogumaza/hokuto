// SPDX-License-Identifier: MIT

#include "edit/rockstar_streams.h"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "ntdlib/rockstar/streams.h"
#include "ntdlib/sar/formats.h"
#include "xsflib/wav.h"

#include "audio/resampler.h"
#include "edit/files.h"
#include "edit/files_internal.h"
#include "format/archive.h"
#include "format/file.h"
#include "format/kinds.h"
#include "song/pcm.h"
#include "song/rockstar.h"

namespace hokuto::edit
{

namespace rockstar = ntdlib::rockstar;

std::shared_ptr<const song::RockstarSet> RockstarSetOfFile(const format::File& file)
{
    if (!file.native || file.native->engine != format::Engine::kRockstar || !file.native->cartridge)
    {
        throw std::invalid_argument("The file contains no streams of Rockstar's stream player in a cartridge image.");
    }

    return song::LoadRockstarSet(format::CartridgeImage(*file.native->cartridge), format::RockstarFilesOf(file));
}

IncomingRockstarStream ReadIncomingRockstarStream(std::span<const uint8_t> bytes, const rockstar::StreamRecord& record)
{
    // The WAV file's samples, in the one channel of a stream, at the stream's rate.
    const xsflib::WavContents wav = ReadWavFile(bytes);
    const std::size_t channels = wav.channels.size();
    if (channels > 2)
    {
        throw std::invalid_argument("It has " + std::to_string(channels) +
                                    " channels. A stream can take only one or two, mixed to one.");
    }
    if (wav.channels[0].empty())
    {
        throw std::invalid_argument("It has no samples.");
    }

    std::vector<int16_t> samples = MonoOf(wav.channels);
    if (wav.rate != record.rate)
    {
        samples = audio::Resample(samples, wav.rate, record.rate);
    }

    // The data in the stream's encoding, and the record that the data gives.
    IncomingRockstarStream incoming;
    incoming.wave.bytes = rockstar::EncodeStream(record.adpcm, samples);
    rockstar::StreamRecord resized;
    try
    {
        resized = rockstar::Resized(record, static_cast<uint32_t>(incoming.wave.bytes.size()));
    }
    catch (const std::invalid_argument& error)
    {
        throw std::invalid_argument(format::CantText("encode it as a stream", error.what()));
    }

    const rockstar::StreamPass pass = rockstar::PassOf(resized);
    incoming.wav_channels = channels;
    incoming.samples = samples.size();
    incoming.padding = pass.samples - samples.size();

    // The details of the WAV file, and how far the game's 8-bit samples are from its samples.
    IncomingWave& wave = incoming.wave;
    wave.encoding = record.adpcm ? ntdlib::sar::WaveEncoding::kImaAdpcm : ntdlib::sar::WaveEncoding::kPcm8;
    wave.channels = 1;
    wave.rate = record.rate;
    wave.frames = samples.size();
    wave.wav_rate = wav.rate;
    wave.wav_frames = wav.channels[0].size();
    TakeWavDetails(wav, wave);

    const std::vector<int8_t> played =
        rockstar::PlayedSamples(resized, wave.bytes, static_cast<uint32_t>(samples.size()));
    const std::vector<int16_t> heard = song::Pcm16Of(played);

    NoiseSums sums;
    AddNoise(samples, heard, sums);
    wave.signal_to_noise = SignalToNoise(sums);

    return incoming;
}

format::File WithRockstarStream(const format::File& file, uint32_t stream, std::span<const uint8_t> data)
{
    rockstar::StreamFiles files = format::RockstarFilesOf(file);
    if (stream >= files.records.size())
    {
        throw std::invalid_argument("The file has no stream " + std::to_string(stream) + ".");
    }

    // Each stream's bytes from its offset, with the new data in the stream's place.
    std::vector<std::vector<uint8_t>> sectors;
    for (const rockstar::StreamRecord& record : files.records)
    {
        const std::span<const uint8_t> held = rockstar::SectorsOf(record, files.streams);
        sectors.emplace_back(held.begin(), held.end());
    }

    try
    {
        files.records[stream] = rockstar::Resized(files.records[stream], static_cast<uint32_t>(data.size()));
    }
    catch (const std::invalid_argument& error)
    {
        throw std::invalid_argument(format::CantText("replace the stream", error.what()));
    }
    sectors[stream].assign(data.begin(), data.end());

    // The table with the new offsets, then each stream on its sectors.
    const rockstar::StreamFiles written = rockstar::WriteStreams(files.records, sectors);
    const std::vector<rockstar::StreamRecord> records = rockstar::ParseStreamTable(written.table);
    std::vector<ntdlib::sar::Piece> pieces;
    pieces.emplace_back(written.table);
    for (const rockstar::StreamRecord& record : records)
    {
        const std::span<const uint8_t> held = rockstar::SectorsOf(record, written.streams);
        pieces.emplace_back(std::vector<uint8_t>(held.begin(), held.end()));
    }

    format::File result = file;
    result.native.Edit([&pieces](format::NativeArchive& native) { native.pieces = std::move(pieces); });

    return result;
}

} // namespace hokuto::edit
