// SPDX-License-Identifier: MIT

#include "song/rockstar.h"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/rockstar/game.h"
#include "ntdlib/rockstar/player.h"
#include "ntdlib/rockstar/streams.h"
#include "xsflib/binary.h"

#include "format/messages.h"
#include "song/console_model.h"
#include "song/items.h"
#include "song/pcm.h"
#include "song/preview_parts.h"

namespace hokuto::song
{

namespace rockstar = ntdlib::rockstar;

std::shared_ptr<const RockstarSet> LoadRockstarSet(std::span<const uint8_t> image, rockstar::StreamFiles files)
{
    // The game's row, and the slot of each station in the game's table.
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::ParsePartial(image);
    const rockstar::Game* game = rockstar::GameOf(rom);
    if (game == nullptr)
    {
        throw xsflib::FormatError(format::kUnknownRockstarRelease);
    }

    auto set = std::make_shared<RockstarSet>();
    set->game = game;
    set->stations.resize(files.records.size());
    const std::vector<uint32_t> stations =
        rockstar::StationsOf(*game, ntdlib::ntr::Arm9Code(rom), static_cast<uint32_t>(files.records.size()));
    for (std::size_t slot = 0; slot < stations.size(); slot++)
    {
        set->stations[stations[slot]] = static_cast<uint32_t>(slot);
    }

    set->records = std::move(files.records);
    set->table = std::move(files.table);
    set->streams = std::move(files.streams);

    return set;
}

std::vector<uint32_t> RockstarStreams(const RockstarSet& set)
{
    std::vector<uint32_t> streams(set.records.size());
    for (std::size_t i = 0; i < streams.size(); i++)
    {
        streams[i] = static_cast<uint32_t>(i);
    }

    return streams;
}

std::string RockstarStreamName(uint32_t stream)
{
    return "STRM_" + std::to_string(stream);
}

std::string RockstarStreamLabel(const RockstarSet& set, uint32_t stream)
{
    const std::string name = RockstarStreamName(stream);
    if (stream >= set.stations.size() || !set.stations[stream])
    {
        return name;
    }

    return name + " (Station " + std::to_string(*set.stations[stream] + 1) + ")";
}

std::string RockstarWavFileName(const RockstarSet& set, uint32_t stream)
{
    return "STRM_" + PaddedIndex(stream, set.records.size()) + ".wav";
}

std::span<const uint8_t> RockstarStreamBytes(const RockstarSet& set, uint32_t stream)
{
    if (stream >= set.records.size())
    {
        throw std::invalid_argument("The game has no stream " + std::to_string(stream) + ".");
    }

    const uint32_t offset = set.records[stream].offset;
    if (offset > set.streams.size())
    {
        throw xsflib::FormatError("stream " + std::to_string(stream) + " starts past the end of " +
                                  std::string(rockstar::kStreamFile));
    }

    return std::span<const uint8_t>(set.streams).subspan(offset);
}

std::vector<int8_t> RockstarPlayedSamples(const RockstarSet& set, uint32_t stream)
{
    try
    {
        const rockstar::StreamPlayer player(*set.game, stream, set.records.at(stream),
                                            RockstarStreamBytes(set, stream));
        const std::span<const int8_t> samples = player.Samples();
        return std::vector<int8_t>(samples.begin(), samples.end());
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error("Can't read " + RockstarStreamName(stream) + ". " + error.what());
    }
}

ntdlib::wave::Pcm RockstarStreamPcm(const RockstarSet& set, uint32_t stream)
{
    ntdlib::wave::Pcm pcm;
    pcm.sample_rate = set.records[stream].rate;
    pcm.channels.push_back(Pcm16Of(RockstarPlayedSamples(set, stream)));
    pcm.loop_end = static_cast<uint32_t>(pcm.channels[0].size());

    return pcm;
}

RockstarStreamPreview::RockstarStreamPreview(std::shared_ptr<const RockstarSet> set, uint32_t stream, Mixing mixing)
    : set_(std::move(set)), enhanced_(mixing == Mixing::kEnhanced)
{
    rockstar::StreamPlayerOptions options;
    options.enhanced = enhanced_;
    player_ = std::make_unique<rockstar::StreamPlayer>(*set_->game, stream, set_->records.at(stream),
                                                       RockstarStreamBytes(*set_, stream), options);
}

int RockstarStreamPreview::SampleRate() const
{
    return console_model::DsSampleRate(enhanced_ ? Mixing::kEnhanced : Mixing::kStrict);
}

std::size_t RockstarStreamPreview::Render(float* out, std::size_t frames)
{
    return preview_parts::RenderFrames(out, frames, frame_, frame_read_, [this] { return NextFrame(); });
}

bool RockstarStreamPreview::NextFrame()
{
    // A frame of the driver at a time, until the channel stops after the pass. A failure of the model ends the preview
    // too: the preview runs on the render thread, and an exception there would end the program.
    if (ended_ || !player_->Playing())
    {
        return false;
    }

    try
    {
        if (enhanced_)
        {
            frame_.clear();
            player_->Run(ntdlib::ntr::snd::kFrameClocks, frame_);
        }
        else
        {
            output_.clear();
            samples_.clear();
            player_->Run(ntdlib::ntr::snd::kFrameClocks, output_);
            ntdlib::ntr::AppendPcm16(output_, samples_);
            preview_parts::SetFrame(frame_, samples_);
        }
    }
    catch (const std::exception&)
    {
        ended_ = true;
        return false;
    }
    frame_read_ = 0;

    return !frame_.empty();
}

} // namespace hokuto::song
