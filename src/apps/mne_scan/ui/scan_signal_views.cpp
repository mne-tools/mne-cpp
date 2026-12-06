//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_signal_views.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Live traces, spectrum, evoked responses, topography and covariance of the MNE Scan window.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_signal_views.h"

#include <mne/core/core.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <unsupported/Eigen/FFT>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <format>
#include <numbers>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The factor and the unit evoked responses of a type are shown in. */
std::pair<double, const char*> display_unit(ScanChannelType type)
{
    switch (type) {
        case ScanChannelType::Grad:
            return {1e13, "fT/cm"};
        case ScanChannelType::Mag:
            return {1e15, "fT"};
        case ScanChannelType::EEG:
        case ScanChannelType::EOG:
        case ScanChannelType::ECG:
        case ScanChannelType::EMG:
            return {1e6, "\xC2\xB5V"};
        case ScanChannelType::HbO:
        case ScanChannelType::HbR:
            return {1e6, "\xC2\xB5M"};
        case ScanChannelType::Stim:
        case ScanChannelType::FNIRS:
        case ScanChannelType::Voxel:
        case ScanChannelType::Misc:
            break;
    }
    return {1.0, ""};
}

/** @return A short name of a sensor type, e.g. "gradiometers". */
const char* type_name(ScanChannelType type)
{
    switch (type) {
        case ScanChannelType::Grad:
            return "gradiometers";
        case ScanChannelType::Mag:
            return "magnetometers";
        case ScanChannelType::EEG:
            return "EEG electrodes";
        case ScanChannelType::HbO:
            return "HbO channels";
        case ScanChannelType::HbR:
            return "HbR channels";
        default:
            break;
    }
    return "channels";
}

/** Width the tile's quick controls (scale, window, filter) take on the right of the trace header, in logical units. */
constexpr double kTraceQuickControls = 400.0;

/** Width the channel type buttons of the evoked tile take at the right end of its legend, in logical units. */
constexpr double kEvokedQuickControls = 160.0;

/** Below this width the quick controls of the topography tile reach over its caption, in logical units. */
constexpr double kNarrowTopography = 380.0;

/** @return The name of a channel type in the legend of the traces, e.g. "MEG grad". */
const char* legend_name(ScanChannelType type)
{
    static constexpr std::array<const char*, 12> kNames = {"MEG grad", "MEG mag", "EEG", "EOG", "ECG", "EMG", "Stim", "HbO", "HbR", "fNIRS", "Voxel", "Misc"};
    return kNames.at(static_cast<std::size_t>(type));
}

/** @return A nice step for about @p count ticks over @p span. */
double nice_step(double span, int count)
{
    if (span <= 0.0) {
        return 1.0;
    }
    const double raw = span / std::max(1, count);
    const double magnitude = std::pow(10.0, std::floor(std::log10(raw)));
    for (const double m : {1.0, 2.0, 2.5, 5.0, 10.0}) {
        if (raw <= m * magnitude) {
            return m * magnitude;
        }
    }
    return 10.0 * magnitude;
}

/** @return The colour of a trigger code: the accent for standards, the EOG violet for the second code, lime for others. */
Color trigger_color(const Theme& t, int code)
{
    if (code == 1) {
        return t.accent_foreground;
    }
    if (code == 2 || code == 4) {
        return t.trace_color(Theme::TraceType::EOG);
    }
    if (code == 3) {
        return t.trace_color(Theme::TraceType::MEGMagnetometer);
    }
    return t.is_dark ? t.lime : t.positive;
}

/** @return Index of the response's global field power peak between @p from and @p to seconds. */
Eigen::Index gfp_peak(const ScanEvokedResponse& response, const std::vector<Eigen::Index>& rows, double from, double to)
{
    Eigen::Index best = 0;
    double bestPower = -1.0;
    for (Eigen::Index s = 0; s < response.data.cols(); ++s) {
        const double time = response.tmin + static_cast<double>(s) / std::max(1.0, response.sfreq);
        if (time < from || time > to) {
            continue;
        }
        double power = 0.0;
        for (const Eigen::Index r : rows) {
            power += response.data(r, s) * response.data(r, s);
        }
        if (power > bestPower) {
            bestPower = power;
            best = s;
        }
    }
    return best;
}

} // namespace

//=============================================================================================================
// ScanTraceView
//=============================================================================================================

ScanTraceView::ScanTraceView(const Theme& theme, const ScanStreamData& stream)
: ScanView(theme)
, m_stream(stream)
{
    m_browser.set_time_spacer(1000);
}

//=============================================================================================================

ScanTraceView::~ScanTraceView()
{
    m_composite.forget(m_browser.client());
}

//=============================================================================================================

bool ScanTraceView::live() const
{
    return !m_stream.channels().empty() && m_stream.sfreq() > 0.0;
}

//=============================================================================================================

void ScanTraceView::configure()
{
    // The measurement info of the browser from the channels of stream.info
    auto info = std::make_shared<Info>();
    info->sfreq = static_cast<float>(m_stream.sfreq());
    info->chs.reserve(m_stream.channels().size());
    info->ch_names.reserve(m_stream.channels().size());
    for (const ScanChannel& channel : m_stream.channels()) {
        ChannelInfo ch;
        ch.ch_name = channel.name;
        ch.cal = 1.f;
        ch.range = 1.f;
        ch.unit = FIFF_UNIT_V;
        switch (channel.type) {
            case ScanChannelType::Grad:
                ch.kind = FIFFV_MEG_CH;
                ch.unit = FIFF_UNIT_T_M;
                break;
            case ScanChannelType::Mag:
                ch.kind = FIFFV_MEG_CH;
                ch.unit = FIFF_UNIT_T;
                break;
            case ScanChannelType::EEG:
                ch.kind = FIFFV_EEG_CH;
                break;
            case ScanChannelType::EOG:
                ch.kind = FIFFV_EOG_CH;
                break;
            case ScanChannelType::ECG:
                ch.kind = FIFFV_ECG_CH;
                break;
            case ScanChannelType::EMG:
                ch.kind = FIFFV_EMG_CH;
                break;
            case ScanChannelType::Stim:
                ch.kind = FIFFV_STIM_CH;
                ch.unit = FIFF_UNIT_NONE;
                break;
            case ScanChannelType::HbO:
            case ScanChannelType::HbR:
            case ScanChannelType::FNIRS:
                ch.kind = FIFFV_FNIRS_CH;
                ch.unit = FIFF_UNIT_MOL;
                break;
            default:
                ch.kind = FIFFV_MISC_CH;
                break;
        }
        if (channel.bad) {
            info->bads.push_back(channel.name);
        }
        info->ch_names.push_back(channel.name);
        info->chs.push_back(std::move(ch));
    }
    info->nchan = static_cast<std::int32_t>(info->chs.size());
    m_browser.init(std::move(info));
    m_browser.set_window_size(static_cast<int>(std::lround(m_window)));
    const int stim = m_stream.index_of("STI 014") >= 0 ? m_stream.index_of("STI 014") : m_stream.first_of(ScanChannelType::Stim);
    std::map<double, Color> colors;
    for (int code = 1; code <= 32; ++code) {
        colors[code] = trigger_color(theme(), code);
    }
    m_browser.set_trigger_info(std::move(colors), stim >= 0, stim >= 0 ? m_stream.channels().at(static_cast<std::size_t>(stim)).name : std::string(), 0.5);
    m_themeApplied = false;
    apply_theme();
    apply_scale();
    apply_rows();
    m_shown = -1;
    m_offsets.resize(0);
    m_configured = true;
}

