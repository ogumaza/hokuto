// SPDX-License-Identifier: MIT

// What the tests of the conversions and the edits share to play a file: the archive that a file of the 3DS, the Wii U
// or the Switch exports, opened, and the dry render of a sound of any archive, ROM or set.

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>

#include "ntdlib/sar/formats.h"

#include "format/archive.h"
#include "format/file.h"
#include "song/archive.h"
#include "song/dry_render.h"
#include "song/sequence.h"

namespace hokuto::testing
{

// The archive that `file`, a file of the 3DS, the Wii U or the Switch, exports, opened with its group files.
inline std::shared_ptr<const ntdlib::sar::SoundArchive> ArchiveOf(const format::File& file)
{
    return song::LoadArchive(format::ExportArchive(file), "test", format::ExportGroupFiles(file));
}

// The dry render of sequence sound `sound` of `archive` for `seconds`, in strict mixing.
template <class Archive>
song::DryRender DryRenderOf(const std::shared_ptr<const Archive>& archive, double seconds, uint32_t sound = 0)
{
    const std::atomic<bool> cancel = false;
    const auto sequence = std::make_shared<const song::Sequence>(song::ReadSequence(*archive, sound));

    return song::DryOf(archive, sequence).render(seconds, cancel);
}

} // namespace hokuto::testing
