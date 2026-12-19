//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Live multi-channel, multi-rate scope of a streaming source with a closed-loop stimulator on the same clock.
 *
 * Opens an acquisition source by URI (default: the seeded simulator with 8 EEG channels and a trigger channel at
 * 1 kHz, 2 fNIRS pairs at 10 Hz, 8 ECoG contacts and 2 ERG electrodes at 2 kHz) and sweeps every channel of every
 * stream across the same 5 s window as the samples arrive, like the monitor of an amplifier, with the stimulus
 * triggers marked. Each stream keeps its own rate: the slow fNIRS trace advances in 100 ms steps, the ECoG and ERG
 * traces at twice the EEG rate, all aligned in time because the streams share one clock. Each view is converted to
 * physical units with decode(), whatever the device's format and layout.
 *
 * A closed-loop stimulator answers every trigger with a biphasic current pulse 200 ms later (1 mA after targets,
 * 0.5 mA after standards). It writes the pulse into an output stream with beginWriteAt() and encode(); an emulated
 * DAC plays that stream on the input's clock and the bottom trace shows what it played. The output ring is kept
 * small, so many pulses cross its end and are written in two parts (marked "wrap"): every played sample is checked
 * against the scheduled pulse, so a pulse that is truncated, shifted or written wrongly across the end of the ring
 * shows up in the trace and in the mismatch count.
 *
 * Run it without arguments to watch the simulator, with a URI to watch another source, or with
 * --seconds <s> to stop after s seconds (it then exits non-zero if any played sample was wrong). The scope is a
 * toolkit-free figure; --backend qt (default) or sdl chooses its window.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

#include <mne/acq/acq.h>
#include <mne/base/base.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <format>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace std::chrono_literals;

namespace
{

constexpr double kWindowSeconds = 5.0;
constexpr double kDelaySeconds = 0.2;
constexpr double kPhaseSeconds = 0.06; // per phase of the biphasic pulse
constexpr double kMaxViewSeconds = 0.1;
constexpr double kFullScale = 2e-3; // A, output range of the stimulator
constexpr std::int32_t kStandard = 1;
constexpr std::int32_t kTarget = 2;

struct Marker
{
    std::uint64_t sample = 0;
    std::int32_t code = 0;
    bool wrapped = false; // pulse markers: written in two parts across the end of the ring
};

// Colour scheme (Tokyo Night): dark background, one muted hue per modality, red/blue for HbO/HbR as in fNIRS.
constexpr Color kBackground{0x1a, 0x1b, 0x26};
constexpr Color kSeparator{0x29, 0x2e, 0x42};
constexpr Color kLabel{0xc0, 0xca, 0xf5};
constexpr Color kScale{0x73, 0x7a, 0xa2};
constexpr Color kTitle{0x7a, 0xa2, 0xf7};
constexpr Color kStimulus{0xff, 0x9e, 0x64};
constexpr Color kStandardMarker{0x7a, 0xa2, 0xf7, 110};
constexpr Color kTargetMarker{0xf7, 0x76, 0x8e, 150};
constexpr Color kCursor{0xc0, 0xca, 0xf5, 200};
constexpr Color kWaiting{0xa0, 0xa0, 0xa4};

/** How a channel is drawn: trace colour and SI unit symbol. */
struct ChannelStyle
{
    Color colour;
    std::string unit;
};

ChannelStyle channelStyle(const StreamChannelInfo& channel)
{
    std::string unit;
    switch (channel.unit) {
        case StreamUnit::Volt:
            unit = "V";
            break;
        case StreamUnit::Tesla:
            unit = "T";
            break;
        case StreamUnit::Ampere:
            unit = "A";
            break;
        case StreamUnit::Molar:
            unit = "M";
            break;
        default:
            break;
    }
    switch (channel.kind) {
        case StreamChannelKind::Eeg:
            return {Color{0x7a, 0xa2, 0xf7}, unit};
        case StreamChannelKind::Meg:
        case StreamChannelKind::Opm:
            return {Color{0xbb, 0x9a, 0xf7}, unit};
        case StreamChannelKind::Ecog:
        case StreamChannelKind::Seeg:
            return {Color{0x9e, 0xce, 0x6a}, unit};
        case StreamChannelKind::Erg:
            return {Color{0xe0, 0xaf, 0x68}, unit};
        case StreamChannelKind::Fnirs:
            return {channel.name.ends_with("hbr") ? Color{0x7d, 0xcf, 0xff} : Color{0xf7, 0x76, 0x8e}, unit};
        case StreamChannelKind::StimCurrent:
        case StreamChannelKind::StimVoltage:
            return {kStimulus, unit};
        default:
            return {Color{0xa9, 0xb1, 0xd6}, unit};
    }
}

/** A sensitivity as "±50 µV": the SI prefix that puts the number between 1 and 1000. */
std::string formatRange(double value, const std::string& unit)
{
    if (unit.empty()) {
        return "±" + format_number(value, 'g', 3);
    }
    static constexpr std::array<std::pair<double, const char*>, 6> kPrefixes = {
        {{1e-15, "f"}, {1e-12, "p"}, {1e-9, "n"}, {1e-6, "µ"}, {1e-3, "m"}, {1.0, ""}}};
    auto prefix = kPrefixes.back();
    for (const auto& candidate : kPrefixes) {
        if (value >= candidate.first * 0.9995) {
            prefix = candidate;
        }
    }
    return std::format("±{} {}{}", format_number(value / prefix.first, 'g', 3), prefix.second, unit);
}

/** Rolling history of one stream in physical units. */
struct Trace
{
    std::string title;
    double sfreq = 0.0;
    std::uint64_t window = 0;   // samples per sweep
    std::size_t rows = 0;       // channels, on the first stream plus the played-back stimulator
    std::size_t length = 0;     // history length, a power of two above the window
    std::vector<float> history; // frames of `rows` values, sample s at (s & (length - 1))
    std::uint64_t newest = 0;   // one past the newest sample in the history
    std::uint64_t oldest = 0;   // first valid sample in the history
    StringList names;
    std::vector<ChannelStyle> styles;