//=============================================================================================================

void ScanTraceView::apply_theme()
{
    const Theme& t = theme();
    if (m_themeApplied && m_appliedDark == t.is_dark) {
        return;
    }
    m_themeApplied = true;
    m_appliedDark = t.is_dark;
    scan_apply_trace_theme(m_browser.client(), t);
    m_browser.set_background_color(t.surface);
    std::vector<Color> colors;
    colors.reserve(m_stream.channels().size());
    for (const ScanChannel& channel : m_stream.channels()) {
        colors.push_back(t.trace_color(scan_trace_type(channel.type)));
    }
    m_browser.set_channel_colors(std::move(colors));
    std::map<double, Color> triggers;
    for (int code = 1; code <= 32; ++code) {
        triggers[code] = trigger_color(t, code);
    }
    m_browser.set_trigger_info(std::move(triggers), m_browser.source().trigger_detection_active(), m_browser.source().trigger_channel_name(), 0.5);
}

//=============================================================================================================

void ScanTraceView::apply_scale()
{
    // Half a row is the clinical default of each type over the gain
    const auto amplitude = [this](ScanChannelType type) {
        return static_cast<float>(scan_default_scale(type) / m_gain);
    };
    m_browser.set_scale_map({{FIFF_UNIT_T_M, amplitude(ScanChannelType::Grad)},
                             {FIFF_UNIT_T, amplitude(ScanChannelType::Mag)},
                             {FIFFV_EEG_CH, amplitude(ScanChannelType::EEG)},
                             {FIFFV_EOG_CH, amplitude(ScanChannelType::EOG)},
                             {FIFFV_ECG_CH, amplitude(ScanChannelType::ECG)},
                             {FIFFV_EMG_CH, amplitude(ScanChannelType::EMG)},
                             {FIFFV_FNIRS_CH, amplitude(ScanChannelType::HbO)},
                             {FIFFV_MISC_CH, amplitude(ScanChannelType::Misc)},
                             {FIFFV_STIM_CH, 5.f}});
}

//=============================================================================================================

void ScanTraceView::apply_rows()
{
    if (m_defaultRows) {
        m_rows = default_rows();
    }
    std::vector<std::string> names;
    names.reserve(m_rows.size());
    for (const int row : m_rows) {
        names.push_back(m_stream.channels().at(static_cast<std::size_t>(row)).name);
    }
    m_browser.show_channels(std::move(names));
    m_browser.set_zoom(std::min<double>(m_visible, std::max<std::size_t>(1, m_rows.size())));
}

//=============================================================================================================

std::int64_t ScanTraceView::pull()
{
    if (!live()) {
        return 0;
    }
    if (!m_configured || m_browser.source().info()->chs.size() != m_stream.channels().size() || m_stream.frames() < m_shown) {
        configure();
    }
    const std::int64_t newest = m_stream.frames();
    const auto window = static_cast<std::int64_t>(std::ceil(m_window * m_stream.sfreq()));
    const std::int64_t first = std::max({m_shown, m_stream.oldest(), newest - window});
    m_shown = newest;
    if (first >= newest) {
        return 0;
    }
    const auto channels = static_cast<Eigen::Index>(m_stream.channels().size());
    Eigen::MatrixXd block(channels, newest - first);
    // The offsets of the channels removed (a running mean over about two seconds), so each trace stays in its row.
    // Triggers keep their values
    const double alpha = 1.0 / std::max(1.0, 2.0 * m_stream.sfreq());
    if (m_offsets.size() != channels) {
        m_offsets.resize(channels);
        for (Eigen::Index c = 0; c < channels; ++c) {
            m_offsets(c) = m_stream.value(static_cast<int>(c), first);
        }
    }
    for (std::int64_t f = first; f < newest; ++f) {
        for (Eigen::Index c = 0; c < channels; ++c) {
            const double value = m_stream.value(static_cast<int>(c), f);
            if (m_stream.channels()[static_cast<std::size_t>(c)].type == ScanChannelType::Stim) {
                block(c, f - first) = value;
                continue;
            }
            m_offsets(c) += alpha * (value - m_offsets(c));
            block(c, f - first) = value - m_offsets(c);
        }
    }
    m_browser.add_data(std::span<const Eigen::MatrixXd>(&block, 1));
    return newest - first;
}

//=============================================================================================================

std::vector<int> ScanTraceView::default_rows() const
{
    const std::vector<ScanChannel>& channels = m_stream.channels();
    std::vector<int> rows;
    const auto pick = [&](ScanChannelType type, int count) {
        int taken = 0;
        for (int c = 0; c < static_cast<int>(channels.size()) && taken < count; ++c) {
            if (channels[static_cast<std::size_t>(c)].type == type) {
                rows.push_back(c);
                ++taken;
            }
        }
    };
    const bool meg = m_stream.first_of(ScanChannelType::Grad) >= 0 || m_stream.first_of(ScanChannelType::Mag) >= 0;
    if (meg) {
        pick(ScanChannelType::Grad, 10);
        pick(ScanChannelType::Mag, 4);
        pick(ScanChannelType::EEG, 6);
    } else {
        pick(ScanChannelType::EEG, 32);
        pick(ScanChannelType::HbO, 16);
        pick(ScanChannelType::HbR, 16);
        pick(ScanChannelType::FNIRS, 16);
    }
    pick(ScanChannelType::EOG, 2);
    pick(ScanChannelType::ECG, 1);
    pick(ScanChannelType::EMG, 2);
    const int stim = m_stream.index_of("STI 014") >= 0 ? m_stream.index_of("STI 014") : m_stream.first_of(ScanChannelType::Stim);
    if (stim >= 0) {
        rows.push_back(stim);
    }
    if (rows.empty()) {
        for (int c = 0; c < std::min<int>(32, static_cast<int>(channels.size())); ++c) {
            rows.push_back(c);
        }
    }
    return rows;
}

//=============================================================================================================

