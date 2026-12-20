// SPDX-License-Identifier: MIT

// Tests the Replace window's rows of a MIDI file's programs on the DS, without a window (replace_ds_views.h), on the
// archive of ds_instrument_copies_fixtures.h. A row's menu lists the programs of the sound's bank, then the instruments
// of the other banks under each bank's name. A row that takes another bank's instrument gets a copy of it at a free
// program of the sound's bank (edit::WithDsInstrumentCopies), and the file's program plays that program. Two rows that
// take one instrument share one copy. A copy takes no program that another row or a drum note plays. A row that takes
// the sound's bank again drops its copy. The import of a new sound makes the same copies in the bank that the new sound
// plays (ReplaceFlow::DsImportEdit). Where the new waves of copies or of dropped files can go into two or more wave
// archives of the bank, a menu chooses one: in the MIDI window, the Paste Instrument window and the window of dropped
// files.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "ntdlib/sdat/formats.h"
#include "seqlib/midi/builder.h"
#include "xsflib/testing/check.h"

#include "app/replace_common.h"
#include "app/replace_ds_views.h"
#include "app/replace_flow.h"
#include "app/replace_view.h"
#include "ds_instrument_copies_fixtures.h"
#include "edit/ds_banks.h"
#include "edit/midi_imports.h"

using hokuto::app::OtherInstrument;
using hokuto::app::ReplaceSource;
using hokuto::app::ReplaceView;
using hokuto::format::File;

