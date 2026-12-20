// SPDX-License-Identifier: MIT

// The views of the Replace window on the DS.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "ntdlib/sdat/formats.h"

#include "app/replace_view.h"
#include "edit/ds_banks.h"
#include "edit/ds_new_items.h"
#include "edit/files.h"
#include "edit/rockstar_streams.h"
#include "format/file.h"
#include "song/ds.h"
#include "song/sequence.h"

namespace hokuto::app
{

// The sequence file of the DS that `source.midi` converts to with the pairings of the source. The source gets the
// commands and the warnings of the song.
std::vector<uint8_t> ReadDsMidi(ReplaceSource& source);

// The source gets the pairings that the map of the file for bank `bank` of the DS contains for its MIDI file.
void ProposeDsMidiMap(ReplaceSource& source, uint32_t bank);

// The view of `bytes`, a bank file (`kind` kBank) or a wave archive file (kWaveArchive) of the DS, in the place of item
// `source.sound` of the DS's archive `source.played.Ds()`. The view contains the result, or the reason why the edit
// can't be made. Play plays a sound that plays the item. Throws std::invalid_argument with a message for the user for
// bytes that aren't such a file.
ReplaceView MakeDsFileReplaceView(const ReplaceSource& source, edit::FileKind kind, std::span<const uint8_t> bytes);

// The view of `bytes`, a sequence file of the DS, in the place of the sequence of sound `source.sound`.
// MakeDsFileReplaceView makes views of the same form.
ReplaceView MakeDsSequenceReplaceView(const ReplaceSource& source, std::span<const uint8_t> bytes);

// The view of `incoming` in the place of wave `wave` of wave archive `source.sound` of the DS's archive
// `source.played.Ds()`: from a WAV file (`wav`) or from a wave file. `changes` describes what the current wave contains
// (edit::ChangesOfDsWave).
ReplaceView MakeDsWaveReplaceView(const ReplaceSource& source, uint32_t wave, const edit::IncomingWave& incoming,
                                  bool wav, const edit::WaveChanges& changes, std::optional<format::File> result,
                                  std::string error);

// The name that the Import window offers first for the file `file_name` on the DS: the file's name without its
// extension, with a number after it while an item of the archive holds the name. An archive without names gets an empty
// name.
std::string FirstDsName(const song::DsArchive& archive, const std::string& file_name);

// What the rows of the Import window of `kind` offer first: for a sequence, the bank of sound `source.sound`, and for a
// bank, for each slot that it names, the archive's last wave archive that contains the waves that the slot requires.
// The values are places in the lists of song::DsBanks and song::DsWaveArchives.
std::vector<int> FirstDsRows(const ReplaceSource& source, edit::DsNewItem kind, std::span<const uint8_t> bytes);

// The wave archives of the slots of a new DS bank: for each slot of `slots`, the wave archive that its row of `rows`
// chooses, as a place in `wave_archives`. A slot without a choice gets ntdlib::sdat::kNoWaveArchive.
std::array<uint16_t, ntdlib::sdat::kWaveArchiveSlots> ChosenDsSlots(std::span<const edit::DsBankSlot> slots,
                                                                    std::span<const int> rows,
                                                                    std::span<const uint32_t> wave_archives);

// The Import window of `bytes` as a new item of `source.played.Ds()` named `name` (File > Import > Sequence…, Bank… or
// Wave Archive…, and Project > Add Sequence Sound…). `bytes` is a sequence file, a bank file or a wave archive file of
// the DS. `rows` contains the choice of each row. A new sequence sound copies the settings of sound `source.sound`. The
// view contains no result. Throws std::invalid_argument with a message for the user for bytes of another kind.
ReplaceView MakeDsImportView(const ReplaceSource& source, edit::DsNewItem kind, std::span<const uint8_t> bytes,
                             const std::string& name, const std::vector<int>& rows);

// The Replace window of a DS stream: `incoming`, the stream of a WAV file or a stream file, replaces stream
// `source.sound`. `result` contains the version that the edit makes, or `error` why it can't be made. Play plays the
// new stream.
ReplaceView MakeDsStreamReplaceView(const ReplaceSource& source, const edit::IncomingWave& incoming, bool wav,
                                    const edit::WaveChanges& changes, std::optional<format::File> result,
                                    std::string error);

// The Replace window of a stream of Rockstar's stream player: `incoming`, the stream of a WAV file, replaces stream
// `source.sound`. `result` contains the version that the edit makes, or `error` why it can't be made. The window offers
// no choices. Its warnings give the silence that pads the stream to whole chunks, or to the fewest chunks of IMA-ADPCM
// that the game plays in full, what the WAV file loses, and the new size.
ReplaceView MakeRockstarStreamReplaceView(const ReplaceSource& source, const edit::IncomingRockstarStream& incoming,
                                          std::optional<format::File> result, std::string error);

// The Import window of a new DS stream of `incoming`, named `name`. Its settings copy stream `source.sound`, one of
// `source.models`, or else the default settings of Hokuto. The edit of the window uses the bytes that `view.wave`
// contains.
ReplaceView MakeDsStreamImportView(const ReplaceSource& source, const edit::IncomingWave& incoming, bool wav,
                                   const std::string& name);

// The Import window of `incoming` as a new wave after the waves of wave archive `source.sound` (File > Import > Audio
// File… or Wave…). `incoming` is a WAV file or a wave file of the DS. Without a result, `error` says why the wave can't
// go in.
ReplaceView MakeDsNewWaveView(const ReplaceSource& source, const edit::IncomingWave& incoming, bool wav,
                              std::optional<format::File> result, std::string error);

// The wave archive that `choices` gives bank `bank` for the new waves of copied instruments, while a slot of the bank
// names it. Otherwise nothing: the wave archive of the bank's first slot takes them (edit::DsInstrumentCopyPlan).
std::optional<uint32_t> NewWaveArchiveOf(const std::map<uint32_t, uint32_t>& choices, const song::DsArchive& archive,
                                         uint32_t bank);

// Whether the copies of `plan` ask which wave archive takes their waves: they add a wave, and the slots of bank `bank`
// name two or more wave archives.
bool AsksForWaveArchive(const song::DsArchive& archive, uint32_t bank, const edit::DsCopyPlan& plan);

// Fills `view` for the copies `copies` in bank `bank`, with new waves in `wave_archive` (NewWaveArchiveOf): the
// Copied waves menu where the copies ask for a wave archive (AsksForWaveArchive), and the lines on the waves for the
// warnings.
void OfferCopiedWaves(ReplaceView& view, const song::DsArchive& archive, uint32_t bank,
                      std::span<const edit::DsInstrumentCopy> copies, std::optional<uint32_t> wave_archive);

// The Paste Instrument window of `copy` in bank `bank` of the archive `source.played.Ds()`, with new waves in
// `wave_archive`. Without a result, the view says why the paste can't be made.
ReplaceView MakeDsPasteView(const ReplaceSource& source, const edit::DsInstrumentCopy& copy, uint32_t bank,
                            std::optional<uint32_t> wave_archive);

// What WAV or SWAV files dropped on a DS bank make: the bank's model with the name and the programs of the edit
// (edit::WithDroppedDsWaves), the new version of `file`, and the places of the new waves.
struct DsWaveDrop
{
    edit::DroppedDsWaves dropped;
    format::File file;
    edit::DsNewWaves added;
};

// The drop of `waves`, each a wave file of the DS, on bank `bank` of `archive`, the archive that `file` builds, with
// the new waves in `wave_archive` (edit::DsNewWavePlaces). `region` is the region of the drop, or nothing for the list
// of programs. Throws std::invalid_argument with a message for the user as edit::DsNewWavePlaces,
// edit::WithDroppedDsWaves, edit::WithDsNewWaves and edit::WithDsBankModel do.
DsWaveDrop DsWaveDropOf(const format::File& file, const song::DsArchive& archive, uint32_t bank,
                        std::optional<std::pair<uint32_t, std::size_t>> region,
                        std::span<const std::vector<uint8_t>> waves, std::optional<uint32_t> wave_archive);

// The window of the drop of `waves`, the files `names`, on bank `bank` of the archive `source.played.Ds()`
// (DsWaveDropOf). Where the slots of the bank name two or more wave archives, its menu chooses the one that takes the
// waves. Without a result, the view says why the drop can't be made. Throws std::invalid_argument with a message for
// the user as edit::WithDroppedDsWaves does.
ReplaceView MakeDsWaveDropView(const ReplaceSource& source, uint32_t bank, const std::vector<std::string>& names,
                               std::optional<std::pair<uint32_t, std::size_t>> region,
                               std::span<const std::vector<uint8_t>> waves, std::optional<uint32_t> wave_archive);

} // namespace hokuto::app