void ScanTraceView::set_channels(std::vector<int> channels)
{
    m_defaultRows = channels.empty();
    m_rows = std::move(channels);
    if (m_configured) {
        apply_rows();
    }
    changed();
}

//=============================================================================================================

void ScanTraceView::set_window(double seconds)
{
    m_window = std::clamp(seconds, 1.0, 60.0);
    if (m_configured) {
        // The sweep starts again with the last window of the history
        m_browser.set_window_size(static_cast<int>(std::lround(m_window)));
        m_shown = -1;
        pull();
    }
    changed();
}

//=============================================================================================================

void ScanTraceView::set_gain(double factor)
{
    m_gain = std::clamp(factor, 1.0 / 64.0, 64.0);
    if (m_configured) {
        apply_scale();
    }
    changed();
}

//=============================================================================================================

void ScanTraceView::set_visible_rows(int rows)
{
    m_visible = std::max(4, rows);
    if (m_configured) {
        apply_rows();
    }
    changed();
}

//=============================================================================================================

std::string ScanTraceView::scale_text() const
{
    const std::vector<int> rows = m_defaultRows ? default_rows() : m_rows;
    for (const int row : rows) {
        const ScanChannelType type = m_stream.channels().at(static_cast<std::size_t>(row)).type;
        if (type != ScanChannelType::Stim) {
            return scan_amplitude_text(type, scan_default_scale(type) / m_gain);
        }
    }
    return {};
}

//=============================================================================================================

std::string ScanTraceView::kind() const
{
    return "traces";
}

//=============================================================================================================

JSONObject ScanTraceView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("stream", m_stream.node());
    json.insert("frames", m_stream.frames());
    json.insert("shown", std::max<std::int64_t>(0, m_shown));
    json.insert("window", m_window);
    json.insert("scale", scale_text());
    json.insert("triggers", static_cast<std::int64_t>(m_stream.triggers().size()));
    json.insert("frozen", m_browser.frozen());
    JSONArray names;
    const std::vector<int> rows = m_defaultRows ? default_rows() : m_rows;
    for (const int row : rows) {
        names.append(m_stream.channels().at(static_cast<std::size_t>(row)).name);
    }
    json.insert("channels", names);
    return json;
}

//=============================================================================================================

void ScanTraceView::attach(RenderSurface* surface)
{
    ScanView::attach(surface);
    m_browser.client().attach(surface);
}

//=============================================================================================================

void ScanTraceView::set_text_metrics(const TextMetrics* metrics)
{
    ScanView::set_text_metrics(metrics);
    m_metrics = metrics != nullptr ? metrics : &m_approximate;
    ++m_legendRevision;
    m_browser.client().set_text_metrics(metrics);
}

//=============================================================================================================

void ScanTraceView::resize(const RenderSurfaceSize& size)
{
    ScanView::resize(size);
    // The browser below the header, where the tile's quick controls float
    RenderSurfaceSize below = size;
    below.height = std::max(1, size.height - static_cast<int>(kTraceHeader));
    below.pixel_height = std::max(1, static_cast<int>(std::lround(below.height * size.device_pixel_ratio)));
    m_browser.client().resize(below);
}

//=============================================================================================================

bool ScanTraceView::handle_pointer(const PointerEvent& event)
{
    if (!live() || (event.y < kTraceHeader && event.type == PointerEvent::Type::Press)) {
        return false;
    }
    PointerEvent moved = event;
    moved.y -= kTraceHeader;
    return m_browser.client().handle_pointer(moved);
}

//=============================================================================================================

bool ScanTraceView::handle_wheel(const WheelEvent& event)
{
    WheelEvent moved = event;
    moved.y -= kTraceHeader;
    return live() && m_browser.client().handle_wheel(moved);
}

//=============================================================================================================

bool ScanTraceView::handle_key(const KeyEvent& event)
{
    return live() && m_browser.client().handle_key(event);
}

//=============================================================================================================

bool ScanTraceView::tick(std::int64_t now_ms)
{
    return live() && m_browser.client().tick(now_ms);
}

//=============================================================================================================

std::string ScanTraceView::tooltip(double x, double y) const
{
    return live() && y >= kTraceHeader ? m_browser.client().tooltip(x, y - kTraceHeader) : std::string();
}

//=============================================================================================================

GPUFrame ScanTraceView::frame(const GPUFrameTarget& target)
{
    if (!live()) {
        return ScanView::frame(target);
    }
    if (!m_configured) {
        pull();
    }
    apply_theme();
    const double w = width() > 0.0 ? width() : target.pixel_width / std::max(target.device_pixel_ratio, 1e-3);
    const double h = height() > 0.0 ? height() : target.pixel_height / std::max(target.device_pixel_ratio, 1e-3);
    m_composite.begin(target, theme().surface);
    // The header: the colours of the channel types shown, left of the tile's quick controls
    const std::uint64_t revision = (static_cast<std::uint64_t>(m_rows.size()) << 2U) | (theme().is_dark ? 1U : 0U) | (m_legendRevision << 16U) |
        (static_cast<std::uint64_t>(std::lround(w)) << 40U);
    m_composite.add_layer("header", Rect{0.0, 0.0, w, kTraceHeader}, revision, [this, w]() {
        const Theme& t = theme();
        Canvas canvas(std::max(1.0, w), kTraceHeader, t.surface);
        canvas.set_antialiasing(true);
        const ChromePainter painter(canvas, t, *m_metrics);
        std::vector<std::pair<std::string, Color>> types;
        for (const int row : m_rows) {
            const ScanChannel& channel = m_stream.channels().at(static_cast<std::size_t>(row));
            const std::string name(legend_name(channel.type));
            if (std::ranges::none_of(types, [&name](const auto& type) { return type.first == name; })) {
                types.emplace_back(name, t.trace_color(scan_trace_type(channel.type)));
            }
        }
        const Font font = t.font(t.caption_font_size);
        double x = 14.0;
        for (const auto& [name, color] : types) {
            // The tile's quick controls sit on the right of the header
            if (x + 8.0 + painter.text_width(font, name) > w - kTraceQuickControls) {
                break;
            }
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(color));
            canvas.draw_rounded_rect(Rect{x, kTraceHeader / 2.0 - 5.0, 3.0, 10.0}, 1.5, 1.5);
            const double advance = painter.text_width(font, name);
            painter.text(Rect{x + 8.0, 0.0, advance + 4.0, kTraceHeader}, name, font, t.muted_text);
            x += advance + 24.0;
        }
        return canvas.take();
    });
    m_composite.add_client(m_browser.client(), Rect{0.0, kTraceHeader, w, std::max(1.0, h - kTraceHeader)});
    return m_composite.finish();
}

//=============================================================================================================

const GPUResources& ScanTraceView::resources() const
{
    return live() && m_configured ? m_composite.resources() : ScanView::resources();
}