namespace
{

namespace app = hokuto::app;
namespace edit = hokuto::edit;
namespace midi = seqlib::midi;

// A MIDI file whose channel 0 plays program 0 and whose channel 1 plays program `second`.
std::vector<uint8_t> TwoPrograms(uint8_t second)
{
    midi::FileBuilder file(48);
    midi::TrackBuilder& track = file.AddTrack();
    track.Program(0, 0, 0);
    track.NoteOn(0, 0, 60, 100);
    track.NoteOff(24, 0, 60);
    track.Program(0, 1, second);
    track.NoteOn(24, 1, 64, 100);
    track.NoteOff(48, 1, 64);

    return file.Encode();
}

// The source of Replace… of the archive's sound with `midi`, as the program makes it, with the pairings of the
// sound's bank proposed.
ReplaceSource SourceOf(const File& file, std::vector<uint8_t> midi)
{
    ReplaceSource source;
    source.file = std::make_shared<const File>(file);
    source.played = hokuto::song::Played(Load(file));
    source.file_name = "two.mid";
    source.midi_drums = edit::DrumNotesOf(midi);
    source.midi = std::move(midi);
    app::ProposeDsMidiMap(source, kTarget);

    return source;
}

// The view after the choices of `view`'s rows, as a kChange of the window makes it.
ReplaceView Changed(ReplaceSource& source, const ReplaceView& view)
{
    app::TakeMidiChoices(source, view);
    const std::vector<uint8_t> bytes = app::ReadDsMidi(source);

    return app::MakeDsSequenceReplaceView(source, bytes);
}

bool Warns(const ReplaceView& view, const std::string& warning)
{
    return std::ranges::find(view.warnings, warning) != view.warnings.end();
}

void TestMenuAndCopy()
{
    const File file = hokuto::format::ImportDsArchive(MakeArchive());
    ReplaceSource source = SourceOf(file, TwoPrograms(1));
    ReplaceView view = app::MakeDsSequenceReplaceView(source, app::ReadDsMidi(source));

    // The menu: the sound's bank first, then the other bank.
    SEQLIB_REQUIRE(view.instrument_menu && view.ds_bank == kTarget && view.programs.size() == 2);
    const app::InstrumentMenu& menu = *view.instrument_menu;
    XSFLIB_CHECK(menu.items == std::vector<std::string>({"Program 0", "Program 0", "Program 1", "Program 2"}));
    SEQLIB_REQUIRE(menu.sections.size() == 2);
    XSFLIB_CHECK(menu.sections[0].first == 0 && menu.sections[0].heading == "BANK_TARGET");
    XSFLIB_CHECK(menu.sections[1].first == 1 && menu.sections[1].heading == "BANK_SOURCE");
    XSFLIB_CHECK(menu.places == std::vector<OtherInstrument>({{kTarget, 0}, {kSource, 0}, {kSource, 1}, {kSource, 2}}));
    XSFLIB_CHECK(!app::replace_common::Holds(view.programs[1]) && !view.programs[1].copy);

    // Row 1 takes the key split of the other bank. The copy goes to program 1, the first free one.
    view.programs[1].copy = OtherInstrument{kSource, 0};
    view = Changed(source, view);
    SEQLIB_REQUIRE(source.ds_copies.size() == 1);
    XSFLIB_CHECK(source.ds_copies[0].to == 1 && source.ds_copies[0].instrument.name == "program 0 of BANK_SOURCE");
    XSFLIB_CHECK(source.midi_programs.at(edit::Program{.slot = 0, .number = 1}) == 1);
    XSFLIB_CHECK(view.programs[1].copy == OtherInstrument({kSource, 0}) &&
                 app::replace_common::Holds(view.programs[1]));
    XSFLIB_CHECK(Warns(view, "Instruments copied into BANK_TARGET: program 0 of BANK_SOURCE to program 1."));
    SEQLIB_REQUIRE(view.result && view.error.empty());
    const std::shared_ptr<const hokuto::song::DsArchive> after = Load(*view.result);
    const ntdlib::sdat::Bank bank = edit::DsBankModelOf(*after, kTarget);
    SEQLIB_REQUIRE(bank.instruments.size() == 2);
    XSFLIB_CHECK(bank.instruments[1].type == ntdlib::sdat::InstrumentType::kKeySplit);
    XSFLIB_CHECK(edit::DsBankModelOf(*after, kSource).instruments.size() == 3);

    // Back to the sound's bank: the copy goes.
    view.programs[1].copy.reset();
    view.programs[1].target = 0;
    view = Changed(source, view);
    XSFLIB_CHECK(source.ds_copies.empty() && source.midi_copies.empty());
    SEQLIB_REQUIRE(view.result);
    XSFLIB_CHECK(edit::DsBankModelOf(*Load(*view.result), kTarget).instruments.size() == 1);
}

void TestSharedCopy()
{
    const File file = hokuto::format::ImportDsArchive(MakeArchive());
    ReplaceSource source = SourceOf(file, TwoPrograms(1));
    ReplaceView view = app::MakeDsSequenceReplaceView(source, app::ReadDsMidi(source));
    SEQLIB_REQUIRE(view.programs.size() == 2);
    view.programs[0].copy = OtherInstrument{kSource, 2};
    view.programs[1].copy = OtherInstrument{kSource, 2};
    view = Changed(source, view);
    SEQLIB_REQUIRE(source.ds_copies.size() == 1);
    XSFLIB_CHECK(source.ds_copies[0].to == 1);
    XSFLIB_CHECK(source.midi_programs.at(edit::Program{.slot = 0, .number = 0}) == 1 &&
                 source.midi_programs.at(edit::Program{.slot = 0, .number = 1}) == 1);
    SEQLIB_REQUIRE(view.result);
    const ntdlib::sdat::Bank bank = edit::DsBankModelOf(*Load(*view.result), kTarget);
    SEQLIB_REQUIRE(bank.instruments.size() == 2);
    XSFLIB_CHECK(bank.instruments[1].type == ntdlib::sdat::InstrumentType::kDrumSet);
}

// A copy takes no free program that another row or a drum note plays. Row 1 plays program 1, which the bank doesn't
// have, and a drum note plays program 2.
void TestCopySkipsPlayedPrograms()
{
    const File file = hokuto::format::ImportDsArchive(MakeArchive());
    ReplaceSource source = SourceOf(file, TwoPrograms(1));
    ReplaceView view = app::MakeDsSequenceReplaceView(source, app::ReadDsMidi(source));
    SEQLIB_REQUIRE(view.programs.size() == 2 && view.programs[1].target == 1);
    view.programs[0].copy = OtherInstrument{kSource, 2};
    app::TakeMidiChoices(source, view);
    source.drum_notes[36] = {.program = 2, .key = 60};

    const std::vector<uint8_t> bytes = app::ReadDsMidi(source);

    SEQLIB_REQUIRE(!bytes.empty() && source.ds_copies.size() == 1);
    XSFLIB_CHECK(source.ds_copies[0].to == 3);
    XSFLIB_CHECK(source.midi_programs.at(edit::Program{.slot = 0, .number = 0}) == 3 &&
                 !source.midi_programs.contains(edit::Program{.slot = 0, .number = 1}));
}

// Reads the MIDI file of `source` into `bytes`, and gives the window of File > Import > Sequence… of it as a new sound
// that plays bank 0.
ReplaceView ImportViewOf(ReplaceSource& source, std::vector<uint8_t>& bytes)
{
    bytes = app::ReadDsMidi(source);
    return app::MakeDsImportView(source, edit::DsNewItem::kSequence, bytes, "SEQ_NEW", {0});
}

// The source of File > Import > Sequence… of the MIDI file into `file`, as a new sound that plays bank 0, with program
// 1 of the file taking the instrument `copy` of another bank.
ReplaceSource ImportSourceWithCopy(const File& file, OtherInstrument copy)
{
    ReplaceSource source = SourceOf(file, TwoPrograms(1));
    source.models = {0};
    std::vector<uint8_t> bytes;
    ReplaceView view = ImportViewOf(source, bytes);
    const bool two = view.programs.size() == 2;
    XSFLIB_CHECK(two);
    if (two)
    {
        view.programs[1].copy = copy;
        app::TakeMidiChoices(source, view);
    }

    return source;
}

// File > Import > Sequence… of the MIDI file as a new sound that plays bank 0.
void TestImport()
{
    const File file = hokuto::format::ImportDsArchive(MakeArchive());
    ReplaceSource source = ImportSourceWithCopy(file, OtherInstrument{kSource, 1});
    std::vector<uint8_t> bytes;
    const ReplaceView view = ImportViewOf(source, bytes);
    XSFLIB_CHECK(view.ready);

    app::ReplaceFlow flow;
    flow.shown.emplace();
    flow.shown->source = source;
    flow.shown->view = view;
    flow.shown->wav = bytes;
    flow.shown->ds_new = edit::DsNewItem::kSequence;
    const File made = flow.DsImportEdit()();
    const std::shared_ptr<const hokuto::song::DsArchive> after = Load(made);
    SEQLIB_REQUIRE(after->archive.sequences.size() == 2 && after->archive.sequences[1]);
    XSFLIB_CHECK(after->archive.sequences[1]->bank == kTarget);
    const ntdlib::sdat::Bank bank = edit::DsBankModelOf(*after, kTarget);
    SEQLIB_REQUIRE(bank.instruments.size() == 2);
    XSFLIB_CHECK(bank.instruments[1].type == ntdlib::sdat::InstrumentType::kPsg);

    // Copies placed in another bank than the new sound's are refused.
    flow.shown->source.midi_bank = kSource;
    const std::function<File()> stale = flow.DsImportEdit();
    XSFLIB_CHECK(xsflib::testing::ErrorOf<std::invalid_argument>(stale) ==
                 "The instruments were copied for another bank. Choose the programs again.");
}

// The source of the Bank Editor's windows on bank 0 of `file`.
ReplaceSource BankSourceOf(const File& file)
{
    ReplaceSource source;
    source.file = std::make_shared<const File>(file);
    source.played = hokuto::song::Played(Load(file));
    source.sound = kChoiceTarget;

    return source;
}

// The Paste Instrument window: the menu shows only when the copy adds a wave to a bank of two wave archives. It opens
// on the kept choice, and its lines follow the chosen wave archive. A refusal of the chosen one greys Paste.
void TestPasteView()
{
    const File file = hokuto::format::ImportDsArchive(MakeChoiceArchive());
    const ReplaceSource source = BankSourceOf(file);
    const hokuto::song::DsArchive& archive = *source.played.Ds();
    const edit::DsInstrumentCopy copy{edit::DsInstrumentOf(archive, kChoiceSource, 0), 1};
    const edit::DsInstrumentCopy found{edit::DsInstrumentOf(archive, kChoiceSource, 1), 1};
    const std::optional<uint32_t> kept = app::NewWaveArchiveOf({{kChoiceTarget, kSecondWaves}}, archive, kChoiceTarget);
    const File odd = hokuto::format::ImportDsArchive(MakeChoiceArchive(SecondWaves::kOddLayout));

    const ReplaceView first = app::MakeDsPasteView(source, copy, kChoiceTarget, std::nullopt);
    const ReplaceView second = app::MakeDsPasteView(source, copy, kChoiceTarget, kept);
    const ReplaceView reused = app::MakeDsPasteView(source, found, kChoiceTarget, std::nullopt);
    const ReplaceView refused = app::MakeDsPasteView(BankSourceOf(odd), copy, kChoiceTarget, kSecondWaves);

    XSFLIB_CHECK(first.title == "Paste Instrument" && first.action == "Paste" && first.heading == "Instrument");
    SEQLIB_CHECK_EQ(first.source, "Program 0 of BANK_SOURCE, as program 1 of BANK_TARGET");
    XSFLIB_CHECK(first.new_wave_names == std::vector<std::string>({"WAVES_FIRST", "WAVES_SECOND"}));
    XSFLIB_CHECK(first.new_wave_heading == "Copied waves" && first.new_wave_archive == 0 && first.result);
    XSFLIB_CHECK(first.warnings == std::vector<std::string>({"The new wave becomes wave 2 of WAVES_FIRST."}));
    XSFLIB_CHECK(kept == kSecondWaves && second.new_wave_archive == 1 && second.result);
    XSFLIB_CHECK(second.warnings == std::vector<std::string>({"The new wave becomes wave 1 of WAVES_SECOND.",
                                                              "1 other bank uses WAVES_SECOND too."}));
    XSFLIB_CHECK(app::ChosenNewWaveArchive(second) == kSecondWaves);
    XSFLIB_CHECK(reused.new_wave_names.empty() && reused.result);
    XSFLIB_CHECK(reused.warnings ==
                 std::vector<std::string>({"1 wave is already in the wave archives of the bank and isn't copied."}));
    XSFLIB_CHECK(!app::AsksForWaveArchive(archive, kChoiceTarget,
                                          edit::DsInstrumentCopyPlan(archive, kChoiceTarget, std::span(&found, 1))));
    XSFLIB_CHECK(!refused.result && refused.new_wave_names.size() == 2);
    SEQLIB_CHECK_EQ(refused.error,
                    "WAVES_SECOND doesn't use the standard layout. Hokuto can't change the size of its waves.");
    XSFLIB_CHECK(!app::NewWaveArchiveOf({{kChoiceTarget, kSourceWaves}}, archive, kChoiceTarget));
}

// The Copied waves menu of a MIDI file's rows: another wave archive takes the copy's new wave, and the source keeps
// the choice for the bank.
void TestMidiMenu()
{
    const File file = hokuto::format::ImportDsArchive(MakeChoiceArchive());
    ReplaceSource source = SourceOf(file, TwoPrograms(1));
    ReplaceView view = app::MakeDsSequenceReplaceView(source, app::ReadDsMidi(source));
    SEQLIB_REQUIRE(view.programs.size() == 2);
    view.programs[1].copy = OtherInstrument{kChoiceSource, 0};
    view = Changed(source, view);
    XSFLIB_CHECK(view.new_wave_names.size() == 2 && view.new_wave_archive == 0);
    XSFLIB_CHECK(Warns(view, "The new wave becomes wave 2 of WAVES_FIRST."));

    view.new_wave_archive = 1;
    view = Changed(source, view);

    XSFLIB_CHECK(source.wave_archive_choices.at(kChoiceTarget) == kSecondWaves && view.new_wave_archive == 1);
    XSFLIB_CHECK(Warns(view, "The new wave becomes wave 1 of WAVES_SECOND."));
    SEQLIB_REQUIRE(view.result && source.ds_copies.size() == 1);
    const ntdlib::sdat::Bank bank = edit::DsBankModelOf(*Load(*view.result), kChoiceTarget);
    const uint32_t to = source.ds_copies[0].to;
    SEQLIB_REQUIRE(bank.instruments.size() > to);
    XSFLIB_CHECK(bank.instruments[to].region.wave_archive == 1 && bank.instruments[to].region.wave == 1);
}

// File > Import of a MIDI file: a full chosen wave archive greys Import, and the menu stays.
void TestImportRefusal()
{
    const File file = hokuto::format::ImportDsArchive(MakeChoiceArchive(SecondWaves::kFull));
    ReplaceSource source = ImportSourceWithCopy(file, OtherInstrument{kChoiceSource, 0});
    source.wave_archive_choices[kChoiceTarget] = kSecondWaves;
    std::vector<uint8_t> bytes;
    const ReplaceView view = ImportViewOf(source, bytes);

    XSFLIB_CHECK(!view.ready && view.new_wave_names.size() == 2 && view.new_wave_archive == 1);
    SEQLIB_CHECK_EQ(view.error,
                    "Too many waves. WAVES_SECOND would have more than 65,536, the most that a region can refer to.");
}

// The window of dropped files: a drop into the second wave archive of a bank, the menu only with two wave archives,
// the default that a paste's choice sets, the lines, and the grey action for a full wave archive.
void TestDropView()
{
    const File file = hokuto::format::ImportDsArchive(MakeChoiceArchive());
    const ReplaceSource source = BankSourceOf(file);
    const hokuto::song::DsArchive& archive = *source.played.Ds();
    const std::vector<std::vector<uint8_t>> waves = {WaveBytesOf(archive, kSourceWaves, 1)};
    const std::vector<std::string> names = {"kick.swav"};
    const std::optional<uint32_t> kept = app::NewWaveArchiveOf({{kChoiceTarget, kSecondWaves}}, archive, kChoiceTarget);
    const File full = hokuto::format::ImportDsArchive(MakeChoiceArchive(SecondWaves::kFull));

    const ReplaceView first = app::MakeDsWaveDropView(source, kChoiceTarget, names, std::nullopt, waves, std::nullopt);
    const ReplaceView second = app::MakeDsWaveDropView(source, kChoiceTarget, names, std::nullopt, waves, kept);
    const ReplaceView region =
        app::MakeDsWaveDropView(source, kChoiceTarget, names, std::pair<uint32_t, std::size_t>(0, 0), waves, kept);
    ReplaceSource other = source;
    other.sound = kChoiceOther;
    const ReplaceView one = app::MakeDsWaveDropView(other, kChoiceOther, names, std::nullopt, waves, std::nullopt);
    const ReplaceView refused =
        app::MakeDsWaveDropView(BankSourceOf(full), kChoiceTarget, names, std::nullopt, waves, kSecondWaves);
    const app::DsWaveDrop made = app::DsWaveDropOf(file, archive, kChoiceTarget, std::nullopt, waves, kSecondWaves);

    XSFLIB_CHECK(first.title == "Add Instrument" && first.action == "Add" && first.heading == "File");
    SEQLIB_CHECK_EQ(first.source, "kick.swav, as program 1 of BANK_TARGET");
    XSFLIB_CHECK(first.new_wave_heading == "Wave archive" && first.new_wave_names.size() == 2);
    XSFLIB_CHECK(first.new_wave_archive == 0 && first.result);
    XSFLIB_CHECK(first.warnings == std::vector<std::string>({"The new wave becomes wave 2 of WAVES_FIRST."}));
    XSFLIB_CHECK(second.new_wave_archive == 1 &&
                 second.warnings == std::vector<std::string>({"The new wave becomes wave 1 of WAVES_SECOND.",
                                                              "1 other bank uses WAVES_SECOND too."}));
    XSFLIB_CHECK(region.title == "Change Wave" && region.action == "Change");
    SEQLIB_CHECK_EQ(region.source, "kick.swav, as the wave of program 0 of BANK_TARGET");
    XSFLIB_CHECK(one.new_wave_names.empty() && one.result);
    XSFLIB_CHECK(!refused.result && refused.new_wave_names.size() == 2 && refused.new_wave_archive == 1);
    SEQLIB_CHECK_EQ(refused.error,
                    "Too many waves. WAVES_SECOND would have more than 65,536, the most that a region can refer to.");
    const std::shared_ptr<const hokuto::song::DsArchive> after = Load(made.file);
    const ntdlib::sdat::Bank bank = edit::DsBankModelOf(*after, kChoiceTarget);
    SEQLIB_REQUIRE(bank.instruments.size() == 2);
    XSFLIB_CHECK(bank.instruments[1].region.wave_archive == 1 && bank.instruments[1].region.wave == 1);
    XSFLIB_CHECK(made.dropped.name == "Add Instrument" && made.dropped.programs == std::vector<uint32_t>({1}));
    XSFLIB_CHECK(WaveBytesOf(*after, kSecondWaves, 1) == waves.front());
    const uint32_t first_file = archive.archive.wave_archives[kFirstWaves]->file_id;
    XSFLIB_CHECK(std::ranges::equal(after->archive.File(first_file), archive.archive.File(first_file)));
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("replace_ds_copies",
                                    []
                                    {
                                        TestMenuAndCopy();
                                        TestSharedCopy();
                                        TestCopySkipsPlayedPrograms();
                                        TestImport();
                                        TestPasteView();
                                        TestMidiMenu();
                                        TestImportRefusal();
                                        TestDropView();
                                    });
}
