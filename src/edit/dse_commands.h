// SPDX-License-Identifier: MIT

// The commands by which a DSE track selects a bank. A track selects a bank by its id: the whole id, its high byte or
// its low byte. The common form has no kinds for these commands.

#pragma once

#include <cstdint>

#include "ntdlib/commands/sequence.h"

namespace hokuto::edit
{

// Whether `command`, a DSE command, selects a bank, or a part of its id (DseBankAfter).
bool SelectsDseBank(const ntdlib::commands::Command& command);

// The bank id after `command`, a DSE command, where the channel's id was `id`. A command that selects no bank leaves
// the id as it is.
uint16_t DseBankAfter(uint16_t id, const ntdlib::commands::Command& command);

// The DSE command that selects the bank with id `id`.
ntdlib::commands::Command DseBankSelect(uint16_t id);

} // namespace hokuto::edit
