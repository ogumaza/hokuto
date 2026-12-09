// SPDX-License-Identifier: MIT

// Tests the notes of an export into a DS image (app/export_window.h) without a window. ntdlib's writer of the image
// names the hashes that an export leaves stale (ntdlib::ntr::WithFiles). The DSi's digest key updates the hashes of
// the digest, and no key updates the header's RSA signature, the whitelist's hashes or the signature for download play.
// The warnings about collisions word the notes that a lock of the game's code cuts short apart from those that later
// notes cut. The lines of the measure say where Hokuto plays notes in enhanced mixing that the console cuts short or
// never plays.

#include "app/export_window.h"

#include <optional>
#include <string>
#include <vector>

#include "ntdlib/ntr/rom_writer.h"
#include "xsflib/testing/check.h"

#include "app/export_warnings.h"
#include "song/sequence.h"

namespace
{

using hokuto::app::CollisionText;
using hokuto::app::DsiNote;
using hokuto::app::MeasuredLines;
using hokuto::app::PlaceLine;
using hokuto::app::SignatureNote;
using hokuto::song::Collisions;
using hokuto::song::LevelComparison;
using hokuto::song::LevelPlace;
using ntdlib::ntr::HashKind;
using ntdlib::ntr::StaleHash;

const StaleHash kSignature{"the header's RSA signature", 0xF80, 1, HashKind::kHeaderSignature};
const StaleHash kHeaderHash{"the whitelist's hash of the header and the binaries", 0x33C, 1, HashKind::kWhitelist};
const StaleHash kOverlaysHash{"the whitelist's hash of the ARM9 overlays and the FAT", 0x350, 1, HashKind::kWhitelist};

// The note of a DSi image counts only the hashes of its digest. With a key, only the RSA signature stays out of date,
// and the note says that the export recomputed the digest.
void TestDsiNote()
{
    const std::vector<StaleHash> keyed = {kSignature};
    SEQLIB_CHECK_EQ(
        DsiNote(keyed),
        "The image is DSi-enhanced. The export recomputed the hashes of its digest with the DSi digest key.");

    const std::vector<StaleHash> unkeyed = {{"the digest's master hash", 0x1B4, 1, HashKind::kDigest},
                                            {"the digest's sector hashes", 0x4000000, 13'000, HashKind::kDigest},
                                            {"the digest's block hashes", 0x4080000, 48, HashKind::kDigest},
                                            kSignature};
    SEQLIB_CHECK_EQ(DsiNote(unkeyed),
                    "The image is DSi-enhanced. The export leaves 13,049 hashes of its digest out of "
                    "date. To update them, set the DSi digest key in Studio Setup.");
    SEQLIB_CHECK_EQ(
        DsiNote({{"the digest's master hash", 0x1B4, 1, HashKind::kDigest}}, true),
        "The image is DSi-enhanced. The export leaves 1 hash of its digest out of date. To update it, choose "
        "a DSi digest key file that Hokuto can read in Studio Setup.");
}

// The note of the hashes that no key updates lists them, on the DS and on the DSi. Without them, there's no note.
void TestSignatureNote()
{
    XSFLIB_CHECK(!SignatureNote({}, false));
    XSFLIB_CHECK(!SignatureNote({{"the digest's master hash", 0x1B4, 1, HashKind::kDigest}}, true));

    const std::vector<StaleHash> ds = {kSignature, kHeaderHash, kOverlaysHash};
    XSFLIB_CHECK(SignatureNote(ds, false) ==
                 "The export leaves these out of date, and no key can update them: the header's RSA signature, the "
                 "whitelist's hash of the header and the binaries, the whitelist's hash of the ARM9 overlays and the "
                 "FAT. A DSi or a 3DS may refuse to run the image.");
    XSFLIB_CHECK(SignatureNote({{"the digest's sector hashes", 0x4000000, 2, HashKind::kDigest}, kSignature}, true) ==
                 "The export leaves these out of date, and no key can update them: the header's RSA signature. A DSi "
                 "in DSi mode may refuse to run the image.");
    XSFLIB_CHECK(SignatureNote({{"the signature for download play", 0x800000, 1, HashKind::kDownloadPlay}}, false) ==
                 "The export leaves these out of date, and no key can update them: the signature for download play. "
                 "Download play from the image may fail.");
}

// Each kind of collision has its words. A note that a lock cuts short names the lock, not a later note.
void TestCollisionText()
{
    SEQLIB_CHECK_EQ(CollisionText(Collisions{1, 0}, "the DS"), "1 note cut short by a later note");
    SEQLIB_CHECK_EQ(CollisionText(Collisions{0, 0, 1}, "the DS"), "1 note cut short where the game locks its channel");
    SEQLIB_CHECK_EQ(
        CollisionText(Collisions{2, 1, 3}, "the DS"),
        "2 notes cut short by later notes, 3 notes cut short where the game locks their channels and 1 note "
        "that the DS never plays");
}

// In enhanced mixing on the DS, a place where Hokuto plays notes that the console cuts short or never plays says so,
// and so does a line of the Measured section. Without the console's name, the lines stay as they were.
void TestConsoleNotesLines()
{
    const LevelPlace span{.start = 26.5, .seconds = 2.0, .db = -1.4};
    const LevelComparison comparison{.windows = 20, .within_1db = 20};

    const std::vector<std::string> lines =
        MeasuredLines(comparison, "Hokuto's SoundFont 2 renderer", "", "", 28.9, false, false, "the DS");
    const std::vector<std::string> plain =
        MeasuredLines(comparison, "Hokuto's SoundFont 2 renderer", "", "", 28.9, false, false);

    SEQLIB_CHECK_EQ(PlaceLine(span, "the DS"),
                    "May be audible from 0:26.5 to 0:28.5: the export is 1.4\u00a0dB quieter. Hokuto plays notes there "
                    "that the DS cuts short or never plays.");
    SEQLIB_CHECK_EQ(PlaceLine(span), "May be audible from 0:26.5 to 0:28.5: the export is 1.4\u00a0dB quieter.");
    XSFLIB_CHECK(lines.size() == plain.size() + 1);
    SEQLIB_CHECK_EQ(
        lines[1],
        "In enhanced mixing, Hokuto plays notes that the DS cuts short or never plays. The export follows the "
        "DS.");
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("export_window",
                                    []
                                    {
                                        TestDsiNote();
                                        TestSignatureNote();
                                        TestCollisionText();
                                        TestConsoleNotesLines();
                                    });
}
