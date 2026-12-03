// SPDX-License-Identifier: MIT

// The places of the sounds of a DS file, for the tests of the edits of DS sequences.

#pragma once

#include <optional>
#include <vector>

#include "edit/replace.h"
#include "format/archive.h"
#include "format/file.h"

namespace hokuto::testing
{

// Where each sound of `file`, a DS file, plays: the sound's sequence in the archive that the file builds. The program
// finds the places the same way.
inline std::vector<std::optional<edit::SoundPlace>> DsPlacesOf(const format::File& file)
{
    return edit::DsSoundPlaces(format::DsSoundSequences(file, format::ExportArchive(file)));
}

} // namespace hokuto::testing
