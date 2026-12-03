// SPDX-License-Identifier: MIT

#include "measure/measure.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>

#include "song/dry_render.h"
#include "synth/render.h"
#include "synth/sf2_synth.h"
#include "synth/sfz_synth.h"

namespace hokuto::measure
{
namespace
{

constexpr double kTailSeconds = 2.0;
constexpr double kClipMargin = 1.0;
constexpr double kMostClipSeconds = 8.0;
constexpr std::size_t kMostPlaces = 3;

// The samples of `samples`, interleaved stereo, from frame `from` for `count` frames. Frames outside the samples are
// silent.
std::vector<float> Clip(const std::vector<float>& samples, int64_t from, std::size_t count)
{
    std::vector<float> clip(count * 2, 0.0f);
    const auto frames = static_cast<int64_t>(samples.size() / 2);
    for (std::size_t i = 0; i < count; i++)
    {
        const int64_t frame = from + static_cast<int64_t>(i);
        if (frame >= 0 && frame < frames)
        {
            clip[i * 2] = samples[static_cast<std::size_t>(frame) * 2];
            clip[i * 2 + 1] = samples[static_cast<std::size_t>(frame) * 2 + 1];
        }
    }

    return clip;
}

// The seconds that the renders of `conversion`'s export run: to the MIDI file's last event, and 2 s further for a
// sequence without a loop.
double ExportSeconds(const ntdlib::sequence_export::Conversion& conversion, const song::Sequence& sequence)
{
    return synth::MidiSeconds(conversion.midi) + (sequence.loop ? 0.0 : kTailSeconds);
}

// The synth's render of `conversion`'s export with `instruments` at `rate`, for `seconds`, or nothing once `cancel` is
// set.
synth::StereoRender RenderMidi(const ntdlib::sequence_export::Conversion& conversion, Instruments instruments, int rate,
                               double seconds, const std::atomic<bool>& cancel)
{
    const auto going = [&cancel](double)
    {
        return !cancel.load(std::memory_order_relaxed);
    };
    return instruments == Instruments::kSoundFont
               ? synth::RenderSoundFont(conversion.midi, conversion.sf2, rate, seconds, going)
               : synth::RenderSfz(conversion.midi, conversion.sfz, rate, seconds, going);
}

// The console render of `source` (song::DrySource::console) for `seconds` at `rate`, or nothing where `source` has none
// or once `cancel` is set. The console render stops once its output ends. Hokuto's render, `samples` long, can ring on
// where its grown or unlocked notes still play. Silence then fills the console render up to that length, and the
// windows past its end compare too.
std::vector<float> ConsoleRender(const song::DrySource& source, double seconds, int rate, std::size_t samples,
                                 const std::atomic<bool>& cancel)
{
    if (!source.console)
    {
        return {};
    }

    std::vector<float> console = song::AtRate(source.console(seconds, cancel), rate).samples;
    if (console.size() < samples)
    {
        console.resize(samples, 0.0f);
    }

    return console;
}

// The seconds that the renders of an export of `sequence` to another console run: to the end of the sequence, or to the
// end of its loop's first pass, and 2 s further for a sequence without a loop.
double EndOf(const song::Sequence& sequence)
{
    return song::MsOfTick(sequence, sequence.length) / 1000.0 + (sequence.loop ? 0.0 : kTailSeconds);
}

} // namespace

Renders RenderExport(const ntdlib::sequence_export::Conversion& conversion, Instruments instruments,
                     const song::DrySource& source, const std::atomic<bool>& cancel)
{
    // The model renders first. The synth then renders at the model's rate.
    const double end = ExportSeconds(conversion, *source.sequence);
    const double seconds = std::min(end, kMostSeconds);
    song::DryRender model = source.render(seconds, cancel);
    if (cancel.load(std::memory_order_relaxed))
    {
        return {};
    }

    std::vector<float> console = ConsoleRender(source, seconds, model.rate, model.samples.size(), cancel);
    if (cancel.load(std::memory_order_relaxed))
    {
        return {};
    }

    synth::StereoRender exported = RenderMidi(conversion, instruments, model.rate, seconds, cancel);
    if (cancel.load(std::memory_order_relaxed))
    {
        return {};
    }
    if (exported.rate != model.rate)
    {
        throw std::runtime_error("The synth rendered at the wrong sample rate.");
    }

    return {std::move(exported.samples), std::move(model.samples), end > kMostSeconds, model.rate, std::move(console)};
}

Renders RenderOtherConsole(const song::DrySource& source, const song::DrySource& target,
                           const std::atomic<bool>& cancel)
{
    const double end = EndOf(*source.sequence);
    const double seconds = std::min(end, kMostSeconds);
    song::DryRender rendered = source.render(seconds, cancel);
    if (cancel.load(std::memory_order_relaxed))
    {
        return {};
    }

    song::DryRender exported = target.render(seconds, cancel);
    if (cancel.load(std::memory_order_relaxed))
    {
        return {};
    }

    // The renders compare at the higher of the two rates. What the lower rate can't hold then counts.
    const int rate = std::max(rendered.rate, exported.rate);
    rendered = song::AtRate(rendered, rate);
    exported = song::AtRate(exported, rate);
    std::vector<float> console = ConsoleRender(source, seconds, rate, rendered.samples.size(), cancel);
    if (cancel.load(std::memory_order_relaxed))
    {
        return {};
    }

    return {std::move(exported.samples), std::move(rendered.samples), end > kMostSeconds, rate, std::move(console)};
}

Measure MeasureRenders(const Renders& renders)
{
    // Hokuto's render is the reference. The renders run to the end of the shorter.
    Measure measure;
    const int rate = renders.rate;
    measure.comparison = song::CompareLevels(renders.hokuto, renders.exported, rate);
    measure.seconds = static_cast<double>(std::min(renders.hokuto.size(), renders.exported.size()) / 2) / rate;
    measure.cut = renders.cut;
    measure.rate = rate;

    // Where Hokuto's render plays notes that the console cuts short or never plays.
    const std::vector<song::WindowDifference> console_windows = ConsoleNoteWindows(renders);

    // The worst places, with clips of both renders.
    const auto lag = static_cast<int64_t>(std::lround(measure.comparison.lag * rate));
    for (const song::LevelPlace& place : song::WorstPlaces(measure.comparison, song::kSpanFindingDb, kMostPlaces))
    {
        const double start = std::max(place.start - kClipMargin, 0.0);
        const double length = std::min(place.start + place.seconds + kClipMargin - start, kMostClipSeconds);
        const auto from = static_cast<int64_t>(std::lround(start * rate));
        const auto count = static_cast<std::size_t>(std::lround(length * rate));
        measure.places.push_back({place, Clip(renders.exported, from + lag, count), Clip(renders.hokuto, from, count),
                                  WindowInPlace(console_windows, place)});
    }

    // The Measured section names such notes only where a place holds them.
    measure.console_notes =
        std::ranges::any_of(measure.places, [](const PlaceClips& place) { return place.console_notes; });

    return measure;
}

std::vector<song::WindowDifference> ConsoleNoteWindows(const Renders& renders)
{
    std::vector<song::WindowDifference> windows;
    if (renders.console.empty())
    {
        return windows;
    }

    for (const song::WindowDifference& window : song::CountedDifferences(renders.console, renders.hokuto, renders.rate))
    {
        if (std::abs(window.db) > song::kSpanFindingDb)
        {
            windows.push_back(window);
        }
    }

    return windows;
}

bool WindowInPlace(const std::vector<song::WindowDifference>& windows, const song::LevelPlace& place)
{
    const auto inside = [&place](const song::WindowDifference& window)
    {
        return window.start + song::kWindowSeconds > place.start && window.start < place.start + place.seconds;
    };
    return std::ranges::any_of(windows, inside);
}

Measure MeasureExport(const ntdlib::sequence_export::Conversion& conversion, Instruments instruments,
                      const song::DrySource& source, const std::atomic<bool>& cancel)
{
    const Renders renders = RenderExport(conversion, instruments, source, cancel);
    if (cancel.load(std::memory_order_relaxed))
    {
        return {};
    }

    return MeasureRenders(renders);
}

} // namespace hokuto::measure