//=============================================================================================================

void ScanTraceView::paint(Canvas& /*canvas*/, const Rect& area, const ChromePainter& painter)
{
    scan_draw_empty(painter, area, Icon::Wave, "Waiting for data", "The traces appear when the acquisition runs.");
}

//=============================================================================================================
// ScanSpectrumView
//=============================================================================================================

ScanSpectrumView::ScanSpectrumView(const Theme& theme, const ScanStreamData& stream)
: ScanView(theme)
, m_stream(stream)
{
}

//=============================================================================================================

void ScanSpectrumView::set_line_frequency(double hz)
{
    m_lineHz = hz;
    changed();
}

//=============================================================================================================

void ScanSpectrumView::compute() const
{
    if (m_computed == m_stream.revision() + 1) {
        return;
    }
    m_computed = m_stream.revision() + 1;
    m_curves.clear();
    m_freqs.clear();
    const double sfreq = m_stream.sfreq();
    const std::int64_t available = m_stream.frames() - m_stream.oldest();
    int nfft = 64;
    while (nfft * 2 <= std::min<double>(4096.0, sfreq) && nfft * 2 <= available) {
        nfft *= 2;
    }
    if (sfreq <= 0.0 || available < nfft || nfft < 64) {
        return;
    }
    const int segments = std::max(1, static_cast<int>(std::min<std::int64_t>(8, (available - nfft) / (nfft / 2) + 1)));
    std::vector<double> window(static_cast<std::size_t>(nfft));
    double windowPower = 0.0;
    for (int i = 0; i < nfft; ++i) {
        window[static_cast<std::size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / (nfft - 1));
        windowPower += window[static_cast<std::size_t>(i)] * window[static_cast<std::size_t>(i)];
    }
    const int bins = nfft / 2 + 1;
    m_freqs.resize(static_cast<std::size_t>(bins));
    for (int k = 0; k < bins; ++k) {
        m_freqs[static_cast<std::size_t>(k)] = k * sfreq / nfft;
    }
    Eigen::FFT<double> fft;
    std::vector<double> segment(static_cast<std::size_t>(nfft));
    std::vector<std::complex<double>> spectrum;
    const std::int64_t newest = m_stream.frames() - 1;
    for (const ScanChannelType type : {ScanChannelType::Grad, ScanChannelType::Mag, ScanChannelType::EEG, ScanChannelType::HbO, ScanChannelType::HbR}) {
        Curve curve;
        curve.type = type;
        curve.mean.assign(static_cast<std::size_t>(bins), 0.0);
        const double scale = scan_default_scale(type);
        int used = 0;
        for (int c = 0; c < static_cast<int>(m_stream.channels().size()) && used < 48; ++c) {
            const ScanChannel& channel = m_stream.channels()[static_cast<std::size_t>(c)];
            if (channel.type != type || channel.bad) {
                continue;
            }
            std::vector<double> psd(static_cast<std::size_t>(bins), 0.0);
            for (int s = 0; s < segments; ++s) {
                const std::int64_t start = newest - nfft + 1 - static_cast<std::int64_t>(s) * (nfft / 2);
                double mean = 0.0;
                for (int i = 0; i < nfft; ++i) {
                    mean += m_stream.value(c, start + i);
                }
                mean /= nfft;
                for (int i = 0; i < nfft; ++i) {
                    segment[static_cast<std::size_t>(i)] = (m_stream.value(c, start + i) - mean) / scale * window[static_cast<std::size_t>(i)];
                }
                fft.fwd(spectrum, segment);
                for (int k = 0; k < bins; ++k) {
                    psd[static_cast<std::size_t>(k)] += std::norm(spectrum[static_cast<std::size_t>(k)]) / (windowPower * sfreq * segments);
                }
            }
            for (int k = 0; k < bins; ++k) {
                const double db = 10.0 * std::log10(std::max(psd[static_cast<std::size_t>(k)], 1e-20));
                psd[static_cast<std::size_t>(k)] = db;
                curve.mean[static_cast<std::size_t>(k)] += db;
            }
            curve.channels.push_back(std::move(psd));
            ++used;
        }
        if (used > 0) {
            for (double& v : curve.mean) {
                v /= used;
            }
            m_curves.push_back(std::move(curve));
        }
    }
}

//=============================================================================================================

std::optional<double> ScanSpectrumView::line_noise_db(ScanChannelType type) const
{
    compute();
    for (const Curve& curve : m_curves) {
        if (curve.type != type || m_freqs.size() < 4) {
            continue;
        }
        std::vector<double> band;
        double line = -1e9;
        for (std::size_t k = 0; k < m_freqs.size(); ++k) {
            if (m_freqs[k] >= 1.0 && m_freqs[k] <= 45.0) {
                band.push_back(curve.mean[k]);
            }
            if (std::abs(m_freqs[k] - m_lineHz) <= 1.0) {
                line = std::max(line, curve.mean[k]);
            }
        }
        if (band.empty() || line < -1e8) {
            return std::nullopt;
        }
        std::ranges::nth_element(band, band.begin() + static_cast<std::ptrdiff_t>(band.size() / 2));
        return line - band[band.size() / 2];
    }
    return std::nullopt;
}

//=============================================================================================================

std::string ScanSpectrumView::kind() const
{
    return "spectrum";
}

//=============================================================================================================

JSONObject ScanSpectrumView::inspect() const
{
    compute();
    JSONObject json = ScanView::inspect();
    json.insert("stream", m_stream.node());
    json.insert("bins", static_cast<std::int64_t>(m_freqs.size()));
    JSONArray types;
    for (const Curve& curve : m_curves) {
        types.append(type_name(curve.type));
    }
    json.insert("types", types);
    return json;
}

//=============================================================================================================

