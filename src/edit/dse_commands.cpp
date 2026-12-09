// SPDX-License-Identifier: MIT

#include "edit/dse_commands.h"

#include <cstdint>

#include "ntdlib/commands/sequence.h"
#include "ntdlib/dse/formats.h"

namespace hokuto::edit
{

using ntdlib::commands::Command;
using ntdlib::commands::Kind;

namespace
{

constexpr uint16_t kBank = ntdlib::dse::kBank;
constexpr uint16_t kBankHigh = ntdlib::dse::kBankHigh;
constexpr uint16_t kBankLow = ntdlib::dse::kBankLow;

} // namespace

bool SelectsDseBank(const Command& command)
{
    return command.kind == Kind::kOther && ntdlib::dse::SelectsBank(command.encoding.opcode);
}

uint16_t DseBankAfter(uint16_t id, const Command& command)
{
    if (command.kind != Kind::kOther)
    {
        return id;
    }

    const uint16_t opcode = command.encoding.opcode;
    if (opcode == kBank && command.bytes.size() == 2)
    {
        return static_cast<uint16_t>(command.bytes[0] << 8 | command.bytes[1]);
    }
    if (opcode == kBankHigh && command.bytes.size() == 1)
    {
        return static_cast<uint16_t>(command.bytes[0] << 8 | (id & 0xFF));
    }
    if (opcode == kBankLow && command.bytes.size() == 1)
    {
        return static_cast<uint16_t>((id & 0xFF00) | command.bytes[0]);
    }

    return id;
}

Command DseBankSelect(uint16_t id)
{
    Command select;
    select.kind = Kind::kOther;
    select.encoding.opcode = kBank;
    select.bytes = {static_cast<uint8_t>(id >> 8), static_cast<uint8_t>(id)};

    return select;
}

} // namespace hokuto::edit
