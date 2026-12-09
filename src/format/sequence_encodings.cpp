// SPDX-License-Identifier: MIT

#include "format/sequence_encodings.h"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <variant>
#include <vector>

#include "ntdlib/commands/sequence.h"
#include "ntdlib/rsar/layout.h"
#include "ntdlib/sar/layout.h"
#include "ntdlib/sound_build.h"

#include "format/archive.h"
#include "format/engines.h"
#include "format/file.h"

namespace hokuto::format
{
namespace
{

namespace sar = ntdlib::sar;

// The rules that encode an archive's sequences: a flavor of the 3DS, the Wii U or the Switch, or a build of the Wii's
// NW4R SND.
using Rules = std::variant<sar::Flavor, ntdlib::SndBuild>;

// An encoding in the memo, and the rules that made it.
struct Held
{
    Rules rules;
    std::shared_ptr<const sar::EncodedSequence> encoded;
};

// A sequence's owner. An owner in a key can't stand for another sequence, even once its sequence has gone.
using Owner = std::weak_ptr<const ntdlib::commands::Sequence>;

struct Memo
{
    std::mutex mutex;
    std::map<Owner, std::vector<Held>, std::owner_less<Owner>> held;
};

// The memo of the whole program. It lives until the program ends, and is never destroyed.
Memo& TheMemo()
{
    static Memo& memo = *new Memo;

    return memo;
}

// Drops the encodings of the sequences that no version keeps. The memo's mutex is locked.
void DropGone(Memo& memo)
{
    const auto gone = [](const auto& entry)
    {
        return entry.first.expired();
    };
    std::erase_if(memo.held, gone);
}

// The rules of the archive of `native`, or nothing for an archive that ntdlib's sar and rsar layouts don't join.
std::optional<Rules> RulesOf(const NativeArchive& native)
{
    if (native.engine == Engine::kWii)
    {
        return BuildOfWiiArchive(native);
    }

    const std::optional<sar::Flavor> flavor = FlavorOf(native.engine);
    if (!flavor || native.driver)
    {
        return std::nullopt;
    }

    return *flavor;
}

// The encoding of `held`'s entries made by `rules`, or none.
std::shared_ptr<const sar::EncodedSequence> Find(const std::vector<Held>& held, const Rules& rules)
{
    const auto found = std::ranges::find(held, rules, &Held::rules);

    return found != held.end() ? found->encoded : nullptr;
}

sar::EncodedSequence Encode(const Rules& rules, const ntdlib::commands::Sequence& sequence)
{
    if (const auto* flavor = std::get_if<sar::Flavor>(&rules))
    {
        return sar::EncodeSequence(*flavor, sequence);
    }

    return ntdlib::rsar::EncodeSequence(std::get<ntdlib::SndBuild>(rules), sequence);
}

// Puts the encodings `made` of `file`'s sequences by `rules` into the memo. Another call can have put one there
// meanwhile. The memo keeps the first, and `encodings` takes that one.
void Keep(Memo& memo, const File& file, const Rules& rules, std::span<const std::size_t> made,
          SequenceEncodings& encodings)
{
    if (made.empty())
    {
        return;
    }

    const std::lock_guard lock(memo.mutex);
    for (const std::size_t i : made)
    {
        std::vector<Held>& held = memo.held[file.sequences[i].Owner()];
        if (std::shared_ptr<const sar::EncodedSequence> first = Find(held, rules))
        {
            encodings.kept[i] = std::move(first);
        }
        else
        {
            held.push_back({rules, encodings.kept[i]});
        }
    }
}

} // namespace

std::optional<SequenceEncodings> EncodingsOf(const File& file)
{
    if (!file.native)
    {
        return std::nullopt;
    }
    const std::optional<Rules> rules = RulesOf(*file.native);
    if (!rules || std::ranges::any_of(file.sequences, [](const auto& sequence) { return !sequence; }))
    {
        return std::nullopt;
    }

    // The encodings in the memo.
    Memo& memo = TheMemo();
    SequenceEncodings encodings;
    encodings.kept.resize(file.sequences.size());
    {
        const std::lock_guard lock(memo.mutex);
        DropGone(memo);
        for (std::size_t i = 0; i < file.sequences.size(); ++i)
        {
            const auto found = memo.held.find(file.sequences[i].Owner());
            if (found != memo.held.end())
            {
                encodings.kept[i] = Find(found->second, *rules);
            }
        }
    }

    // The others, encoded without the lock. A sequence that can't be encoded leaves the joins to the sequences. The
    // encodings made before it still go into the memo.
    std::vector<std::size_t> made;
    try
    {
        for (std::size_t i = 0; i < file.sequences.size(); ++i)
        {
            if (!encodings.kept[i])
            {
                encodings.kept[i] = std::make_shared<const sar::EncodedSequence>(Encode(*rules, *file.sequences[i]));
                made.push_back(i);
            }
        }
    }
    catch (const std::exception&)
    {
        Keep(memo, file, *rules, made, encodings);
        return std::nullopt;
    }
    Keep(memo, file, *rules, made, encodings);

    for (const std::shared_ptr<const sar::EncodedSequence>& encoded : encodings.kept)
    {
        encodings.joined.push_back(encoded.get());
    }

    return encodings;
}

SequencesToJoin ToJoin(const File& file)
{
    SequencesToJoin to_join{.encodings = EncodingsOf(file)};
    if (!to_join.encodings)
    {
        to_join.copies = CopySequences(file);
    }

    return to_join;
}

std::size_t EncodingsHeld()
{
    Memo& memo = TheMemo();
    const std::lock_guard lock(memo.mutex);
    DropGone(memo);
    std::size_t count = 0;
    for (const auto& [owner, held] : memo.held)
    {
        count += held.size();
    }

    return count;
}

} // namespace hokuto::format
