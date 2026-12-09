// SPDX-License-Identifier: MIT

// Tests the memo of the encodings of a file's sequences (src/format/sequence_encodings.h). The versions of a file share
// the encoding of each sequence that they share. A sequence edit encodes that sequence alone again. Through edits,
// undo, redo and a conversion to another console, the joins with the encodings give the bytes that the joins with the
// sequences give. The memo drops the encodings of the sequences that no version keeps, and two threads that export at
// once get the same bytes. A file with a sequence that can't be encoded, and an archive of the DS, export what the
// joins with the sequences give. The archives are the Switch archive of the format's tests (format_testing.h), and a
// Wii archive with two sequence files and a file with wave data.

#include "format/sequence_encodings.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "ntdlib/rsar/layout.h"
#include "ntdlib/rsar/sequence_file.h"
#include "ntdlib/sdat/cut.h"
#include "ntdlib/testing/rsar_tools.h"
#include "ntdlib/testing/sdat_files.h"

#include "edit/files.h"
#include "edit/history.h"
#include "edit/other_console.h"
#include "format_testing.h"

namespace
{

namespace edit = hokuto::edit;
namespace rsar_tools = ntdlib::testing::rsar_tools;
using format::SequenceEncodings;

// A Wii archive: two sequence files, and a file with wave data. A group contains the three files.
std::vector<uint8_t> WiiArchive()
{
    const auto sequence = [](const std::vector<uint8_t>& bytecode, const std::string& label)
    {
        ntdlib::rsar::SequenceFile file;
        file.data = bytecode;
        file.labels.push_back({label, 0});

        return file.Write();
    };
    const std::vector<rsar_tools::File> files = {
        {sequence({0xC1, 0x64, 0x3C, 0x64, 0x30, 0x80, 0x30, 0xFF}, "SEQ_A")},
        {sequence({0xC1, 0x50, 0xFF}, "SEQ_B")},
        {std::vector<uint8_t>(0x40, 0x11), std::vector<uint8_t>(0x20, 0x22)},
    };

    return rsar_tools::MakeArchive(0x0104, files, {{"SEQ_A", 0, 0}, {"SEQ_B", 1, 0}}, {{0, 1, 2}});
}

// The memo's encodings of `file`. The tests' archives all have them.
SequenceEncodings Held(const File& file)
{
    std::optional<SequenceEncodings> encodings = format::EncodingsOf(file);
    XSFLIB_CHECK(encodings && encodings->kept.size() == file.sequences.size());

    return encodings ? *encodings : SequenceEncodings{};
}

// Whether the joins of the pieces of `file`, in the archive and in each group file, give the same bytes with the memo's
// encodings as with the sequences.
bool JoinsAlike(const File& file)
{
    const NativeArchive& native = *file.native;
    const SequenceEncodings encodings = Held(file);
    const std::vector<Sequence> sequences = format::CopySequences(file);
    const auto alike = [&](std::span<const ntdlib::sar::Piece> pieces, std::span<const ntdlib::sar::Field> fields)
    {
        if (native.engine == Engine::kWii)
        {
            const ntdlib::SndBuild build = format::BuildOfWiiArchive(native);
            return ntdlib::rsar::Join(build, encodings.joined, pieces, fields) ==
                   ntdlib::rsar::Join(build, sequences, pieces, fields);
        }

        return ntdlib::sar::Join(format::FlavorOf(native), encodings.joined, pieces, fields) ==
               ntdlib::sar::Join(format::FlavorOf(native), sequences, pieces, fields);
    };

    bool all = alike(*native.pieces, native.fields);
    for (const NativeGroupFile& group_file : native.group_files)
    {
        all = all && alike(*group_file.pieces, group_file.fields);
    }

    return all;
}

// Whether each sequence of `a` has the encoding of the same sequence of `b`, or only `changed` differs.
bool SameEncodings(const SequenceEncodings& a, const SequenceEncodings& b, std::optional<std::size_t> changed = {})
{
    if (a.kept.size() != b.kept.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < a.kept.size(); ++i)
    {
        if ((a.kept[i] == b.kept[i]) == (changed == i))
        {
            return false;
        }
    }

    return true;
}

edit::Action ActionOf(const File& file)
{
    return {.name = "Edit",
            .details = "",
            .time = std::chrono::system_clock::now(),
            .file = std::make_shared<const File>(file)};
}

// A file edit shares the encodings, and a sequence edit encodes its sequence alone again. Undo and redo bring the
// versions back with their encodings.
void TestEdits(const File& file, uint32_t file_id, std::span<const uint8_t> bytes,
               std::optional<std::span<const uint8_t>> wave_data)
{
    XSFLIB_CHECK(file.sequences.size() == 2);
    if (file.sequences.size() != 2)
    {
        return;
    }
    const SequenceEncodings before = Held(file);
    XSFLIB_CHECK(JoinsAlike(file));

    const File replaced = edit::ReplaceFile(file, file_id, bytes, wave_data);
    XSFLIB_CHECK(SameEncodings(before, Held(replaced)) && JoinsAlike(replaced));
    XSFLIB_CHECK(format::ExportArchive(replaced) != format::ExportArchive(file));

    File louder = replaced;
    louder.sequences[0].Edit([](Sequence& sequence) { sequence.items[0].value.value = 90 * kOne; });
    const SequenceEncodings after = Held(louder);
    XSFLIB_CHECK(SameEncodings(before, after, 0) && JoinsAlike(louder));
    XSFLIB_CHECK(SameEncodings(after, Held(louder)));

    edit::History history(std::make_shared<const File>(file));
    history.Do(ActionOf(replaced));
    history.Do(ActionOf(louder));
    const std::vector<uint8_t> louder_bytes = format::ExportArchive(*history.Current());
    history.Undo();
    XSFLIB_CHECK(JoinsAlike(*history.Current()) && SameEncodings(before, Held(*history.Current())));
    XSFLIB_CHECK(format::ExportArchive(*history.Current()) == format::ExportArchive(replaced));
    history.Undo();
    XSFLIB_CHECK(JoinsAlike(*history.Current()));
    history.Redo();
    history.Redo();
    XSFLIB_CHECK(JoinsAlike(*history.Current()) && SameEncodings(after, Held(*history.Current())));
    XSFLIB_CHECK(format::ExportArchive(*history.Current()) == louder_bytes);
}

void TestSwitchEdits()
{
    const std::size_t held = format::EncodingsHeld();
    {
        const File file = format::ImportSwitchArchive(Archive());
        const std::vector<uint8_t> bytes = {9, 8, 7, 6, 5, 4};
        TestEdits(file, 1, bytes, std::nullopt);
        XSFLIB_CHECK(format::EncodingsHeld() == held + file.sequences.size());
    }

    // The versions are gone, and their encodings with them.
    XSFLIB_CHECK(format::EncodingsHeld() == held);
}

void TestWiiEdits()
{
    const std::size_t held = format::EncodingsHeld();
    {
        const File file = format::ImportWiiArchive(WiiArchive());
        const std::vector<uint8_t> bytes(0x40, 0x33);
        const std::vector<uint8_t> wave_data(0x20, 0x44);
        TestEdits(file, 2, bytes, wave_data);
    }

    XSFLIB_CHECK(format::EncodingsHeld() == held);
}

// A conversion to another console gives a file of another grammar. Its joins with the memo's encodings give the bytes
// of its joins with the sequences. The file that it came from keeps its encodings.
void TestOtherConsoles()
{
    const File file = format::ImportSwitchArchive(Archive());
    const SequenceEncodings before = Held(file);
    for (const Flavor flavor : {Flavor::kCafe, Flavor::kCtr})
    {
        const File converted = edit::ForOtherConsole(file, 0, flavor).file;
        XSFLIB_CHECK(JoinsAlike(converted) && !format::ExportArchive(converted).empty());
    }
    const File wii = edit::ForWii(file, 0).file;
    XSFLIB_CHECK(JoinsAlike(wii) && !format::ExportArchive(wii).empty());

    XSFLIB_CHECK(SameEncodings(before, Held(file)) && JoinsAlike(file));
}

// A file with a sequence that can't be encoded has no encodings, and its joins take the sequences. The export of a
// sequence that a piece names gives the message of the join with the sequences. A sequence that no piece names leaves
// the export as it was, and the memo keeps the encodings made before the failure. An archive of the DS has no
// encodings, and its export is the join with the sequences.
void TestFallback()
{
    const std::size_t held = format::EncodingsHeld();
    {
        const File file = format::ImportSwitchArchive(Archive());
        Sequence past_end = *file.sequences[0];
        past_end.labels.push_back({"PAST_THE_END", 999});

        File unnamed = file;
        unnamed.sequences.push_back(past_end);
        XSFLIB_CHECK(!format::EncodingsOf(unnamed) && !format::ToJoin(unnamed).encodings);
        XSFLIB_CHECK(format::ToJoin(unnamed).copies.size() == unnamed.sequences.size());
        XSFLIB_CHECK(format::EncodingsHeld() == held + file.sequences.size());
        XSFLIB_CHECK(format::ExportArchive(unnamed) == format::ExportArchive(file));

        File named = file;
        named.sequences[0] = past_end;
        XSFLIB_CHECK(!format::EncodingsOf(named));
        XSFLIB_CHECK(ErrorOf<std::invalid_argument>([&] { format::ExportArchive(named); }) ==
                     "Sequence 0: label PAST_THE_END is past the end.");
    }
    XSFLIB_CHECK(format::EncodingsHeld() == held);

    namespace sdat_files = ntdlib::testing::sdat_files;
    sdat_files::Archive spec;
    spec.items[0] = {sdat_files::SequenceItem(0, 0, "SEQ_A")};
    spec.files = {sdat_files::Sequence({0xFE, 0x01, 0x00, 0x3C, 0x7F, 0x30, 0xFF})};
    const File ds = format::ImportDsArchive(sdat_files::SoundArchive(spec));
    XSFLIB_CHECK(!format::EncodingsOf(ds) && !ds.native->tables);
    XSFLIB_CHECK(format::ExportArchive(ds) ==
                 ntdlib::sdat::Join(format::CopySequences(ds), *ds.native->pieces, ds.native->fields));
    XSFLIB_CHECK(format::EncodingsHeld() == held);
}

// Two threads that export the same new version at once get the same bytes, and the memo keeps one encoding of each
// sequence.
void TestThreads()
{
    const File file = format::ImportSwitchArchive(Archive());
    const std::vector<uint8_t> expected = format::ExportArchive(file);
    for (int round = 0; round < 20; ++round)
    {
        File version = file;
        version.sequences[1].Edit([round](Sequence& sequence) { sequence.items[0].value.value = (40 + round) * kOne; });
        std::vector<uint8_t> first;
        std::vector<uint8_t> second;
        std::thread other([&] { first = format::ExportArchive(version); });
        second = format::ExportArchive(version);
        other.join();
        XSFLIB_CHECK(!first.empty() && first == second && first.size() == expected.size());
        XSFLIB_CHECK(SameEncodings(Held(version), Held(version)) && JoinsAlike(version));
    }
}

} // namespace

int main()
{
    TestSwitchEdits();
    TestWiiEdits();
    TestOtherConsoles();
    TestThreads();
    TestFallback();
    XSFLIB_CHECK(format::EncodingsHeld() == 0);

    return xsflib::testing::Summary("Sequence encodings");
}
