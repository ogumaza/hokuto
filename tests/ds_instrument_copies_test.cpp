// SPDX-License-Identifier: MIT

// Tests the copies of an instrument from one DS bank into another (edit/ds_banks.h), on the archive of
// ds_instrument_copies_fixtures.h. A copy keeps each region's kind and values. A wave of a wave archive in the target
// bank's slots stays there. A wave that a wave archive of the bank contains with the same bytes plays from there. Any
// other wave goes in once, with its bytes, after the waves of the chosen wave archive, by default the target's first.
// The copy then plays as the instrument that it copies.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "ntdlib/sdat/files.h"
#include "ntdlib/sdat/formats.h"
#include "ntdlib/sdat/layout.h"
#include "ntdlib/testing/sdat_files.h"
#include "xsflib/testing/check.h"

#include "ds_instrument_copies_fixtures.h"
#include "edit/ds_banks.h"
#include "edit/ds_new_items.h"
#include "edit/ds_waves.h"
#include "format/archive.h"
#include "format/file.h"
#include "format/text.h"
#include "song/ds.h"
#include "song/preview.h"

using hokuto::format::File;
using xsflib::testing::ErrorOf;

namespace
{

namespace edit = hokuto::edit;

// The first 20,000 frames of a note of `key` on program `program` of bank `bank`.
std::vector<float> NoteOf(const song::DsArchive& archive, uint32_t bank, int program, int key)
{
    song::DsNotePreview preview(archive, bank, program, key, 100, std::make_shared<std::atomic<bool>>(false));
    std::vector<float> out(2 * 20000);
    out.resize(2 * preview.Render(out.data(), 20000));

    return out;
}

// The file in both forms gives the same archive.
void CheckForms(const File& file)
{
    const std::vector<uint8_t> exported = hokuto::format::ExportArchive(file);
    XSFLIB_CHECK(hokuto::format::ExportArchive(hokuto::format::Read(hokuto::format::Write(file))) == exported);
    XSFLIB_CHECK(hokuto::format::ExportArchive(hokuto::format::ReadText(hokuto::format::WriteText(file))) == exported);
}

// The key split takes the wave of wave archive 1 once, after the target's wave, and plays wave archive 0's wave from
// the target's first slot. Each run keeps its values, and the copy plays as the source at a key of each run.
void TestCopy()
{
    const File file = hokuto::format::ImportDsArchive(MakeArchive());
    const std::shared_ptr<const song::DsArchive> archive = Load(file);
    const edit::DsCopiedInstrument copied = edit::DsInstrumentOf(*archive, kSource, 0);
    SEQLIB_CHECK_EQ(copied.name, "program 0 of BANK_SOURCE");
    XSFLIB_CHECK(copied.wave_archives == (std::array<uint16_t, 4>{1, 0, kNone, kNone}));
    SEQLIB_REQUIRE(copied.waves.size() == 2);
    XSFLIB_CHECK(copied.waves.at({1, 1}) == WaveBytesOf(*archive, 1, 1) &&
                 copied.waves.at({0, 0}) == WaveBytesOf(*archive, 0, 0));

    const File edited = edit::WithDsInstrumentCopies(file, *archive, kTarget, {{{copied, 1}}});
    CheckForms(edited);
    const std::shared_ptr<const song::DsArchive> after = Load(edited);
    const sdat::Bank bank = edit::DsBankModelOf(*after, kTarget);
    SEQLIB_REQUIRE(bank.instruments.size() == 2);
    const sdat::Instrument& copy = bank.instruments[1];
    const sdat::Instrument source = edit::DsBankModelOf(*archive, kSource).instruments[0];
    SEQLIB_REQUIRE(copy.type == sdat::InstrumentType::kKeySplit && copy.regions.size() == 3);
    XSFLIB_CHECK(copy.split_keys == source.split_keys);
    for (std::size_t run = 0; run < 3; run++)
    {
        sdat::Region values = copy.regions[run];
        values.wave = source.regions[run].wave;
        values.wave_archive = source.regions[run].wave_archive;
        XSFLIB_CHECK(values == source.regions[run]);
    }
    XSFLIB_CHECK(copy.regions[0].wave_archive == 0 && copy.regions[0].wave == 1 && copy.regions[1].wave == 1);
    XSFLIB_CHECK(copy.regions[2].wave_archive == 0 && copy.regions[2].wave == 0);
    const sdat::Instrument kept = edit::DsBankModelOf(*archive, kTarget).instruments[0];
    XSFLIB_CHECK(bank.instruments[0].type == kept.type && bank.instruments[0].region == kept.region);

    // The target's wave archive gains the one wave. The other files keep their bytes.
    XSFLIB_CHECK(song::DsWaveCount(*after, 0) == 2 && WaveBytesOf(*after, 0, 1) == WaveBytesOf(*archive, 1, 1));
    XSFLIB_CHECK(WaveBytesOf(*after, 0, 0) == WaveBytesOf(*archive, 0, 0));
    for (const uint32_t id : {0u, 2u, 4u})
    {
        XSFLIB_CHECK(std::ranges::equal(after->archive.File(id), archive->archive.File(id)));
    }

    for (const int key : {30, 60, 110})
    {
        const std::vector<float> played = NoteOf(*after, kTarget, 1, key);
        XSFLIB_CHECK(!played.empty() && played == NoteOf(*after, kSource, 0, key));
    }
}

// A square wave takes no wave. A drum set's noise stays noise, and its wave goes in. Two copies that play one wave
// take it once, at the free programs.
void TestSeveralCopies()
{
    const File file = hokuto::format::ImportDsArchive(MakeArchive());
    const std::shared_ptr<const song::DsArchive> archive = Load(file);
    const std::vector<uint32_t> programs = edit::FreeDsPrograms(edit::DsBankModelOf(*archive, kTarget), 3);
    XSFLIB_CHECK(programs == std::vector<uint32_t>({1, 2, 3}));
    const std::vector<uint32_t> taken = {0, 2};
    XSFLIB_CHECK(edit::FreeDsPrograms(edit::DsBankModelOf(*archive, kTarget), 2, taken) ==
                 std::vector<uint32_t>({1, 3}));
    const std::vector<edit::DsInstrumentCopy> copies = {{edit::DsInstrumentOf(*archive, kSource, 1), programs[0]},
                                                        {edit::DsInstrumentOf(*archive, kSource, 2), programs[1]},
                                                        {edit::DsInstrumentOf(*archive, kSource, 0), programs[2]}};
    XSFLIB_CHECK(copies[0].instrument.waves.empty() && copies[1].instrument.waves.size() == 1);

    const File edited = edit::WithDsInstrumentCopies(file, *archive, kTarget, copies);
    const std::shared_ptr<const song::DsArchive> after = Load(edited);
    const sdat::Bank bank = edit::DsBankModelOf(*after, kTarget);
    SEQLIB_REQUIRE(bank.instruments.size() == 4);
    XSFLIB_CHECK(bank.instruments[1].type == sdat::InstrumentType::kPsg && bank.instruments[1].region.wave == 3);
    const sdat::Instrument& drums = bank.instruments[2];
    SEQLIB_REQUIRE(drums.type == sdat::InstrumentType::kDrumSet && drums.regions.size() == 2);
    XSFLIB_CHECK(drums.min_key == 36 && drums.max_key == 37 && drums.regions[0].type == sdat::InstrumentType::kNoise);
    XSFLIB_CHECK(drums.regions[1].wave_archive == 0 && drums.regions[1].wave == 1 && drums.regions[1].pan == 100);
    XSFLIB_CHECK(song::DsWaveCount(*after, 0) == 3 && WaveBytesOf(*after, 0, 1) == WaveBytesOf(*archive, 1, 0) &&
                 WaveBytesOf(*after, 0, 2) == WaveBytesOf(*archive, 1, 1));
    XSFLIB_CHECK(bank.instruments[3].regions[0].wave == 2 && bank.instruments[3].regions[2].wave == 0);
    XSFLIB_CHECK(NoteOf(*after, kTarget, 2, 37) == NoteOf(*after, kSource, 2, 37));
}

// A wave of the target's wave archive whose bytes changed after the copy goes in as a new wave. The edits that the
// bank can't take are refused.
void TestChangedWaveAndRefusals()
{
    const File file = hokuto::format::ImportDsArchive(MakeArchive());
    const std::shared_ptr<const song::DsArchive> archive = Load(file);
    const edit::DsCopiedInstrument copied = edit::DsInstrumentOf(*archive, kSource, 0);

    const std::vector<uint8_t> other_waves = files::WaveArchive({Ramp(6)});
    const std::vector<uint8_t> other = sdat::WaveBytes(sdat::WaveArchive::Parse(other_waves).waves[0]);
    const File changed = edit::WithDsWaveBytes(file, *archive, 0, 0, other);
    const std::shared_ptr<const song::DsArchive> changed_archive = Load(changed);
    const File edited = edit::WithDsInstrumentCopies(changed, *changed_archive, kTarget, {{{copied, 1}}});
    const std::shared_ptr<const song::DsArchive> after = Load(edited);
    const sdat::Instrument copy = edit::DsBankModelOf(*after, kTarget).instruments.at(1);
    XSFLIB_CHECK(song::DsWaveCount(*after, 0) == 3 && copy.regions.at(2).wave == 1 &&
                 WaveBytesOf(*after, 0, 1) == WaveBytesOf(*archive, 0, 0) && copy.regions.at(0).wave == 2);

    // A program with an instrument, a program without one, and a region whose slot has no wave archive.
    SEQLIB_CHECK_EQ(
        ErrorOf<std::invalid_argument>([&] { edit::WithDsInstrumentCopies(file, *archive, kTarget, {{{copied, 0}}}); }),
        "Program 0 already has an instrument.");
    SEQLIB_CHECK_EQ(ErrorOf<std::invalid_argument>([&] { edit::DsInstrumentOf(*archive, kSource, 5); }),
                    "Can't copy program 5 of BANK_SOURCE. The bank has no instrument at program 5.");
    const File no_slot = edit::WithDsBankSlots(file, kSource, {1, kNone, kNone, kNone});
    SEQLIB_CHECK_EQ(ErrorOf<std::invalid_argument>([&] { edit::DsInstrumentOf(*Load(no_slot), kSource, 0); }),
                    "Can't copy program 0 of BANK_SOURCE. A region plays a wave of slot 1. "
                    "The slot has no wave archive.");
}

// A copy into the second wave archive of a bank: the new wave goes after its waves, the region names its slot, and the
// first wave archive keeps its bytes. The number of new waves is the same for each choice.
void TestChosenWaveArchive()
{
    const File file = hokuto::format::ImportDsArchive(MakeChoiceArchive());
    const std::shared_ptr<const song::DsArchive> archive = Load(file);
    const edit::DsInstrumentCopy copy{edit::DsInstrumentOf(*archive, kChoiceSource, 0), 1};
    XSFLIB_CHECK(edit::DsBankWaveArchives(*archive, kChoiceTarget) == std::vector<uint32_t>({0, 1}));
    XSFLIB_CHECK(edit::DsBanksOfWaveArchive(*archive, kSecondWaves) == std::vector<uint32_t>({0, 2}));

    const edit::DsCopyPlan first = edit::DsInstrumentCopyPlan(*archive, kChoiceTarget, std::span(&copy, 1));
    const edit::DsCopyPlan second =
        edit::DsInstrumentCopyPlan(*archive, kChoiceTarget, std::span(&copy, 1), kSecondWaves);
    const File edited = edit::WithDsInstrumentCopies(file, *archive, kChoiceTarget, std::span(&copy, 1), kSecondWaves);

    XSFLIB_CHECK(first.wave_archive == kFirstWaves && first.added.size() == 1 && first.first_added == 2);
    XSFLIB_CHECK(second.wave_archive == kSecondWaves && second.added.size() == 1 && second.first_added == 1);
    XSFLIB_CHECK(first.found == 0 && second.found == 0 && first.refusal.empty() && second.refusal.empty());
    const std::shared_ptr<const song::DsArchive> after = Load(edited);
    const sdat::Instrument pasted = edit::DsBankModelOf(*after, kChoiceTarget).instruments.at(1);
    XSFLIB_CHECK(pasted.region.wave_archive == 1 && pasted.region.wave == 1);
    XSFLIB_CHECK(song::DsWaveCount(*after, kSecondWaves) == 2 &&
                 WaveBytesOf(*after, kSecondWaves, 1) == WaveBytesOf(*archive, kSourceWaves, 1));
    const uint32_t first_file = archive->archive.wave_archives[kFirstWaves]->file_id;
    XSFLIB_CHECK(std::ranges::equal(after->archive.File(first_file), archive->archive.File(first_file)));
    const std::vector<float> played = NoteOf(*after, kChoiceTarget, 1, 60);
    XSFLIB_CHECK(!played.empty() && played == NoteOf(*after, kChoiceSource, 0, 60));
}

// A wave that a wave archive of the bank contains with the same bytes isn't copied. The chosen wave archive comes
// first, and a second paste adds no wave.
void TestSameBytes()
{
    const File file = hokuto::format::ImportDsArchive(MakeChoiceArchive());
    const std::shared_ptr<const song::DsArchive> archive = Load(file);
    const edit::DsInstrumentCopy ramp_2{edit::DsInstrumentOf(*archive, kChoiceSource, 1), 1};
    const edit::DsInstrumentCopy ramp_8{edit::DsInstrumentOf(*archive, kChoiceSource, 0), 1};
    const std::pair<uint32_t, uint32_t> ramp_2_key(kSourceWaves, 0);
    const std::pair<uint32_t, uint32_t> ramp_8_key(kSourceWaves, 1);

    const edit::DsCopyPlan in_first = edit::DsInstrumentCopyPlan(*archive, kChoiceTarget, std::span(&ramp_2, 1));
    const edit::DsCopyPlan in_second =
        edit::DsInstrumentCopyPlan(*archive, kChoiceTarget, std::span(&ramp_2, 1), kSecondWaves);
    const File edited =
        edit::WithDsInstrumentCopies(file, *archive, kChoiceTarget, std::span(&ramp_8, 1), kSecondWaves);
    const std::shared_ptr<const song::DsArchive> after = Load(edited);
    const edit::DsInstrumentCopy again{ramp_8.instrument, 2};
    const edit::DsCopyPlan second_paste = edit::DsInstrumentCopyPlan(*after, kChoiceTarget, std::span(&again, 1));

    XSFLIB_CHECK(in_first.added.empty() && in_first.found == 1 && in_second.added.empty() && in_second.found == 1);
    XSFLIB_CHECK(in_first.places.at(ramp_2_key).slot == 0 && in_first.places.at(ramp_2_key).wave == 1);
    XSFLIB_CHECK(in_second.places.at(ramp_2_key).slot == 1 && in_second.places.at(ramp_2_key).wave == 0);
    XSFLIB_CHECK(second_paste.added.empty() && second_paste.found == 1);
    XSFLIB_CHECK(second_paste.places.at(ramp_8_key).slot == 1 && second_paste.places.at(ramp_8_key).wave == 1);
}

// Two copies whose waves have the same bytes, and that no wave archive of the bank contains, add the wave once.
void TestSameNewBytes()
{
    const File file = hokuto::format::ImportDsArchive(MakeChoiceArchive());
    const std::shared_ptr<const song::DsArchive> archive = Load(file);
    const edit::DsCopiedInstrument ramp_8 = edit::DsInstrumentOf(*archive, kChoiceSource, 0);
    edit::DsCopiedInstrument other = ramp_8;
    other.instrument.region.wave = 5;
    other.waves = {{{kSourceWaves, 5}, ramp_8.waves.at({kSourceWaves, 1})}};
    const std::vector<edit::DsInstrumentCopy> copies = {{ramp_8, 1}, {other, 2}};

    const edit::DsCopyPlan plan = edit::DsInstrumentCopyPlan(*archive, kChoiceTarget, copies);
    const File edited = edit::WithDsInstrumentCopies(file, *archive, kChoiceTarget, copies);

    XSFLIB_CHECK(plan.added.size() == 1 && plan.first_added == 2);
    XSFLIB_CHECK(plan.places.at({kSourceWaves, 1}).wave == 2 && plan.places.at({kSourceWaves, 5}).wave == 2);
    const std::shared_ptr<const song::DsArchive> after = Load(edited);
    const sdat::Bank bank = edit::DsBankModelOf(*after, kChoiceTarget);
    SEQLIB_REQUIRE(bank.instruments.size() == 3);
    XSFLIB_CHECK(song::DsWaveCount(*after, kFirstWaves) == 3);
    XSFLIB_CHECK(bank.instruments[1].region.wave == 2 && bank.instruments[2].region.wave == 2);
}

// The refusals for the chosen wave archive: one that no slot names, one in another layout, and a full one.
void TestChoiceRefusals()
{
    const File file = hokuto::format::ImportDsArchive(MakeChoiceArchive());
    const std::shared_ptr<const song::DsArchive> archive = Load(file);
    const edit::DsInstrumentCopy copy{edit::DsInstrumentOf(*archive, kChoiceSource, 0), 1};
    const File odd = hokuto::format::ImportDsArchive(MakeChoiceArchive(SecondWaves::kOddLayout));
    const std::shared_ptr<const song::DsArchive> odd_archive = Load(odd);
    const File full = hokuto::format::ImportDsArchive(MakeChoiceArchive(SecondWaves::kFull));
    const std::shared_ptr<const song::DsArchive> full_archive = Load(full);

    const std::string outside = ErrorOf<std::invalid_argument>(
        [&] { edit::DsInstrumentCopyPlan(*archive, kChoiceTarget, std::span(&copy, 1), kSourceWaves); });
    const std::string layout = ErrorOf<std::invalid_argument>(
        [&] { edit::WithDsInstrumentCopies(odd, *odd_archive, kChoiceTarget, std::span(&copy, 1), kSecondWaves); });
    const edit::DsCopyPlan full_plan =
        edit::DsInstrumentCopyPlan(*full_archive, kChoiceTarget, std::span(&copy, 1), kSecondWaves);

    SEQLIB_CHECK_EQ(outside, "No slot of the bank names WAVES_SOURCE. Choose it under Wave Archives… first.");
    SEQLIB_CHECK_EQ(layout, "WAVES_SECOND doesn't use the standard layout. Hokuto can't change the size of its waves.");
    SEQLIB_CHECK_EQ(edit::DsInstrumentCopyPlan(*odd_archive, kChoiceTarget, std::span(&copy, 1), kSecondWaves).refusal,
                    layout);
    const File into_first =
        edit::WithDsInstrumentCopies(odd, *odd_archive, kChoiceTarget, std::span(&copy, 1), kFirstWaves);
    XSFLIB_CHECK(song::DsWaveCount(*Load(into_first), kFirstWaves) == 3);
    SEQLIB_CHECK_EQ(full_plan.refusal,
                    "Too many waves. WAVES_SECOND would have more than 65,536, the most that a region can refer to.");
    SEQLIB_CHECK_EQ(
        ErrorOf<std::invalid_argument>(
            [&]
            { edit::WithDsInstrumentCopies(full, *full_archive, kChoiceTarget, std::span(&copy, 1), kSecondWaves); }),
        full_plan.refusal);
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("ds_instrument_copies",
                                    []
                                    {
                                        TestCopy();
                                        TestSeveralCopies();
                                        TestChangedWaveAndRefusals();
                                        TestChosenWaveArchive();
                                        TestSameBytes();
                                        TestSameNewBytes();
                                        TestChoiceRefusals();
                                    });
}