void ScanSpectrumView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    compute();
    if (m_curves.empty()) {
        scan_draw_empty(painter, area, Icon::Wave, "Collecting data", "The spectrum appears after a few seconds of acquisition.");
        return;
    }
    const Rect plot{area.x + 64.0, area.y + 48.0, area.width - 84.0, area.height - 84.0};
    if (plot.width < 40.0 || plot.height < 40.0) {
        return;
    }
    const double fmax = std::min(m_freqs.back(), std::max(60.0, m_lineHz * 1.3));
    double lo = 1e9;
    double hi = -1e9;
    for (const Curve& curve : m_curves) {
        for (std::size_t k = 1; k < m_freqs.size() && m_freqs[k] <= fmax; ++k) {
            lo = std::min(lo, curve.mean[k]);
            hi = std::max(hi, curve.mean[k]);
        }
    }
    lo = std::floor((lo - 6.0) / 10.0) * 10.0;
    hi = std::ceil((hi + 3.0) / 10.0) * 10.0;
    const auto x_of = [&](double f) {
        return plot.x + f / fmax * plot.width;
    };
    const auto y_of = [&](double db) {
        return plot.bottom() - (db - lo) / std::max(1.0, hi - lo) * plot.height;
    };
    const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
    const double fstep = nice_step(fmax, 6);
    for (int k = 0; k * fstep <= fmax + 1e-9; ++k) {
        const double f = k * fstep;
        const double x = std::round(x_of(f)) + 0.5;
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({x, plot.y}, {x, plot.bottom()});
        painter.text(Rect{x - 30.0, plot.bottom() + 6.0, 60.0, 14.0}, std::format("{:.0f}", f) + (f + fstep > fmax ? " Hz" : ""), tickFont, t.subtle_text, Align::Center);
    }
    const double dbstep = nice_step(hi - lo, 5);
    for (int k = 0; lo + k * dbstep <= hi + 1e-9; ++k) {
        const double db = lo + k * dbstep;
        const double y = std::round(y_of(db)) + 0.5;
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({plot.x, y}, {plot.right(), y});
        painter.text(Rect{area.x + 4.0, y - 7.0, 54.0, 14.0}, std::format("{:.0f}", db), tickFont, t.subtle_text, Align::Right | Align::VCenter);
    }
    painter.text(Rect{area.x + 4.0, plot.y - 22.0, 54.0, 14.0}, "dB", tickFont, t.subtle_text, Align::Right | Align::VCenter);
    // Line frequency
    Pen dashed{with_alpha(t.alarm_medium, 200), 1.0};
    dashed.style = LineStyle::Dash;
    canvas.set_pen(dashed);
    canvas.draw_line({x_of(m_lineHz), plot.y}, {x_of(m_lineHz), plot.bottom()});
    painter.text(Rect{x_of(m_lineHz) + 4.0, plot.y + 2.0, 80.0, 14.0}, std::format("{:.0f} Hz line", m_lineHz), t.font(t.caption_font_size - 0.5),
                 t.is_dark ? t.alarm_medium : t.warning);
    canvas.save();
    canvas.clip_rect(plot);
    double legendX = plot.x + 8.0;
    for (const Curve& curve : m_curves) {
        const Color color = t.trace_color(scan_trace_type(curve.type));
        std::vector<Point> line;
        line.reserve(m_freqs.size());
        for (const std::vector<double>& channel : curve.channels) {
            line.clear();
            for (std::size_t k = 1; k < m_freqs.size() && m_freqs[k] <= fmax; ++k) {
                line.push_back({x_of(m_freqs[k]), y_of(channel[k])});
            }
            canvas.set_pen(Pen{with_alpha(color, t.is_dark ? 40 : 34), 0.8});
            canvas.draw_polyline(line);
        }
        line.clear();
        for (std::size_t k = 1; k < m_freqs.size() && m_freqs[k] <= fmax; ++k) {
            line.push_back({x_of(m_freqs[k]), y_of(curve.mean[k])});
        }
        canvas.set_pen(scan_round_pen(color, 2.0));
        canvas.draw_polyline(line);
    }
    canvas.restore();
    for (const Curve& curve : m_curves) {
        const Color color = t.trace_color(scan_trace_type(curve.type));
        canvas.set_pen(scan_round_pen(color, 2.2));
        canvas.draw_line({legendX, plot.y - 15.0}, {legendX + 14.0, plot.y - 15.0});
        const std::string label = std::format("{} {}", curve.channels.size(), type_name(curve.type));
        painter.text(Rect{legendX + 20.0, plot.y - 22.0, 200.0, 14.0}, label, t.font(t.caption_font_size), t.muted_text);
        legendX += painter.text_width(t.font(t.caption_font_size), label) + 44.0;
    }
}

//=============================================================================================================
// ScanEvokedView
//=============================================================================================================

ScanEvokedView::ScanEvokedView(const Theme& theme, const ScanStreamData& stream)
: ScanView(theme)
, m_stream(stream)
{
}

//=============================================================================================================

void ScanEvokedView::set_result(std::shared_ptr<const ScanResultData> result, int condition)
{
    m_result = std::move(result);
    m_condition = condition;
    if (m_result && rows_of(m_type).empty()) {
        for (const ScanChannelType type : {ScanChannelType::Grad, ScanChannelType::Mag, ScanChannelType::EEG}) {
            if (!rows_of(type).empty()) {
                m_type = type;
                break;
            }
        }
    }
    changed();
}

//=============================================================================================================

void ScanEvokedView::set_mode(Mode mode)
{
    m_mode = mode;
    changed();
}

//=============================================================================================================

void ScanEvokedView::set_sensor_type(ScanChannelType type)
{
    m_type = type;
    changed();
}

//=============================================================================================================

int ScanEvokedView::averages() const
{
    if (!m_result || m_condition < 0 || m_condition >= static_cast<int>(m_result->evoked.size())) {
        return 0;
    }
    return m_result->evoked[static_cast<std::size_t>(m_condition)].nave;
}

//=============================================================================================================

std::string ScanEvokedView::condition_name() const
{
    if (!m_result || m_condition < 0 || m_condition >= static_cast<int>(m_result->evoked.size())) {
        return {};
    }
    return m_result->evoked[static_cast<std::size_t>(m_condition)].comment;
}

//=============================================================================================================

std::vector<int> ScanEvokedView::rows_of(ScanChannelType type) const
{
    std::vector<int> rows;
    if (!m_result) {
        return rows;
    }
    for (int r = 0; r < static_cast<int>(m_result->channels.size()); ++r) {
        const int c = m_stream.index_of(m_result->channels[static_cast<std::size_t>(r)]);
        if (c >= 0 && m_stream.channels()[static_cast<std::size_t>(c)].type == type && !m_stream.channels()[static_cast<std::size_t>(c)].bad) {
            rows.push_back(r);
        }
    }
    return rows;
}

//=============================================================================================================

std::string ScanEvokedView::kind() const
{
    return m_mode == Mode::Butterfly ? "butterfly" : "layout";
}

//=============================================================================================================

JSONObject ScanEvokedView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("condition", condition_name());
    json.insert("averages", averages());
    json.insert("sensors", type_name(m_type));
    return json;
}

//=============================================================================================================

void ScanEvokedView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    if (!m_result || m_condition >= static_cast<int>(m_result->evoked.size()) || m_result->evoked[static_cast<std::size_t>(m_condition)].data.cols() < 2) {
        scan_draw_empty(painter, area, Icon::Activity, "No average yet", "The response appears with the first accepted epoch of this condition.");
        return;
    }
    const ScanEvokedResponse& response = m_result->evoked[static_cast<std::size_t>(m_condition)];
    if (response.nave <= 0) {
        scan_draw_empty(painter, area, Icon::Activity, "No average yet", "Waiting for the first accepted epoch of this condition.");
        return;
    }
    if (m_mode == Mode::Butterfly) {
        paint_butterfly(canvas, area, painter, response);
    } else {
        paint_layout(canvas, area, painter, response);
    }
}

