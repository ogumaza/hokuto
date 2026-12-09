// SPDX-License-Identifier: MIT

// The encodings of a file's sequences for ntdlib's joins of an archive of the 3DS, the Wii U, the Switch or the Wii
// (sar::EncodedSequence). Each join of an archive encodes every sequence that its pieces name, and a large archive
// contains thousands. The versions of a file share the sequences that their edits leave alone (format::Shared). A memo
// for the whole program keeps each sequence's encoding for as long as a version keeps the sequence, and the joins of
// every version take it from there. An edit of a bank or a wave then encodes no sequence at all.

#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "ntdlib/commands/sequence.h"
#include "ntdlib/sar/layout.h"

#include "format/file.h"

namespace hokuto::format
{

// The encodings of a file's sequences, in the order of File::sequences.
struct SequenceEncodings
{
    std::vector<std::shared_ptr<const ntdlib::sar::EncodedSequence>> kept; // the encodings, for as long as a join runs
    std::vector<const ntdlib::sar::EncodedSequence*> joined;               // the same, as the joins take them
};

// The encodings of the sequences of `file`, from the memo. The memo encodes each sequence that it doesn't contain yet.
// Nothing for an archive of another console, and nothing when a sequence can't be encoded: a join of the sequences then
// gives ntdlib's message. Safe to call from several threads at once.
std::optional<SequenceEncodings> EncodingsOf(const File& file);

// The sequences of a file as ntdlib's joins take them: the memo's encodings (EncodingsOf), or else copies of the
// sequences.
struct SequencesToJoin
{
    std::optional<SequenceEncodings> encodings;
    std::vector<ntdlib::commands::Sequence> copies; // empty when there are encodings
};

SequencesToJoin ToJoin(const File& file);

// The result of `use` called with `sequences`: the encodings as sar::EncodedSequences, or else the copies as a span.
template <typename Use>
auto WithSequences(const SequencesToJoin& sequences, Use use)
{
    if (sequences.encodings)
    {
        return use(ntdlib::sar::EncodedSequences(sequences.encodings->joined));
    }

    return use(std::span<const ntdlib::commands::Sequence>(sequences.copies));
}

// The number of encodings in the memo for the sequences that a version still keeps. For the tests.
std::size_t EncodingsHeld();

} // namespace hokuto::format