    Trace(const StreamInfo& info, std::size_t extraRows)
    : title(std::format("{}  {} Hz", info.name, format_number(info.sfreq, 'g', 6)))
    , sfreq(info.sfreq)
    , window(static_cast<std::uint64_t>(std::llround(kWindowSeconds * info.sfreq)))
    , rows(info.channelCount() + extraRows)
    , length(std::bit_ceil(static_cast<std::size_t>(window) + 1))
    , history(length * rows, 0.0F)
    {
        for (const StreamChannelInfo& channel : info.channels) {
            names.push_back(channel.name);
            styles.push_back(channelStyle(channel));
        }
    }

    /** Appends @p n frames of @p channels values, plus one value per frame from @p extra if given. */
    void append(std::uint64_t first, std::size_t n, const float* frames, std::size_t channels, const float* extra)
    {
        if (first > newest) {
            oldest = first; // a gap: never show the stale samples in between
        }
        for (std::size_t i = 0; i < n; ++i) {
            float* frame = &history[((first + i) & (length - 1)) * rows];
            std::memcpy(frame, frames + i * channels, channels * sizeof(float));
            if (extra != nullptr) {
                frame[channels] = extra[i];
            }
        }
        newest = first + n;
        oldest = std::max(oldest, newest > length ? newest - length : 0);
    }
};

/** Everything the acquisition thread hands to the display, guarded by one mutex. */
struct Shared
{
    std::mutex mutex;
    std::vector<Trace> traces; // the first stream (with the stimulator output) first, then the device's others
    std::deque<Marker> triggers;
    std::deque<Marker> pulses;