//=============================================================================================================

void ScanEvokedView::paint_butterfly(Canvas& canvas, const Rect& area, const ChromePainter& painter, const ScanEvokedResponse& response)
{
    const Theme& t = theme();
    const std::vector<int> rows = rows_of(m_type);
    const Rect plot{area.x + 58.0, area.y + 58.0, area.width - 78.0, area.height - 90.0};
    if (rows.empty() || plot.width < 40.0 || plot.height < 40.0) {
        scan_draw_empty(painter, area, Icon::Activity, "No channels of this type", "Choose another sensor type.");
        return;
    }
    const auto [factor, unit] = display_unit(m_type);
    const Eigen::Index samples = response.data.cols();
    const double t0 = response.tmin;
    const double t1 = response.tmin + static_cast<double>(samples - 1) / std::max(1.0, response.sfreq);
    double peak = 1.0;
    for (const int r : rows) {
        peak = std::max(peak, response.data.row(r).cwiseAbs().maxCoeff() * factor);
    }
    const double step = nice_step(peak, 2);
    const double range = std::ceil(peak / step) * step;
    const auto x_of = [&](double time) {
        return plot.x + (time - t0) / (t1 - t0) * plot.width;
    };
    const auto y_of = [&](double v) {
        return plot.center().y - v / range * plot.height / 2.0;
    };
    // Baseline before the stimulus, grid, axes
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(t.surface_sunken));
    canvas.draw_rect(Rect{plot.x, plot.y, std::max(0.0, x_of(0.0) - plot.x), plot.height});
    const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
    const double tstep = nice_step((t1 - t0) * 1000.0, 6);
    const double firstTick = std::ceil(t0 * 1000.0 / tstep) * tstep;
    for (int k = 0; firstTick + k * tstep <= t1 * 1000.0 + 1e-6; ++k) {
        const double ms = firstTick + k * tstep;
        const double x = std::round(x_of(ms / 1000.0)) + 0.5;
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({x, plot.y}, {x, plot.bottom()});
        painter.text(Rect{x - 30.0, plot.bottom() + 6.0, 60.0, 14.0}, std::format("{:.0f}", ms) + (ms + tstep > t1 * 1000.0 ? " ms" : ""), tickFont, t.subtle_text, Align::Center);
    }
    for (int k = -2; k <= 2; ++k) {
        const double v = range * k / 2.0;
        const double y = std::round(y_of(v)) + 0.5;
        canvas.set_pen(Pen{k == 0 ? t.border_strong : t.separator, 1.0});
        canvas.draw_line({plot.x, y}, {plot.right(), y});
        if (k > -2) {
            painter.text(Rect{area.x + 2.0, y - 7.0, 50.0, 14.0}, std::format("{:.0f}", v), tickFont, t.subtle_text, Align::Right | Align::VCenter);
        }
    }
    painter.text(Rect{area.x + 2.0, plot.bottom() - 7.0, 50.0, 14.0}, unit, tickFont, t.subtle_text, Align::Right | Align::VCenter);
    Pen stim{t.accent_foreground, 1.2};
    stim.style = LineStyle::Dash;
    canvas.set_pen(stim);
    canvas.draw_line({x_of(0.0), plot.y}, {x_of(0.0), plot.bottom()});

    canvas.save();
    canvas.clip_rect(plot);
    const Color traceColor = t.trace_color(scan_trace_type(m_type));
    std::vector<double> gfp(static_cast<std::size_t>(samples), 0.0);
    std::vector<Point> line;
    line.reserve(static_cast<std::size_t>(samples));
    for (const int r : rows) {
        line.clear();
        for (Eigen::Index s = 0; s < samples; ++s) {
            const double v = response.data(r, s) * factor;
            line.push_back({x_of(t0 + static_cast<double>(s) / response.sfreq), y_of(v)});
            gfp[static_cast<std::size_t>(s)] += v * v;
        }
        canvas.set_pen(Pen{with_alpha(traceColor, t.is_dark ? 70 : 64), 0.8});
        canvas.draw_polyline(line);
    }
    line.clear();
    std::size_t best = 0;
    for (std::size_t s = 0; s < gfp.size(); ++s) {
        gfp[s] = std::sqrt(gfp[s] / static_cast<double>(rows.size()));
        const double time = t0 + static_cast<double>(s) / response.sfreq;
        line.push_back({x_of(time), y_of(gfp[s] * 2.2)});
        if (time > 0.04 && time < 0.3 && gfp[s] > gfp[best]) {
            best = s;
        }
    }
    canvas.set_pen(scan_round_pen(t.is_dark ? t.ice : t.accent, 2.2));
    canvas.draw_polyline(line);
    canvas.restore();

    if (best > 0) {
        const double time = t0 + static_cast<double>(best) / response.sfreq;
        const double px = x_of(time);
        const double py = y_of(gfp[best] * 2.2);
        canvas.set_pen(Pen{with_alpha(t.ice, 220), 1.0});
        canvas.draw_line({px, plot.y}, {px, plot.bottom()});
        canvas.set_pen(Pen{t.surface, 2.0});
        canvas.set_brush(Brush::solid(t.is_dark ? t.ice : t.accent));
        canvas.draw_ellipse({px, py}, 5.0, 5.0);
        const std::string label = std::format("Peak  {:.0f} ms", time * 1000.0);
        const Font font = t.font(t.caption_font_size + 0.5, true);
        const double w = painter.text_width(font, label) + 16.0;
        const Rect chip{std::min(px + 10.0, plot.right() - w), std::max(plot.y + 2.0, py - 30.0), w, 22.0};
        painter.surface(chip, 6.0, t.surface_raised, t.border, Theme::Elevation::Raised);
        painter.text(chip, label, font, t.text, Align::Center);
    }
    const std::string legend = std::format("{} {}  \xC2\xB7  {} averages", rows.size(), type_name(m_type), response.nave);
    const double ly = plot.y - 34.0;
    canvas.set_pen(scan_round_pen(t.is_dark ? t.ice : t.accent, 2.2));
    canvas.draw_line({plot.x + 12.0, ly + 7.0}, {plot.x + 26.0, ly + 7.0});
    painter.text(Rect{plot.x + 32.0, ly, 40.0, 14.0}, "GFP", t.font(t.caption_font_size, true), t.muted_text);
    // The tile's channel type buttons sit at the right end of the legend's line
    const double room = std::max(0.0, plot.width - 64.0 - kEvokedQuickControls);
    painter.text(Rect{plot.x + 64.0, ly, room, 14.0}, painter.elided(legend, t.font(t.caption_font_size), room), t.font(t.caption_font_size), t.subtle_text);
}

