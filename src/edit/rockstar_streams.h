// SPDX-License-Identifier: MIT

// The streams of Rockstar's stream player in a file: the set that plays them, and Replace… of a stream with a WAV file
// (song/rockstar.h). A stream keeps its number, its rate and its encoding. Its data takes a new size, and the streams
// after it move on strippedwav.bin's sectors. The table takes the new offsets and sizes
// (ntdlib::rockstar::WriteStreams).

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "ntdlib/rockstar/streams.h"

#include "edit/files.h"
#include "format/file.h"
#include "song/rockstar.h"

namespace hokuto::edit
{

// The set of streams that `file`, a file of Rockstar's stream player, builds, with the game's row from the file's
// cartridge image. Throws std::invalid_argument for a file of another engine or without a cartridge, and the exceptions
// of format::RockstarFilesOf and song::LoadRockstarSet.
std::shared_ptr<const song::RockstarSet> RockstarSetOfFile(const format::File& file);

// A WAV file read for a stream: its details, and the stream's new data.
struct IncomingRockstarStream
{
    // The WAV file's details. `bytes` holds the stream's data in the stream's encoding, `channels` is 1 and `rate` the
    // stream's rate. The signal-to-noise ratio compares the WAV file's samples, in one channel at the stream's rate,
    // with the 8-bit samples that the game's channel plays of the new data.
    IncomingWave wave;

    std::size_t wav_channels = 0; // the WAV file's channels: 1 or 2
    std::size_t samples = 0;      // the WAV file's samples, in one channel at the stream's rate
    std::size_t padding = 0;      // the samples of silence after them, up to the end of the last chunk
};

// The stream that `bytes`, a WAV file, makes in the place of `record`'s stream: its channels mixed to one, resampled
// to the record's rate, and encoded in the record's encoding, padded with silence to whole chunks, and to at least
// kLeastAdpcmChunks of IMA-ADPCM (ntdlib::rockstar::EncodeStream). The stream doesn't loop: a loop of the WAV file is
// ignored, and its samples after the loop stay. Throws std::invalid_argument with a message for the user for a file
// that isn't a WAV file of one or two channels with samples, and for a stream that the table can't hold.
IncomingRockstarStream ReadIncomingRockstarStream(std::span<const uint8_t> bytes,
                                                  const ntdlib::rockstar::StreamRecord& record);

// `file`, a file of Rockstar's stream player, with `data`, the data of a stream in the stream's encoding, in the place
// of stream `stream`. The stream's record takes the new size (ntdlib::rockstar::Resized). Throws std::invalid_argument
// with a message for the user for a stream that the file doesn't have and for data that the record can't hold.
format::File WithRockstarStream(const format::File& file, uint32_t stream, std::span<const uint8_t> data);

} // namespace hokuto::edit