    std::atomic<std::uint64_t> lost{0};
    std::atomic<std::uint64_t> views{0};
    std::atomic<std::uint64_t> wrappedViews{0};
    std::atomic<std::uint64_t> pulsesScheduled{0};
    std::atomic<std::uint64_t> pulsesWrapped{0};
    std::atomic<std::uint64_t> pulsesRefused{0};
    std::atomic<std::uint64_t> playedMismatches{0};
    std::atomic<bool> stop{false};
};

/** Biphasic pulse: cathodic first, then anodic. */
double pulseValue(std::uint64_t phase, std::size_t phaseSamples, double amplitude)
{
    return phase < phaseSamples ? -amplitude : amplitude;
}

struct Scheduled
{
    std::uint64_t at = 0;
    double amplitude = 0.0;
};

/** Reads everything @p reader has now into trace @p index; used for the device's further streams. */
void drainInto(StreamReader& reader, std::size_t index, std::vector<float>& block, Shared& shared)
{
    const std::size_t channels = reader.channelCount();
    const std::size_t maxView = block.size() / channels;
    while (true) {
        auto view = reader.acquire(0, 0ns, maxView);
        if (!view) {
            return;
        }
        const std::size_t n = view->sampleCount();
        const std::uint64_t first = view->firstSample();
        shared.lost.fetch_add(view->lost(), std::memory_order_relaxed);
        const bool decoded = n > 0 && decode(*view, StridedMatrixRef<float>::columnMajor(block.data(), channels, n)).ok();
        (void)reader.release(*view);
        if (!decoded) {
            return;
        }
        std::lock_guard<std::mutex> lock(shared.mutex);
        shared.traces[index].append(first, n, block.data(), channels, nullptr);
    }
}

/** Acquisition thread: reads the source, schedules pulses, plays the output ring, fills the histories. */
void acquire(StreamReader& input, std::vector<StreamReader>& others, StreamWriter& stimulator, StreamReader& dac, Shared& shared)
{
    const std::size_t channels = input.channelCount();
    const double sfreq = shared.traces[0].sfreq;
    const auto delay = static_cast<std::uint64_t>(std::llround(kDelaySeconds * sfreq));
    const auto phaseSamples = static_cast<std::size_t>(std::llround(kPhaseSeconds * sfreq));
    const std::size_t pulseSamples = 2 * phaseSamples;
    const auto maxView = static_cast<std::size_t>(std::llround(kMaxViewSeconds * sfreq));
    const double lsb = kFullScale / 32767.0;

    std::vector<float> block(maxView * channels);
    std::vector<float> played(maxView);
    std::vector<double> pulse(pulseSamples);
    std::deque<Scheduled> scheduled;
    std::uint64_t next = 0; // next input sample the DAC has to play
    std::vector<std::vector<float>> otherBlocks;
    for (std::size_t k = 0; k < others.size(); ++k) {
        const auto maxOther = std::max<std::size_t>(1, static_cast<std::size_t>(kMaxViewSeconds * shared.traces[k + 1].sfreq));
        otherBlocks.emplace_back(maxOther * others[k].channelCount());
    }

    while (!shared.stop.load(std::memory_order_relaxed)) {
        auto view = input.acquire(1, 100ms, maxView);
        if (!view) {
            if (view.error() == StreamErrorCode::EndOfStream) {
                break;
            }
            continue;
        }
        const std::uint64_t first = view->firstSample();
        const std::size_t n = view->sampleCount();
        shared.views.fetch_add(1, std::memory_order_relaxed);
        shared.wrappedViews.fetch_add(view->partCount() > 1 ? 1U : 0U, std::memory_order_relaxed);
        shared.lost.fetch_add(view->lost(), std::memory_order_relaxed);
        if (first > next) {
            (void)dac.consumeIdle(static_cast<std::size_t>(first - next)); // samples lost on input: play silence
        }
        next = first + n;

        if (const StreamError error = decode(*view, StridedMatrixRef<float>::columnMajor(block.data(), channels, n));
            !error.ok()) {
            std::fprintf(stderr, "Cannot decode: %s\n", error.text().c_str());
            (void)input.release(*view);
            break;
        }

        std::vector<Marker> newTriggers;
        for (std::size_t e = 0; e < view->events().size(); ++e) {
            const StreamEvent& event = view->events()[e];
            if (event.code != kStandard && event.code != kTarget) {
                continue;
            }
            newTriggers.push_back({event.sample, event.code, false});

            //! [acq_scope_stimulate]
            // Answer the trigger with a biphasic pulse on the exact output sample, delay samples later.
            const std::uint64_t at = event.sample + delay;
            const double amplitude = event.code == kTarget ? 1e-3 : 0.5e-3;
            auto write = stimulator.beginWriteAt(at, pulseSamples, 0ns);
            if (!write) {
                shared.pulsesRefused.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            for (std::size_t j = 0; j < pulseSamples; ++j) {
                pulse[j] = pulseValue(write->firstSample() + j - at, phaseSamples, amplitude);
            }
            (void)encode(StridedMatrixRef<const double>::rowMajor(pulse.data(), 1, pulseSamples), *write);
            const bool wrapped = write->partCount() > 1;
            stimulator.commit(pulseSamples);
            //! [acq_scope_stimulate]
            scheduled.push_back({at, amplitude});
            shared.pulsesScheduled.fetch_add(1, std::memory_order_relaxed);
            shared.pulsesWrapped.fetch_add(wrapped ? 1U : 0U, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(shared.mutex);
            shared.pulses.push_back({at, event.code, wrapped});
        }
        (void)input.release(*view);

        // The DAC plays the output samples of the same instants on the same clock.
        std::fill(played.begin(), played.begin() + static_cast<std::ptrdiff_t>(n), 0.0F);
        std::size_t got = 0;
        if (auto out = dac.acquire(0, 0ns, n)) {
            got = out->sampleCount();
            if (got > 0) {
                (void)decode(*out, StridedMatrixRef<float>::rowMajor(played.data(), 1, got));
            }
            (void)dac.release(*out);
        }
        if (got < n) {
            (void)dac.consumeIdle(n - got);
        }
        while (!scheduled.empty() && scheduled.front().at + pulseSamples <= first) {
            scheduled.pop_front();
        }
        std::uint64_t mismatches = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint64_t t = first + i;
            double expected = 0.0;
            for (const Scheduled& p : scheduled) {
                if (t >= p.at && t < p.at + pulseSamples) {
                    expected = pulseValue(t - p.at, phaseSamples, p.amplitude);
                }
            }
            mismatches += std::abs(static_cast<double>(played[i]) - expected) > lsb ? 1U : 0U;
        }
        shared.playedMismatches.fetch_add(mismatches, std::memory_order_relaxed);

        {
            std::lock_guard<std::mutex> lock(shared.mutex);
            Trace& trace = shared.traces[0];
            trace.append(first, n, block.data(), channels, played.data());
            shared.triggers.insert(shared.triggers.end(), newTriggers.begin(), newTriggers.end());
            const std::uint64_t windowStart = trace.newest > trace.length ? trace.newest - trace.length : 0;
            while (!shared.triggers.empty() && shared.triggers.front().sample < windowStart) {
                shared.triggers.pop_front();
            }
            while (!shared.pulses.empty() && shared.pulses.front().sample < windowStart) {
                shared.pulses.pop_front();
            }
        }
        for (std::size_t k = 0; k < others.size(); ++k) {
            drainInto(others[k], k + 1, otherBlocks[k], shared);
        }
    }
}

/** The counters of the acquisition, on one line. */
std::string statusText(const Shared& s)
{
    return std::format("views {} ({} across the end of the input ring), {} samples lost  |  pulses {} scheduled, "
                       "{} written across the end of the output ring, {} refused  |  played samples off the pulse: {}",
                       s.views.load(), s.wrappedViews.load(), s.lost.load(), s.pulsesScheduled.load(), s.pulsesWrapped.load(),
                       s.pulsesRefused.load(), s.playedMismatches.load());
}

//=============================================================================================================
/**
 * Sweep display, drawn like an oscilloscope: each channel runs left to right and is overwritten at the cursor,
 * every stream at its own rate across the same 5 s. refresh() folds the new samples into per-column minima and
 * maxima, so a frame costs the same however many samples the window holds; draw() draws the envelopes, or the
 * samples of streams with fewer samples than columns. The sensitivity of a row changes only when a sweep starts.
 * The figure is toolkit-free: a viz::FigureView shows it in the window of either backend, and the gallery draws it
 * without a window.
 */
class ScopeFigure : public SceneFigure
{
public:
    explicit ScopeFigure(Shared& shared)
    : m_shared(shared)
    {
    }

    Rect bounds() const override
    {
        return Rect{0.0, 0.0, m_width, m_height};
    }

    // At least 900 x 600: a smaller window shows it fitted
    bool zoomable() const override
    {
        return true;
    }

    void resize(double width, double height) override
    {
        m_width = std::max(width, 900.0);
        m_height = std::max(height, 600.0);
        changed(Change::Bounds);
    }

    /** Folds the samples that arrived since the last call into the envelopes and redraws. */
    void refresh()
    {
        const int plotWidth = std::max(1, static_cast<int>(m_width) - kLabelWidth - 16);
        {
            // Hold the lock only while folding the new samples into the column envelopes.
            std::lock_guard<std::mutex> lock(m_shared.mutex);
            if (m_lanes.size() != m_shared.traces.size()) {
                m_lanes.assign(m_shared.traces.size(), Lane());
            }
            for (std::size_t t = 0; t < m_shared.traces.size(); ++t) {
                fold(m_lanes[t], m_shared.traces[t], plotWidth);
            }
            m_triggers.assign(m_shared.triggers.begin(), m_shared.triggers.end());
            m_pulses.assign(m_shared.pulses.begin(), m_shared.pulses.end());
        }
        m_status = statusText(m_shared);
        for (std::size_t t = 0; t < m_lanes.size(); ++t) {
            updateRanges(m_lanes[t], t == 0);
        }
        changed();
    }

    void draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const override
    {
        const Font labelFont{font.family, 0.0, 0.95 * fontPixels(font)};
        const Font scaleFont{font.family, 0.0, 0.85 * fontPixels(font)};
        canvas.fill_rect(Rect{0.0, 0.0, m_width, m_height}, Brush::solid(kBackground));
        canvas.set_font(scaleFont);
        const double statusHeight = 2.0 * metrics.height(scaleFont) + 6.0;
        const double scopeHeight = m_height - statusHeight - 14.0;
        canvas.set_pen(kScale);
        canvas.draw_text(Rect{8.0, m_height - statusHeight - 4.0, m_width - 16.0, statusHeight}, Align::Left | Align::VCenter, m_status);
        if (m_lanes.empty() || m_lanes[0].newest == 0) {
            canvas.set_font(font);
            canvas.set_pen(kWaiting);
            canvas.draw_text(Rect{0.0, 0.0, m_width, scopeHeight}, Align::Center, "waiting for samples ...");
            return;
        }
        const Lane& base = m_lanes[0];
        std::size_t rows = 0;
        for (const Lane& lane : m_lanes) {
            rows += lane.rows;
        }
        const double left = 8.0;
        const double rowHeight = (scopeHeight - 20.0) / static_cast<double>(rows);

        double top = 18.0;
        double outTop = 0.0;
        for (std::size_t t = 0; t < m_lanes.size(); ++t) {
            const Lane& lane = m_lanes[t];
            drawLane(canvas, lane, t == 0, left, top, rowHeight, labelFont, scaleFont);
            if (t == 0) {
                outTop = top + static_cast<double>(lane.rows - 1) * rowHeight;
            }
            top += static_cast<double>(lane.rows) * rowHeight;
        }

        // Triggers across all streams, pulses on the output trace; the cursor marks the newest sample.
        const std::uint64_t newest = base.newest;
        const std::uint64_t window = base.window;
        const double plotWidth = base.width;
        auto xOf = [&](std::uint64_t phase) {
            return left + kLabelWidth + static_cast<double>(phase) * plotWidth / static_cast<double>(window);
        };
        canvas.set_font(font);
        for (const Marker& m : m_triggers) {
            if (m.sample + window < newest) {
                continue;
            }
            const double x = xOf(m.sample % window);
            canvas.set_pen(Pen{m.code == kTarget ? kTargetMarker : kStandardMarker, 1.0, LineStyle::Dash});
            canvas.draw_line({x, 18.0}, {x, scopeHeight - 2.0});
            canvas.draw_text(Point{x + 3.0, 30.0}, m.code == kTarget ? "T" : "S");
        }
        canvas.set_pen(kStimulus);
        for (const Marker& m : m_pulses) {
            if (m.wrapped && m.sample + window >= newest && m.sample < newest) {
                canvas.draw_text(Point{xOf(m.sample % window) + 2.0, outTop + 12.0}, "wrap");
            }
        }
        canvas.set_pen(Pen{kCursor, 2.0});
        const double cursor = xOf(newest % window);
        canvas.draw_line({cursor, 12.0}, {cursor, scopeHeight + 4.0});
        canvas.set_font(scaleFont);
        canvas.set_pen(kScale);
        canvas.draw_text(Rect{left + kLabelWidth, scopeHeight - 10.0, plotWidth, 16.0}, Align::Right | Align::VCenter,
                         std::format("t = {} s, {} s per sweep", format_number(static_cast<double>(newest) / base.sfreq, 'f', 1),
                                     format_number(kWindowSeconds, 'f', 0)));
    }

private:
    static constexpr int kLabelWidth = 150;
    static constexpr std::uint64_t kEmpty = std::numeric_limits<std::uint64_t>::max();

    /** Minimum and maximum of one column of one row, with the sweep phase of each, and the sweep they belong to. */
    struct Column
    {
        float low = 0.0F;
        float high = 0.0F;
        std::uint64_t lowPhase = 0;
        std::uint64_t highPhase = 0;
        std::uint64_t sweep = kEmpty;
    };

    /** A stream as drawn: column envelopes (dense) or the samples of the window (sparse). */
    struct Lane
    {
        std::string title;
        double sfreq = 0.0;
        std::uint64_t window = 0;
        std::size_t rows = 0;
        StringList names;
        std::vector<ChannelStyle> styles;
        int width = 0;
        bool dense = false;
        std::uint64_t newest = 0;          // samples folded in so far
        std::vector<Column> columns;       // dense: rows x width
        std::vector<float> samples;        // sparse: rows x window, by sweep phase
        std::vector<std::uint64_t> sweeps; // sparse: sweep of each phase
        std::vector<float> ranges;         // per row, held for a sweep
        std::uint64_t rangeSweep = kEmpty; // the sweep the ranges were chosen in
    };

    static double fontPixels(const Font& font)
    {
        return font.pixel_size > 0.0 ? font.pixel_size : (font.point_size > 0.0 ? font.point_size * 4.0 / 3.0 : 13.0);
    }

    static std::size_t columnOf(std::uint64_t phase, std::uint64_t window, int width)
    {
        return static_cast<std::size_t>(phase * static_cast<std::uint64_t>(width) / window);
    }

    /** Folds the samples of @p trace that are new since the last frame into @p lane. Called under the lock. */
    static void fold(Lane& lane, const Trace& trace, int width)
    {
        if (lane.width != width || lane.window != trace.window || lane.rows != trace.rows) {
            lane = Lane();
            lane.title = trace.title;
            lane.sfreq = trace.sfreq;
            lane.window = trace.window;
            lane.rows = trace.rows;
            lane.names = trace.names;
            lane.styles = trace.styles;
            lane.width = width;
            lane.dense = trace.window >= static_cast<std::uint64_t>(width);
            if (lane.dense) {
                lane.columns.assign(lane.rows * static_cast<std::size_t>(width), Column());
            } else {
                lane.samples.assign(lane.rows * trace.window, 0.0F);
                lane.sweeps.assign(trace.window, kEmpty);
            }
            lane.ranges.assign(lane.rows, 0.0F);
        }
        if (trace.newest > lane.newest + trace.window || trace.oldest > lane.newest) {
            lane.rangeSweep = kEmpty; // samples were skipped: choose the sensitivities again
        }
        // Only what the history still holds and the window still shows.
        const std::uint64_t floor = trace.newest > trace.window ? trace.newest - trace.window : 0;
        const std::uint64_t from = std::max({lane.newest, trace.oldest, floor});
        for (std::uint64_t s = from; s < trace.newest; ++s) {
            const std::uint64_t phase = s % trace.window;
            const std::uint64_t sweep = s / trace.window;
            const float* frame = &trace.history[(s & (trace.length - 1)) * trace.rows];
            if (lane.dense) {
                const std::size_t x = columnOf(phase, trace.window, width);
                for (std::size_t r = 0; r < lane.rows; ++r) {
                    Column& c = lane.columns[r * static_cast<std::size_t>(width) + x];
                    const float v = frame[r];
                    if (c.sweep != sweep) {
                        c = {v, v, phase, phase, sweep};
                    } else if (v < c.low) {
                        c.low = v;
                        c.lowPhase = phase;
                    } else if (v > c.high) {
                        c.high = v;
                        c.highPhase = phase;
                    }
                }
            } else {
                for (std::size_t r = 0; r < lane.rows; ++r) {
                    lane.samples[r * trace.window + phase] = frame[r];
                }
                lane.sweeps[phase] = sweep;
            }
        }
        lane.newest = trace.newest;
    }

    /** Whether data of @p sweep at @p phase is on screen: this sweep left of the cursor, the last one right of it. */
    static bool visible(const Lane& lane, std::uint64_t sweep, std::uint64_t phase)
    {
        const std::uint64_t current = lane.newest / lane.window;
        const std::uint64_t cursor = lane.newest % lane.window;
        if (sweep == kEmpty) {
            return false; // nothing arrived at this phase yet
        }
        return sweep == current ? phase < cursor : sweep + 1 == current && phase >= cursor;
    }

    /**
     * Appends the points of row @p r to @p points in time order, x in columns from the left of the trace and y in
     * raw units, and the index of each new polyline to @p breaks, wherever the trace is not continuous.
     *
     * @return The largest magnitude among them.
     */
    static float collect(const Lane& lane, std::size_t r, std::vector<Point>& points, std::vector<std::size_t>& breaks)
    {
        float rangeMax = 0.0F;
        std::uint64_t previous = kEmpty;
        auto add = [&](double x, float v, std::uint64_t sweep) {
            if (sweep != previous) {
                breaks.push_back(points.size()); // never join the new sweep to the old one across the cursor
                previous = sweep;
            }
            points.push_back({x, static_cast<double>(v)});
            rangeMax = std::max(rangeMax, std::abs(v));
        };
        if (lane.dense) {
            const auto width = static_cast<std::size_t>(lane.width);
            for (std::size_t x = 0; x < width; ++x) {
                const Column& c = lane.columns[r * width + x];
                if (c.sweep == kEmpty || !visible(lane, c.sweep, c.lowPhase)) {
                    previous = kEmpty;
                    continue;
                }
                // The extremes in time order, so an edge is one stroke instead of a down-up-down zig-zag.
                const bool lowFirst = c.lowPhase <= c.highPhase;
                add(static_cast<double>(x), lowFirst ? c.low : c.high, c.sweep);
                add(static_cast<double>(x), lowFirst ? c.high : c.low, c.sweep);
            }
        } else {
            for (std::uint64_t phase = 0; phase < lane.window; ++phase) {
                if (!visible(lane, lane.sweeps[phase], phase)) {
                    previous = kEmpty;
                    continue;
                }
                add(static_cast<double>(phase) * lane.width / static_cast<double>(lane.window), lane.samples[r * lane.window + phase], lane.sweeps[phase]);
            }
        }
        return rangeMax;
    }

    /** Chooses the sensitivity of every row when a sweep starts, from what the window shows then. */
    void updateRanges(Lane& lane, bool withOutput)
    {
        const std::uint64_t sweep = lane.window > 0 ? lane.newest / lane.window : 0;
        for (std::size_t r = 0; r < lane.rows; ++r) {
            if (withOutput && r + 1 == lane.rows) {
                continue;
            }
            if (lane.rangeSweep == sweep && lane.ranges[r] > 0.0F) {
                continue;
            }
            m_points.clear();
            m_breaks.clear();
            const float rangeMax = collect(lane, r, m_points, m_breaks);
            if (rangeMax > 0.0F) {
                lane.ranges[r] = niceRange(rangeMax);
            }
        }
        lane.rangeSweep = sweep;
    }

    /** Draws the labels and traces of the rows of @p lane from @p top on. */
    void drawLane(Canvas& canvas, const Lane& lane, bool withOutput, double left, double top, double rowHeight, const Font& labelFont, const Font& scaleFont) const
    {
        std::vector<Point> points;
        std::vector<std::size_t> breaks;
        canvas.set_antialiasing(false);
        for (std::size_t r = 0; r < lane.rows; ++r) {
            const bool output = withOutput && r + 1 == lane.rows;
            points.clear();
            breaks.clear();
            collect(lane, r, points, breaks);
            const float range = output ? static_cast<float>(1.2e-3) : (lane.ranges[r] > 0.0F ? lane.ranges[r] : 1.0F);
            const double centre = top + (static_cast<double>(r) + 0.5) * rowHeight;
            const double gain = 0.45 * rowHeight / static_cast<double>(range);
            for (Point& point : points) {
                point = {left + kLabelWidth + point.x, centre - gain * point.y};
            }
            const ChannelStyle style = output ? ChannelStyle{kStimulus, "A"} : lane.styles[r];
            canvas.set_pen(style.colour);
            // A value beyond the sensitivity held for this sweep stays in its own row.
            canvas.save();
            canvas.clip_rect(Rect{left + kLabelWidth, centre - rowHeight / 2, static_cast<double>(lane.width), rowHeight});
            breaks.push_back(points.size());
            for (std::size_t b = 0; b + 1 < breaks.size(); ++b) {
                const std::size_t n = breaks[b + 1] - breaks[b];
                if (n > 1) {
                    canvas.draw_polyline(std::span<const Point>(points.data() + breaks[b], n));
                }
            }
            canvas.restore();
            // Name on the left, sensitivity right-aligned before the trace, one line per channel.
            const Rect label{left + 8.0, centre - rowHeight / 2, kLabelWidth - 16.0, rowHeight};
            canvas.set_font(labelFont);
            canvas.set_pen(kLabel);
            canvas.draw_text(label, Align::VCenter | Align::Left, output ? std::string("STIM OUT") : lane.names[r]);
            canvas.set_font(scaleFont);
            canvas.set_pen(kScale);
            canvas.draw_text(label, Align::VCenter | Align::Right, formatRange(static_cast<double>(range), style.unit));
        }
        canvas.set_antialiasing(true);
        canvas.set_pen(kSeparator);
        canvas.draw_line({left + 4.0, top}, {m_width - 12.0, top});
        canvas.set_font(scaleFont);
        canvas.set_pen(kTitle);
        canvas.draw_text(Rect{left + kLabelWidth, top - 14.0, static_cast<double>(lane.width), 14.0}, Align::Right | Align::Bottom, lane.title);
    }

    /** Smallest 1-2-5 step at or above @p value. */
    static float niceRange(float value)
    {
        const double decade = std::pow(10.0, std::floor(std::log10(static_cast<double>(value))));
        for (const double step : {1.0, 2.0, 5.0, 10.0}) {
            if (step * decade >= static_cast<double>(value)) {
                return static_cast<float>(step * decade);
            }
        }
        return value;
    }

    Shared& m_shared;
    double m_width = 1400.0;
    double m_height = 900.0;
    std::vector<Lane> m_lanes;
    std::vector<Marker> m_triggers;
    std::vector<Marker> m_pulses;
    std::string m_status;
    std::vector<Point> m_points;
    std::vector<std::size_t> m_breaks;
};

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Live multi-channel, multi-rate scope of a streaming source with a closed-loop stimulator.");
    parser.add_help_option();
    parser.add_option({{"seconds"}, "Stop after <s> seconds and exit non-zero if any played sample was wrong.", "s", {}});
    parser.add_option({{"backend"}, "Window of the scope: qt or sdl.", "name", "qt"});
    parser.add_positional_argument("uri", "The source (default: the seeded simulator).");
    parser.process(argc, argv, "ex_acq_scope", MNE_CPP_VERSION);
    std::string uri = "synthetic://?eeg=8&fnirs=2&ecog=8&erg=2&seed=3&interval=0.7";
    if (!parser.positional_arguments().empty()) {
        uri = parser.positional_arguments().back();
    }
    double seconds = 0.0;
    if (parser.is_set("seconds")) {
        seconds = to_double(parser.value("seconds")).value_or(0.0);
        if (!(seconds > 0.0)) {
            std::fprintf(stderr, "--seconds needs a positive number, got %s\n", parser.value("seconds").c_str());
            return 1;
        }
    }
    // For the gallery: write the figure after a few seconds and exit instead of running until the window closes
    if (seconds <= 0.0 && !FigureWriter::directory().empty()) {
        seconds = 3.0;
    }

    auto device = AcquisitionDevice::open(uri);
    if (!device) {
        std::fprintf(stderr, "Cannot open %s: %s\n", uri.c_str(), device.error().text().c_str());
        return 1;
    }
    const auto info = device->stream().info();
    if (is_complex(info->format) || info->sfreq <= 0.0) {
        std::fprintf(stderr, "%s needs a regularly sampled real-valued stream\n", uri.c_str());
        return 1;
    }
    const double sfreq = info->sfreq;

    //! [acq_scope_output]
    // Stimulator output on the input's clock; a small ring makes pulses cross its end often.
    StreamInfo outInfo;
    outInfo.name = "stim";
    outInfo.direction = StreamDirection::Output;
    outInfo.format = SampleFormat::Int16;
    outInfo.sfreq = sfreq;
    outInfo.channels.resize(1);
    outInfo.channels[0].name = "STIM OUT";
    outInfo.channels[0].kind = StreamChannelKind::StimCurrent;
    outInfo.channels[0].unit = StreamUnit::Ampere;
    outInfo.channels[0].scale = kFullScale / 32767.0;
    outInfo.channels[0].rangeMin = -kFullScale;
    outInfo.channels[0].rangeMax = kFullScale;
    outInfo.underrunFill = UnderrunFill::Zero;
    SampleStreamOptions outOptions;
    outOptions.capacitySamples = std::bit_ceil(static_cast<std::size_t>(
        std::llround((kMaxViewSeconds + kDelaySeconds + 2.0 * kPhaseSeconds) * sfreq) + 1));
    auto stimulator = StreamWriter::create(outInfo, outOptions);
    if (!stimulator) {
        std::fprintf(stderr, "Cannot create the stimulator: %s\n", stimulator.error().text().c_str());
        return 1;
    }
    StreamReaderOptions gating;
    gating.gating = true; // the emulated DAC: it consumes what was written or plays fill
    auto dac = stimulator->stream().reader(StreamReader::ReadMode::Lossless, gating);
    //! [acq_scope_output]
    auto input = device->stream().reader(StreamReader::ReadMode::Lossless);
    Shared shared;
    shared.traces.emplace_back(*info, 1);
    // Every further real-valued stream at its own rate: fNIRS, ECoG, ERG, ...
    std::vector<StreamReader> others;
    for (std::size_t i = 1; i < device->streams().size(); ++i) {
        const SampleStream stream = device->stream(i);
        const auto streamInfo = stream.info();
        if (streamInfo->direction != StreamDirection::Input || is_complex(streamInfo->format) || streamInfo->sfreq <= 0.0) {
            continue;
        }
        if (auto reader = stream.reader(StreamReader::ReadMode::Lossless)) {
            others.push_back(std::move(*reader));
            shared.traces.emplace_back(*streamInfo, 0);
        }
    }
    if (!dac || !input || !device->start().ok()) {
        std::fprintf(stderr, "Cannot start %s\n", uri.c_str());
        return 1;
    }

    std::thread worker(acquire, std::ref(*input), std::ref(others), std::ref(*stimulator), std::ref(*dac),
                       std::ref(shared));

    std::string title = device->description().device;
    for (const Trace& trace : shared.traces) {
        title += "  |  " + trace.title;
    }
    ScopeFigure scope(shared);
    if (FigureWriter::enabled()) {
        // The gallery: the scope after a few seconds, drawn without a window
        std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
        scope.resize(1400.0, 900.0);
        scope.refresh();
        const FontTextMetrics metrics(FontLibrary::shared());
        Canvas canvas(1400.0, 900.0, kBackground);
        canvas.set_antialiasing(true);
        scope.draw(canvas, metrics, Font{"", 0.0, 13.0});
        FigureWriter::save(canvas.take(), "acq_scope",
                           std::format("Live sweep of {} streams at their own rates on one clock: {}. The stimulator output is played back below "
                                       "the first stream; {} of {} pulses crossed the end of the output ring.",
                                       shared.traces.size(), title, shared.pulsesWrapped.load(), shared.pulsesScheduled.load()));
    } else if (const std::unique_ptr<WorkbenchHost> host = make_window_host(parser.value("backend"), title, 1400, 900)) {
        // The window: about 30 frames a second, each folding in the samples that arrived
        FigureView view(scope);
        view.set_background(kBackground);
        std::int64_t start = -1;
        std::int64_t last = std::numeric_limits<std::int64_t>::min();
        run_window(*host, view, -1, [&](std::int64_t now) {
            start = start < 0 ? now : start;
            if (now - last >= 33) {
                scope.refresh();
                last = now;
            }
            if (seconds > 0.0 && static_cast<double>(now - start) >= 1000.0 * seconds) {
                host->close();
            }
        });
    }

    shared.stop = true;
    worker.join();
    device->close();
    std::printf("%s\n", statusText(shared).c_str());
    const bool ok = shared.playedMismatches == 0 && shared.lost == 0 && shared.pulsesRefused == 0;
    std::printf("%s\n", ok ? "PASS: every played sample on its scheduled pulse" : "FAIL: see the counters above");
    return ok ? 0 : 1;
}
