// SPDX-License-Identifier: MIT

// The streams of a DS cartridge image whose game plays them through Rockstar's stream player: the radio stations, the
// music and the other streams of Grand Theft Auto: Chinatown Wars (ntdlib/rockstar/streams.h). The game has no
// sequence, bank or wave archive. Its sounds are the streams of the table `strippedwavheader.bin`, by their numbers,
// and their data in `strippedwav.bin`, two files of the container ROM.TOC and ROM.WAD.
//
// The game decodes each stream to 8-bit samples, and a hardware channel plays them. A stream plays its first pass from
// its head (ntdlib::rockstar::PassOf). ntdlib's StreamPlayer plays it on the DS's sound unit, with the registers that
// the game's code writes, in either mixing mode. The game's row (ntdlib::rockstar::Game) comes from the image's ARM9
// binary.

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ntdlib/ntr/sound.h"
#include "ntdlib/rockstar/game.h"
#include "ntdlib/rockstar/player.h"
#include "ntdlib/rockstar/streams.h"
#include "ntdlib/wave/decode.h"

#include "audio/renderer.h"
#include "song/sequence_model.h"

namespace hokuto::song
{

// The streams of a cartridge image, and the game's row that plays them.
struct RockstarSet
{
    RockstarSet() = default;
    RockstarSet(const RockstarSet&) = delete;
    RockstarSet& operator=(const RockstarSet&) = delete;

    const ntdlib::rockstar::Game* game = nullptr;
    std::vector<ntdlib::rockstar::StreamRecord> records; // the table's records, by the streams' numbers
    std::vector<uint8_t> table;                          // strippedwavheader.bin
    std::vector<uint8_t> streams;                        // strippedwav.bin

    // The slot of each stream in the game's table of radio stations, by the streams' numbers. Nothing for a stream
    // that isn't a station.
    std::vector<std::optional<uint32_t>> stations;
};

// The streams of `files`, the two files of a game's streams, with the row of the game of `image`, the cartridge image
// whose ARM9 binary contains the game's code. The image can leave out the bytes of 0xFF at its end
// (format::Cartridge). Throws xsflib::FormatError for bytes that aren't a DS image, for an image whose code isn't a
// release that ntdlib knows (ntdlib::rockstar::GameOf), and for a table of stations that doesn't read.
std::shared_ptr<const RockstarSet> LoadRockstarSet(std::span<const uint8_t> image, ntdlib::rockstar::StreamFiles files);

// The numbers of the streams of `set`, in order.
std::vector<uint32_t> RockstarStreams(const RockstarSet& set);

// The name of stream `stream`: STRM_ and its number, such as STRM_7.
std::string RockstarStreamName(uint32_t stream);

// The label of stream `stream` of `set` in the browser and the Wave window: its name, and the slot of a stream of the
// game's table of radio stations, counted from 1, such as "STRM_12 (Station 4)".
std::string RockstarStreamLabel(const RockstarSet& set, uint32_t stream);

// The name of the WAV file of stream `stream` of `set`: STRM_, its number padded to the digits of the last stream,
// and .wav, such as STRM_07.wav.
std::string RockstarWavFileName(const RockstarSet& set, uint32_t stream);

// The bytes of stream `stream` of `set` in strippedwav.bin, from its offset to the file's end. A short stream of 8-bit
// PCM plays past its size (ntdlib::rockstar::PassOf). Throws std::invalid_argument for a stream that `set` doesn't
// have, and xsflib::FormatError for an offset past the file's end.
std::span<const uint8_t> RockstarStreamBytes(const RockstarSet& set, uint32_t stream);

// The 8-bit samples that the game's channel plays of stream `stream` of `set`, in order
// (ntdlib::rockstar::StreamPlayer::Samples), with the decoder's known bugs as the game plays them. Throws
// std::runtime_error with a message for the user for a stream that can't be read.
std::vector<int8_t> RockstarPlayedSamples(const RockstarSet& set, uint32_t stream);

// The samples of RockstarPlayedSamples as 16-bit PCM in one channel, each 8-bit sample in the high byte, at the
// stream's rate, without a loop: the game restarts a stream as a whole. A WAV file of them holds the game's samples.
// Throws as RockstarPlayedSamples does.
ntdlib::wave::Pcm RockstarStreamPcm(const RockstarSet& set, uint32_t stream);

// Plays stream `stream` of `set` as the game's channel plays it (ntdlib::rockstar::StreamPlayer), from the head, at
// the full level of the game's channel, until its pass ends. In enhanced mixing, the sound unit mixes in its enhanced
// mode, and the decoder plays the fix of its known bug.
class RockstarStreamPreview final : public audio::Renderer
{
public:
    // Throws the exceptions of RockstarStreamBytes and of ntdlib::rockstar::StreamPlayer for a stream that can't be
    // played.
    RockstarStreamPreview(std::shared_ptr<const RockstarSet> set, uint32_t stream, Mixing mixing);

    int SampleRate() const override;
    std::size_t Render(float* out, std::size_t frames) override;

private:
    // Plays the next frame of the driver into frame_. Returns false once the stream has ended.
    bool NextFrame();

    std::shared_ptr<const RockstarSet> set_;
    std::unique_ptr<ntdlib::rockstar::StreamPlayer> player_;
    bool enhanced_ = false;
    bool ended_ = false;
    std::vector<ntdlib::ntr::SoundOutput> output_;
    std::vector<int16_t> samples_;
    std::vector<float> frame_;
    std::size_t frame_read_ = 0;
};

} // namespace hokuto::song
