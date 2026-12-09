// SPDX-License-Identifier: MIT

// hokuto_check_exports: the checks of the DS's sound archives and of DSE's files.

#include "check_exports.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/game_starts.h"
#include "ntdlib/dse/ticks.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/sequence_export/ntr/game_profiles.h"

namespace hokuto::tools::exports
{

namespace
{

// The options of ntdlib's frame for the sequence `label` of `archive`, of `game`: the build of the archive's driver,
// and what the sequence's profile sets (ntdlib::ntr::GameProfileOf), applied as ntdlib's DS converter applies it
// (ApplyProfile): the settings, the commands and the locks of channels. The output effect stays out.
export_::ntr::PerformOptions DsReferenceOptions(const hokuto::song::DsArchive& archive, const std::string& label,
                                                const std::optional<hokuto::song::DsGame>& game)
{
    export_::ntr::PerformOptions options;
    options.build = archive.build;
    if (game)
    {
        export_::ntr::ApplyProfile(ntdlib::ntr::GameProfileOf(game->code, game->path, game->index, label), options);
    }

    return options;
}

// Checks the conversions of the sounds of `ours`, the archive that a Hokuto file builds, against those of `theirs`, the
// game's archive of `game`. ntdlib's frame of a DS converter makes both conversions. `name` names the archive, and
// `only` a sound to check alone. Both sides name `program` as the program that made the files.
Counts CheckDsSounds(const hokuto::song::DsArchive& theirs_archive, const std::optional<hokuto::song::DsGame>& game,
                     const hokuto::song::DsArchive& ours_archive, const std::string& name, const std::string& only,
                     const std::string& program)
{
    Counts counts;
    for (const uint32_t sound : hokuto::song::DsSounds(theirs_archive))
    {
        const std::string sound_name = hokuto::song::DsSoundName(theirs_archive, sound);
        if (!only.empty() && sound_name != only)
        {
            continue;
        }

        counts.sounds++;
        Side theirs;
        Side ours;
        try
        {
            export_::ntr::Conversion converted =
                export_::ntr::ConvertSequence(theirs_archive.archive, *theirs_archive.sounds[sound], sound_name,
                                              DsReferenceOptions(theirs_archive, sound_name, game), program);
            theirs.conversion = hokuto::song::FrameConversion(std::move(converted));
        }
        catch (const std::exception& error)
        {
            theirs.error = error.what();
        }
        try
        {
            ours.conversion = hokuto::song::ConvertToMidi(ours_archive, sound, {}, program);
        }
        catch (const std::exception& error)
        {
            ours.error = error.what();
        }

        CompareSides(theirs, ours, name, sound_name, counts);
    }

    return counts;
}

} // namespace

int CheckDs(std::vector<uint8_t> bytes, const std::string& name, const std::string& only, const std::string& program)
{
    // Each archive's file, and the game's archive with the build of the image's driver and the archive's game.
    struct Archive
    {
        std::string name;
        hokuto::format::File file;
        std::shared_ptr<const hokuto::song::DsArchive> theirs;
        std::optional<hokuto::song::DsGame> game;
    };
    std::vector<Archive> archives;
    try
    {
        if (hokuto::format::IsDsArchive(bytes))
        {
            hokuto::format::File file = hokuto::format::ImportDsArchive(bytes);
            archives.push_back({name, std::move(file), hokuto::song::LoadDsArchive(std::move(bytes)), std::nullopt});
        }
        else
        {
            const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(bytes);
            const ntdlib::ntr::snd::Build build = hokuto::song::DsBuildOf(bytes);
            const std::vector<hokuto::format::DsArchivePlace> places = hokuto::format::DsArchivesIn(bytes);
            for (auto place = places.begin(); place != places.end(); ++place)
            {
                // The places come in the order of the files and of the offsets in each.
                const auto earlier =
                    std::count_if(places.begin(), place, [&place](const hokuto::format::DsArchivePlace& other)
                                  { return other.file == place->file; });
                const std::span<const uint8_t> data = rom.FileData(place->file).subspan(place->offset, place->size);
                archives.push_back(
                    {name + ": " + place->path + " at " + std::to_string(place->offset),
                     hokuto::format::ImportDsImage(bytes, *place),
                     hokuto::song::LoadDsArchive({data.begin(), data.end()}, build),
                     hokuto::song::DsGame{rom.Header().game_code, place->path, static_cast<uint32_t>(earlier)}});
            }
        }
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s: %s\n", name.c_str(), error.what());
        return 2;
    }

    bool differ = false;
    for (const Archive& archive : archives)
    {
        std::shared_ptr<const hokuto::song::DsArchive> ours;
        try
        {
            ours = hokuto::song::LoadDsArchive(hokuto::format::ExportArchive(archive.file), archive.theirs->build,
                                               hokuto::edit::DsGameOfFile(archive.file));
        }
        catch (const std::exception& error)
        {
            std::fprintf(stderr, "%s: %s\n", archive.name.c_str(), error.what());
            return 2;
        }
        const Counts counts = CheckDsSounds(*archive.theirs, archive.game, *ours, archive.name, only, program);
        std::printf("%s: %zu sequences checked. %zu differ, and %zu fail on both sides.\n", archive.name.c_str(),
                    counts.sounds, counts.differ, counts.failed);
        differ = differ || counts.differ > 0;
    }

    return differ ? 1 : 0;
}

int CheckDse(const std::vector<uint8_t>& bytes, const std::string& name, const std::string& only,
             const std::string& program)
{
    std::shared_ptr<const hokuto::song::DseSet> theirs_set;
    std::shared_ptr<const hokuto::song::DseSet> ours_set;
    std::string game_code;
    std::optional<ntdlib::dse::GameStarts> game_starts;
    try
    {
        theirs_set = hokuto::song::LoadDseSet(bytes);
        game_code = hokuto::song::DseGameCodeOf(bytes);
        ours_set = hokuto::edit::DseSetOfFile(hokuto::format::ImportDseImage(bytes));

        // ntdlib's converter takes the rows of the game's table where the game's code doesn't match its profile.
        try
        {
            game_starts.emplace(ntdlib::ntr::Rom::Parse(bytes));
        }
        catch (const xsflib::FormatError&)
        {
        }
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s: %s\n", name.c_str(), error.what());
        return 2;
    }

    Counts counts;
    for (const uint32_t sound : hokuto::song::DseSounds(*theirs_set))
    {
        const std::string sound_name = hokuto::song::DseSoundName(*theirs_set, sound);
        if (!only.empty() && sound_name != only)
        {
            continue;
        }

        counts.sounds++;
        Side theirs;
        Side ours;
        try
        {
            // ntdlib's converter plays each folder with the tick of the game's settings (ntdlib::dse::TickOf) and the
            // voices that the game leaves the driver (ntdlib::dse::HeldVoicesOf and VoiceCountOf), and starts each song
            // in its first state (ntdlib::dse::GameStarts).
            const export_::dse::SequenceInput& input = theirs_set->sounds[sound];
            export_::dse::PerformOptions options;
            options.build = theirs_set->build;
            options.tick_microseconds = ntdlib::dse::TickOf(game_code, input.folder)
                                            .tick_microseconds.value_or(ntdlib::dse::Driver::kTickMicroseconds);
            options.held_voices = ntdlib::dse::HeldVoicesOf(game_code);
            options.voices = ntdlib::dse::VoiceCountOf(game_code);
            if (!input.ref.effect)
            {
                options.song_start =
                    ntdlib::dse::StartOf(game_starts ? game_starts->StatesOf(input.ref.path).front()
                                                     : ntdlib::dse::SongStatesOf(game_code, input.ref.path).front());
            }
            export_::dse::Conversion converted =
                export_::dse::ConvertSequence(theirs_set->sounds[sound].Files(), sound_name, options, program);
            theirs.conversion = hokuto::song::FrameConversion(std::move(converted));
        }
        catch (const std::exception& error)
        {
            theirs.error = error.what();
        }
        try
        {
            ours.conversion = hokuto::song::ConvertToMidi(*ours_set, sound, program);
        }
        catch (const std::exception& error)
        {
            ours.error = error.what();
        }

        CompareSides(theirs, ours, name, sound_name, counts);
    }
    std::printf("%s: %zu sounds of DSE checked. %zu differ, and %zu fail on both sides.\n", name.c_str(), counts.sounds,
                counts.differ, counts.failed);

    return counts.differ > 0 ? 1 : 0;
}

} // namespace hokuto::tools::exports