//=============================================================================================================

void ScanEvokedView::paint_layout(Canvas& canvas, const Rect& area, const ChromePainter& painter, const ScanEvokedResponse& response)
{
    const Theme& t = theme();
    const std::vector<int> rows = rows_of(m_type);
    std::vector<Eigen::Vector3f> positions;
    std::vector<int> placed;
    for (const int r : rows) {
        const int c = m_stream.index_of(m_result->channels[static_cast<std::size_t>(r)]);
        if (m_stream.channels()[static_cast<std::size_t>(c)].has_position) {
            positions.push_back(m_stream.channels()[static_cast<std::size_t>(c)].position);
            placed.push_back(r);
        }
    }
    if (placed.empty()) {
        scan_draw_empty(painter, area, Icon::Grid, "No sensor positions", "The layout needs the sensor positions of the measurement.");
        return;
    }
    const std::vector<Point> plane = scan_head_plane(positions);
    double radius = 1e-6;
    for (const Point& p : plane) {
        radius = std::max(radius, std::hypot(p.x, p.y));
    }
    const double size = std::min(area.width - 40.0, area.height - 40.0);
    const Point c{area.center().x, area.center().y + 6.0};
    const double r = size / 2.0;
    scan_draw_head(canvas, c, r, t.is_dark ? t.border_strong : t.border, t.surface_sunken);
    const auto [factor, unit] = display_unit(m_type);
    double peak = 1e-12;
    for (const int row : placed) {
        peak = std::max(peak, response.data.row(row).cwiseAbs().maxCoeff() * factor);
    }
    const double cellW = std::clamp(size / 13.0, 18.0, 64.0);
    const double cellH = cellW * 0.62;
    const Color color = t.trace_color(scan_trace_type(m_type));
    std::vector<Point> line;
    line.reserve(static_cast<std::size_t>(response.data.cols()));
    for (std::size_t i = 0; i < placed.size(); ++i) {
        const Point q{c.x + plane[i].x / radius * r * 0.86, c.y - plane[i].y / radius * r * 0.86};
        const Rect box{q.x - cellW / 2.0, q.y - cellH / 2.0, cellW, cellH};
        canvas.set_pen(Pen{with_alpha(t.border, 160), 0.6});
        canvas.set_brush(Brush{});
        canvas.draw_line({box.x, box.center().y}, {box.right(), box.center().y});
        line.clear();
        for (Eigen::Index s = 0; s < response.data.cols(); ++s) {
            line.push_back({box.x + box.width * static_cast<double>(s) / static_cast<double>(response.data.cols() - 1),
                            box.center().y - response.data(placed[i], s) * factor / peak * cellH / 2.0});
        }
        canvas.set_pen(Pen{color, 0.9});
        canvas.draw_polyline(line);
    }
    painter.text(Rect{area.x + 14.0, area.y + 10.0, area.width - 28.0, 16.0}, std::format("{} {} \xC2\xB7 \xC2\xB1{:.0f} {}", placed.size(), type_name(m_type), peak, unit),
                 t.font(t.caption_font_size), t.subtle_text);
}

//=============================================================================================================
// ScanTopographyView
//=============================================================================================================

ScanTopographyView::ScanTopographyView(const Theme& theme, const ScanStreamData& stream)
: ScanView(theme)
, m_stream(stream)
{
}

//=============================================================================================================

void ScanTopographyView::set_result(std::shared_ptr<const ScanResultData> result, int condition)
{
    m_result = std::move(result);
    m_condition = condition;
    changed();
}

//=============================================================================================================

void ScanTopographyView::set_sensor_type(ScanChannelType type)
{
    m_type = type;
    changed();
}

//=============================================================================================================

std::string ScanTopographyView::kind() const
{
    return "topography";
}

//=============================================================================================================

JSONObject ScanTopographyView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("latency_ms", m_latency * 1000.0);
    json.insert("sensors", type_name(m_type));
    return json;
}

//=============================================================================================================

