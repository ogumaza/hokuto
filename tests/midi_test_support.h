// SPDX-License-Identifier: MIT

// Helpers that the tests of the songs of MIDI files share. Each test lists a track's commands as tuples whose second
// element is the command's kind.

#pragma once

#include <cstdint>
#include <string>
#include <tuple>
#include <vector>

#include "ntdlib/commands/sequence.h"
#include "ntdlib/commands/units.h"

namespace hokuto::testing
{

// A command of a track at its tick: its kind, its index, its key, its value and its velocity.
using Timed = std::tuple<uint32_t, ntdlib::commands::Kind, uint8_t, uint8_t, int64_t, int64_t>;

// The commands of the track that starts at label `label` of `sequence`, a song laid out without subroutines, at their
// ticks, up to the track's jump or end. A wait moves the tick and yields no command. The jump comes last, at its tick.
inline std::vector<Timed> TrackAt(const ntdlib::commands::Sequence& sequence, const std::string& label)
{
    using ntdlib::commands::Command;
    using ntdlib::commands::Kind;
    using ntdlib::commands::kOne;

    std::vector<Timed> commands;
    uint32_t item = 0;
    for (const auto& known : sequence.labels)
    {
        if (known.name == label)
        {
            item = known.item;
        }
    }

    uint32_t tick = 0;
    for (; item < sequence.items.size(); ++item)
    {
        const Command& command = sequence.items[item];
        if (command.kind == Kind::kWait)
        {
            tick += static_cast<uint32_t>(command.value.value / kOne);
            continue;
        }

        commands.emplace_back(tick, command.kind, command.index, command.key, command.value.value, command.velocity);
        if (command.kind == Kind::kJump || command.kind == Kind::kEnd)
        {
            break;
        }
    }

    return commands;
}

// The commands of `commands` of kind `kind`.
template <typename Timed>
std::vector<Timed> OfKind(const std::vector<Timed>& commands, ntdlib::commands::Kind kind)
{
    std::vector<Timed> found;
    for (const Timed& command : commands)
    {
        if (std::get<1>(command) == kind)
        {
            found.push_back(command);
        }
    }

    return found;
}

} // namespace hokuto::testing
