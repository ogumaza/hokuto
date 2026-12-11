// SPDX-License-Identifier: MIT

// The import and the export of the streams of Rockstar's stream player in a DS cartridge image (format/archive.h): the
// table strippedwavheader.bin and the streams' file strippedwav.bin, two files of the container ROM.TOC and ROM.WAD
// (ntdlib/rockstar/wad.h and ntdlib/rockstar/streams.h).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/rom_writer.h"
#include "ntdlib/rockstar/game.h"
#include "ntdlib/rockstar/streams.h"
#include "ntdlib/rockstar/wad.h"
#include "xsflib/binary.h"

#include "format/archive.h"
#include "format/file.h"
#include "format/messages.h"

namespace hokuto::format
{

namespace rockstar = ntdlib::rockstar;

namespace
{

// The bytes of the container's file `name` in `rom`. Throws xsflib::FormatError for an image without the file.
std::span<const uint8_t> RequiredWadFile(const ntdlib::ntr::Rom& rom, std::string_view name)
{
    const std::optional<std::span<const uint8_t>> bytes = rockstar::WadFileBytes(rom, name);
    if (!bytes)
    {
        throw xsflib::FormatError("the image's ROM.WAD contains no " + std::string(name));
    }

    return *bytes;
}

} // namespace

bool HoldsRockstarStreams(std::span<const uint8_t> image)
{
    // An image whose ROM.TOC or ROM.WAD doesn't read is another game's.
    try
    {
        return rockstar::ReadStreamTable(ntdlib::ntr::Rom::Parse(image)).has_value();
    }
    catch (const xsflib::FormatError&)
    {
        return false;
    }
}

File ImportRockstarImage(std::span<const uint8_t> image)
{
    // The game's code has to be a release that ntdlib knows: the player plays the streams with its row.
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);
    const std::optional<std::vector<rockstar::StreamRecord>> records = rockstar::ReadStreamTable(rom);
    if (!records)
    {
        throw xsflib::FormatError("the image contains no streams of Rockstar's stream player");
    }
    if (rockstar::GameOf(rom) == nullptr)
    {
        throw xsflib::FormatError(kUnknownRockstarRelease);
    }

    // The table, then each stream's sectors, in the order of the streams' numbers.
    const std::span<const uint8_t> table = RequiredWadFile(rom, rockstar::kStreamTableFile);
    const std::span<const uint8_t> streams = RequiredWadFile(rom, rockstar::kStreamFile);
    std::vector<ntdlib::sar::Piece> pieces;
    pieces.emplace_back(std::vector<uint8_t>(table.begin(), table.end()));
    for (const rockstar::StreamRecord& record : *records)
    {
        const std::span<const uint8_t> sectors = rockstar::SectorsOf(record, streams);
        pieces.emplace_back(std::vector<uint8_t>(sectors.begin(), sectors.end()));
    }

    File file;
    file.engine = Engine::kRockstar;
    file.native = NativeArchive{.engine = Engine::kRockstar,
                                .pieces = std::move(pieces),
                                .game_sizes = GameSizes{streams.size() + table.size(), {}},
                                .cartridge = CartridgeOf(image)};

    return file;
}

rockstar::StreamFiles RockstarFilesOf(std::span<const ntdlib::sar::Piece> pieces)
{
    const auto bytes_of = [](const ntdlib::sar::Piece& piece) -> const std::vector<uint8_t>&
    {
        const auto* bytes = std::get_if<std::vector<uint8_t>>(&piece);
        if (bytes == nullptr)
        {
            throw std::invalid_argument("A file of streams holds only runs of bytes.");
        }

        return *bytes;
    };

    if (pieces.empty())
    {
        throw std::invalid_argument("The file holds no table of streams.");
    }

    const std::vector<rockstar::StreamRecord> records = rockstar::ParseStreamTable(bytes_of(pieces.front()));
    if (records.size() != pieces.size() - 1)
    {
        throw std::invalid_argument("The file holds " + std::to_string(pieces.size() - 1) + " streams, and its table " +
                                    std::to_string(records.size()) + ".");
    }

    std::vector<std::vector<uint8_t>> sectors;
    for (std::size_t i = 1; i < pieces.size(); i++)
    {
        sectors.push_back(bytes_of(pieces[i]));
    }

    return rockstar::WriteStreams(records, sectors);
}

std::vector<uint8_t> RockstarPairBytes(std::span<const ntdlib::sar::Piece> pieces)
{
    rockstar::StreamFiles files = RockstarFilesOf(pieces);
    std::vector<uint8_t> pair = std::move(files.streams);
    pair.insert(pair.end(), files.table.begin(), files.table.end());

    return pair;
}

rockstar::StreamFiles RockstarFilesOf(const File& file)
{
    if (!file.native || file.native->engine != Engine::kRockstar)
    {
        throw std::invalid_argument("The file holds no streams of Rockstar's stream player.");
    }

    return RockstarFilesOf(*file.native->pieces);
}

DsImageExport ExportRockstarImage(const File& file, const std::optional<ntdlib::ntr::DsiKeys>& keys)
{
    if (!file.native || file.native->engine != Engine::kRockstar || !file.native->cartridge)
    {
        throw std::invalid_argument("The file contains no DS cartridge image to export.");
    }

    // The image comes back as it is while both files hold its bytes.
    std::vector<uint8_t> image = CartridgeImage(*file.native->cartridge);
    rockstar::StreamFiles files = RockstarFilesOf(file);
    {
        const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);
        if (std::ranges::equal(files.table, RequiredWadFile(rom, rockstar::kStreamTableFile)) &&
            std::ranges::equal(files.streams, RequiredWadFile(rom, rockstar::kStreamFile)))
        {
            return {std::move(image), {}};
        }
    }

    std::map<std::string, std::vector<uint8_t>, std::less<>> written;
    written.emplace(std::string(rockstar::kStreamTableFile), std::move(files.table));
    written.emplace(std::string(rockstar::kStreamFile), std::move(files.streams));
    ntdlib::ntr::RomWrite rewritten = rockstar::WithWadFiles(image, written, keys);

    return {std::move(rewritten.image), std::move(rewritten.stale)};
}

} // namespace hokuto::format