void ScanTopographyView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    if (!m_result || m_condition >= static_cast<int>(m_result->evoked.size()) || m_result->evoked[static_cast<std::size_t>(m_condition)].nave <= 0) {
        scan_draw_empty(painter, area, Icon::Topomap, "No average yet", "The field map appears with the first average.");
        return;
    }
    const ScanEvokedResponse& response = m_result->evoked[static_cast<std::size_t>(m_condition)];
    ScanChannelType type = m_type;
    std::vector<Eigen::Index> rows;
    std::vector<Eigen::Vector3f> positions;
    for (int attempt = 0; attempt < 3 && rows.empty(); ++attempt) {
        for (Eigen::Index r = 0; r < static_cast<Eigen::Index>(m_result->channels.size()); ++r) {
            const int c = m_stream.index_of(m_result->channels[static_cast<std::size_t>(r)]);
            if (c >= 0 && m_stream.channels()[static_cast<std::size_t>(c)].type == type && m_stream.channels()[static_cast<std::size_t>(c)].has_position &&
                !m_stream.channels()[static_cast<std::size_t>(c)].bad) {
                rows.push_back(r);
                positions.push_back(m_stream.channels()[static_cast<std::size_t>(c)].position);
            }
        }
        if (rows.size() < 4) {
            rows.clear();
            positions.clear();
            type = attempt == 0 ? ScanChannelType::EEG : ScanChannelType::Grad;
        }
    }
    if (rows.size() < 4) {
        scan_draw_empty(painter, area, Icon::Topomap, "No sensor positions", "The map needs at least four sensors with positions.");
        return;
    }
    const Eigen::Index peak = gfp_peak(response, rows, 0.04, 0.3);
    m_latency = response.tmin + static_cast<double>(peak) / std::max(1.0, response.sfreq);
    std::vector<Point> plane = scan_head_plane(positions);
    double radius = 0.0;
    for (const Point& p : plane) {
        radius = std::max(radius, std::hypot(p.x, p.y));
    }
    radius *= 1.08;
    std::vector<double> values;
    values.reserve(rows.size());
    const auto [factor, unit] = display_unit(type);
    double extreme = 1e-12;
    for (const Eigen::Index r : rows) {
        values.push_back(response.data(r, peak) * factor);
        extreme = std::max(extreme, std::abs(values.back()));
    }
    // In a narrow tile the quick controls of the tile cover the top: the caption moves below them
    const double top = area.width < kNarrowTopography ? 38.0 : 0.0;
    const double size = std::min(area.width - 60.0, area.height - 120.0 - top);
    if (size < 40.0) {
        return;
    }
    const Rect head{area.x + std::round((area.width - size) / 2.0), area.y + top + 40.0 + std::round((area.height - 120.0 - top - size) / 2.0), size, size};
    const Point c = head.center();
    const double r = size / 2.0 - 8.0;
    TopoInterpolator interpolator(plane, Point{0.0, 0.0}, radius);
    interpolator.set_values(values);
    constexpr int kCells = 128;
    const std::vector<double> grid = interpolator.grid(-radius, radius, -radius, radius, kCells, kCells);
    auto image = std::make_shared<Image>(Image::transparent(kCells, kCells));
    for (int y = 0; y < kCells; ++y) {
        for (int x = 0; x < kCells; ++x) {
            const double px = -1.0 + 2.0 * (x + 0.5) / kCells;
            const double py = 1.0 - 2.0 * (y + 0.5) / kCells;
            if (px * px + py * py > 1.0) {
                continue;
            }
            const double v = grid[static_cast<std::size_t>(kCells - 1 - y) * kCells + static_cast<std::size_t>(x)];
            if (std::isfinite(v)) {
                image->set_pixel(x, y, scan_diverging_color(v / extreme, t.is_dark));
            }
        }
    }
    canvas.draw_image(Rect{c.x - r, c.y - r, 2.0 * r, 2.0 * r}, image, true);
    scan_draw_head(canvas, c, r, t.is_dark ? t.muted_text : t.text, Color::transparent());
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(with_alpha(t.is_dark ? t.muted_text : t.text, 110)));
    for (const Point& p : plane) {
        canvas.draw_ellipse({c.x + p.x / radius * r, c.y - p.y / radius * r}, 1.3, 1.3);
    }
    const double barWidth = std::min(220.0, area.width - 140.0);
    const Rect bar{area.x + std::round((area.width - barWidth) / 2.0), head.bottom() + 30.0, barWidth, 8.0};
    constexpr int kSteps = 64;
    canvas.set_pen(Pen::none());
    for (int k = 0; k < kSteps; ++k) {
        canvas.set_brush(Brush::solid(scan_diverging_color(2.0 * static_cast<double>(k) / (kSteps - 1) - 1.0, t.is_dark)));
        canvas.draw_rect(Rect{bar.x + bar.width * k / kSteps, bar.y, bar.width / kSteps + 0.6, bar.height});
    }
    canvas.set_brush(Brush{});
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.draw_rect(bar);
    const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
    painter.text(Rect{bar.x - 70.0, bar.y - 4.0, 64.0, 16.0}, std::format("{:+.0f}", -extreme), tickFont, t.subtle_text, Align::Right | Align::VCenter);
    painter.text(Rect{bar.right() + 6.0, bar.y - 4.0, 90.0, 16.0}, std::format("{:+.0f} {}", extreme, unit), tickFont, t.subtle_text);
    painter.text(Rect{area.x + 14.0, area.y + top + 10.0, 200.0, 18.0}, std::format("{:.0f} ms", m_latency * 1000.0), t.mono_font(t.font_size), t.text);
    std::string name = type_name(type);
    name.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(name.front())));
    painter.text(Rect{area.x + 14.0, area.y + top + 28.0, 200.0, 16.0}, name, t.font(t.caption_font_size), t.subtle_text);
}

//=============================================================================================================
// ScanCovarianceView
//=============================================================================================================

ScanCovarianceView::ScanCovarianceView(const Theme& theme)
: ScanView(theme)
{
}

//=============================================================================================================

void ScanCovarianceView::set_result(std::shared_ptr<const ScanResultData> result)
{
    m_result = std::move(result);
    changed();
}

//=============================================================================================================

std::string ScanCovarianceView::kind() const
{
    return "covariance";
}

//=============================================================================================================

JSONObject ScanCovarianceView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("channels", m_result ? static_cast<std::int64_t>(m_result->matrix.rows()) : 0);
    json.insert("nfree", m_result ? m_result->scalars["nfree"].to_integer(0) : 0);
    return json;
}

//=============================================================================================================

void ScanCovarianceView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    if (!m_result || m_result->matrix.rows() < 2 || m_result->matrix.rows() != m_result->matrix.cols()) {
        scan_draw_empty(painter, area, Icon::Grid, "No covariance yet", "The running covariance is published every second while data arrive.");
        return;
    }
    const Eigen::MatrixXd& cov = m_result->matrix;
    const auto n = static_cast<int>(cov.rows());
    const std::uint64_t version = static_cast<std::uint64_t>(m_result->scalars["version"].to_integer(0)) + 1;
    if (!m_image || m_imageVersion != version || (m_image->width != n)) {
        m_image = std::make_shared<Image>(Image::transparent(n, n));
        const Eigen::VectorXd sd = cov.diagonal().cwiseAbs().cwiseSqrt();
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                const double denominator = sd(i) * sd(j);
                const double rho = denominator > 0.0 ? cov(i, j) / denominator : 0.0;
                m_image->set_pixel(j, i, scan_diverging_color(rho, t.is_dark));
            }
        }
        m_imageVersion = version;
    }
    const double size = std::min(area.width - 48.0, area.height - 84.0);
    if (size < 40.0) {
        return;
    }
    const Rect target{area.x + std::round((area.width - size) / 2.0), area.y + 44.0, size, size};
    canvas.draw_image(target, m_image, false);
    canvas.set_brush(Brush{});
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.draw_rect(target);
    painter.text(Rect{area.x + 14.0, area.y + 12.0, area.width - 28.0, 18.0},
                 std::format("{} channels  \xC2\xB7  {} samples", n, m_result->scalars["nfree"].to_integer(0)), t.font(t.caption_font_size), t.muted_text);
    const double barWidth = std::min(200.0, area.width - 140.0);
    const Rect bar{area.x + std::round((area.width - barWidth) / 2.0), target.bottom() + 16.0, barWidth, 8.0};
    constexpr int kSteps = 48;
    canvas.set_pen(Pen::none());
    for (int k = 0; k < kSteps; ++k) {
        canvas.set_brush(Brush::solid(scan_diverging_color(2.0 * static_cast<double>(k) / (kSteps - 1) - 1.0, t.is_dark)));
        canvas.draw_rect(Rect{bar.x + bar.width * k / kSteps, bar.y, bar.width / kSteps + 0.6, bar.height});
    }
    const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
    painter.text(Rect{bar.x - 56.0, bar.y - 4.0, 50.0, 16.0}, "\xE2\x88\x92"
                                                              "1",
                 tickFont, t.subtle_text, Align::Right | Align::VCenter);
    painter.text(Rect{bar.right() + 6.0, bar.y - 4.0, 50.0, 16.0}, "+1", tickFont, t.subtle_text);
    painter.text(Rect{bar.x, bar.bottom() + 2.0, bar.width, 14.0}, "correlation", t.font(t.caption_font_size), t.subtle_text, Align::Center);
}
