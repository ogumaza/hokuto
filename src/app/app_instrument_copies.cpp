// SPDX-License-Identifier: MIT

// The Bank Editor's Edit > Copy and Paste of an instrument, and the drop of a bank's instrument from the browser on the
// list of programs, on the DS, the 3DS, the Wii U, the Switch and the Wii.

#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "app/app.h"
#include "app/app_internal.h"
#include "app/replace_ds_views.h"
#include "app/replace_view.h"
#include "edit/banks.h"
#include "edit/ds_banks.h"
#include "format/kinds.h"
#include "song/items.h"

namespace hokuto::app
{

bool App::PastesInstrument() const
{
    return bank_editor_ && bank_state_.focused && (ds_bank_view_ || bank_view_) && !EditorsWait();
}

std::optional<CopiedInstrument> App::InstrumentAt(uint32_t bank, uint32_t program)
{
    // On the DS, a copy keeps the instrument's waves. DsInstrumentOf's refusals name the instrument.
    CopiedInstrument copied{.program = program};
    if (played_.Ds())
    {
        try
        {
            copied.ds = edit::DsInstrumentOf(*played_.Ds(), bank, program);
            copied.name = copied.ds->name;
            return copied;
        }
        catch (const std::exception& error)
        {
            ShowMessage(error.what());
            return std::nullopt;
        }
    }

    try
    {
        // On the later consoles, a copy keeps the bank. The bank names its waves in the archive.
        ntdlib::sar::BankFile model;
        if (played_.Wii())
        {
            copied.name = played_.Wii()->Banks().at(bank).name;
            model = edit::BankModelOf(*played_.Wii(), bank);
        }
        else if (played_.Sar())
        {
            copied.name = played_.Sar()->Banks().at(bank).name;
            const std::span<const uint8_t> file =
                song::ItemFile(*played_.Sar(), {.kind = song::ItemKind::kBank, .index = bank});
            copied.bank_file.assign(file.begin(), file.end());
            model = ntdlib::sar::BankFile::Read(copied.bank_file);
        }
        else
        {
            return std::nullopt;
        }

        copied.name = "program " + std::to_string(program) + " of " + copied.name;
        if (program >= model.instruments.size() || !model.instruments[program])
        {
            ShowMessage("Can't copy " + copied.name + ". The program has no instrument.");
            return std::nullopt;
        }

        if (played_.Wii())
        {
            copied.wii_bank = std::move(model);
        }
    }
    catch (const std::exception& error)
    {
        ShowMessage(format::CantText("copy the instrument", error.what()));
        return std::nullopt;
    }

    return copied;
}

void App::CopyInstrument()
{
    if (!bank_editor_ || !bank_state_.program)
    {
        return;
    }

    if (std::optional<CopiedInstrument> copied = InstrumentAt(*bank_editor_, *bank_state_.program))
    {
        copied_instrument_ = std::move(copied);
    }
}

void App::PasteInstrument(const CopiedInstrument& copied)
{
    if (!bank_editor_)
    {
        return;
    }

    const uint32_t bank = *bank_editor_;
    const std::string name = "Paste Instrument";
    try
    {
        FollowArchiveVersion();

        // On the DS, the copy and its waves go into the bank at its first free program, and the editor shows the bank
        // of the new version. Where the copy asks which wave archive takes its new waves, the window asks first.
        if (copied.ds)
        {
            const song::DsArchive& archive = *played_.Ds();
            const uint32_t to = edit::FreeDsPrograms(edit::DsBankModelOf(archive, bank), 1).front();
            const edit::DsInstrumentCopy copy{*copied.ds, to};
            const std::optional<uint32_t> wave_archive = NewWaveArchiveOf(new_wave_archives_, archive, bank);
            if (AsksForWaveArchive(archive, bank,
                                   edit::DsInstrumentCopyPlan(archive, bank, std::span(&copy, 1), wave_archive)))
            {
                Replacement replacement{SourceAt(history_->Current(), played_.Ds(), bank, copy.instrument.name),
                                        {},
                                        std::nullopt,
                                        std::nullopt,
                                        {},
                                        std::nullopt,
                                        {}};
                replacement.ds_paste = copy;
                replacement.view = MakeDsPasteView(replacement.source, copy, bank, wave_archive);
                replace_.shown = std::move(replacement);
                return;
            }

            format::File file =
                edit::WithDsInstrumentCopies(*Document(), archive, bank, std::span(&copy, 1), wave_archive);
            DoDsBankDrop({.name = name, .programs = {to}}, std::move(file));
            return;
        }

        if (!bank_view_)
        {
            return;
        }

        // On the later consoles, a thread lays the bank out, and the editor shows the new model meanwhile. The 3DS,
        // the Wii U and the Switch copy the instrument's bytes (edit::BankWithInstrumentCopy). The Wii copies it in the
        // bank's model, and the waves of another file's wave data come into the bank's.
        const std::optional<uint32_t> to = FreeProgram(bank_view_->model, 0);
        if (!to)
        {
            throw std::invalid_argument("The bank has no free program left.");
        }
        const std::string details = bank_view_->name + ", program " + std::to_string(*to) + " (" + copied.name + ")";
        if (copied.wii_bank)
        {
            StartBankEdit(name, details,
                          edit::WithInstrumentOf(bank_view_->model, *copied.wii_bank, copied.program, *to));
        }
        else if (!copied.bank_file.empty() && played_.Sar())
        {
            ntdlib::sar::BankFile shown = edit::WithInstrumentOf(
                bank_view_->model, ntdlib::sar::BankFile::Read(copied.bank_file), copied.program, *to);
            const auto make = [bank, from = copied.bank_file, program = copied.program, to = *to](
                                  const format::File& file, const song::Played& played)
            {
                return edit::WithBankFile(file, *played.Sar(), bank,
                                          edit::BankWithInstrumentCopy(*played.Sar(), bank, from, program, to));
            };
            StartBankEdit(name, details, std::move(shown), make);
        }
        else
        {
            return;
        }
        bank_state_.program = *to;
        bank_state_.region.reset();
        bank_state_.held.reset();
        bank_state_.reveal = true;
    }
    catch (const std::exception& error)
    {
        ShowMessage(format::CantText("paste the instrument", error.what()));
    }
}

void App::FinishDsPaste()
{
    KeepNewWaveArchive(replace_.shown->view);
    const uint32_t to = replace_.shown->ds_paste->to;
    format::File result = std::move(*replace_.shown->view.result);
    replace_.shown.reset();
    DoDsBankDrop({.name = "Paste Instrument", .programs = {to}}, std::move(result));
}

void App::KeepNewWaveArchive(const ReplaceView& view)
{
    if (const std::optional<uint32_t> wave_archive = ChosenNewWaveArchive(view); wave_archive && view.ds_bank)
    {
        new_wave_archives_[*view.ds_bank] = *wave_archive;
    }
}

void App::DropInstrumentOnBank(const BrowserPlace& place)
{
    const std::optional<ListedPlace> entry = ListedAt(place);
    if (!bank_editor_ || place.group != static_cast<int>(kBanksGroup) || !entry || !entry->child)
    {
        return;
    }

    if (const std::optional<CopiedInstrument> copied = InstrumentAt(entry->number, *entry->child))
    {
        PasteInstrument(*copied);
    }
}

} // namespace hokuto::app
