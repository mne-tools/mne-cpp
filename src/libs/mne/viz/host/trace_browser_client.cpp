//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     trace_browser_client.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of TraceBrowserClient.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "trace_browser_client.h"
#include "../figures/canvas.h"
#include "../figures/text_metrics.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <string>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATIC HELPERS
//=============================================================================================================

namespace
{

// Full-screen quad as a triangle strip: (x, y) in clip space, (u, v) with v = 0 at the top of the texture
constexpr std::array<float, 16> kQuad = {-1.f, -1.f, 0.f, 1.f, -1.f, 1.f, 0.f, 0.f, 1.f, -1.f, 1.f, 1.f, 1.f, 1.f, 1.f, 0.f};

constexpr double kStripWidth = 5.0;     // type colour strip at the left of a label
constexpr double kGripWidth = 12.0;     // a drag that starts this close to the left edge moves the channel
constexpr double kBadBadgeWidth = 28.0; // the "BAD" badge in the top-right corner of a label
constexpr double kBadBadgeHeight = 11.0;
constexpr double kDragThreshold = 4.0;
constexpr double kMajorTick = 10.0;
constexpr double kMinorTick = 5.0;
constexpr double kLabelGap = 3.0;


Font font_of(double pixel_size, bool bold = false)
{
    Font font;
    font.pixel_size = pixel_size;
    font.bold = bold;
    return font;
}

/** @return The type of a channel as the label column shows it: "grad", "mag", "eeg", "eog", "stim". */
std::string short_type(const std::string& type_label)
{
    const std::size_t space = type_label.rfind(' ');
    std::string type = space == std::string::npos ? type_label : type_label.substr(space + 1);
    std::ranges::transform(type, type.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return type;
}

Color with_alpha(Color color, std::uint8_t alpha)
{
    color.a = alpha;
    return color;
}

void line(Canvas& canvas, Point from, Point to, Color color, double width = 1.0)
{
    Pen pen{color};
    pen.width = width;
    pen.cap = LineCap::Flat;
    canvas.set_pen(pen);
    canvas.draw_line(from, to);
}

void text(Canvas& canvas, const Rect& box, Align align, std::string_view label, const Font& font, Color color)
{
    canvas.set_font(font);
    canvas.set_pen(color);
    canvas.draw_text(box, align, label);
}

void rounded(Canvas& canvas, const Rect& rect, double radius, Color fill)
{
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(fill));
    canvas.draw_rounded_rect(rect, radius, radius);
    canvas.set_brush(Brush{});
}

// Shortens UTF-8 text with "..." until it fits
std::string elided(const TextMetrics& metrics, const Font& font, std::string label, double width)
{
    if (metrics.advance(font, label) <= width) {
        return label;
    }
    while (!label.empty()) {
        label.pop_back();
        while (!label.empty() && (static_cast<unsigned char>(label.back()) & 0xC0) == 0x80) {
            label.pop_back();
        }
        if (metrics.advance(font, label + "...") <= width) {
            return label + "...";
        }
    }
    return label;
}

GPURect to_pixels(const Rect& rect, double scale)
{
    const auto x0 = static_cast<int>(std::lround(rect.x * scale));
    const auto y0 = static_cast<int>(std::lround(rect.y * scale));
    const auto x1 = static_cast<int>(std::lround(rect.right() * scale));
    const auto y1 = static_cast<int>(std::lround(rect.bottom() * scale));
    return {x0, y0, std::max(x1 - x0, 0), std::max(y1 - y0, 0)};
}

// A lane of the butterfly mode as the labels show it
struct TypeLane
{
    std::string type;
    Color color;
    int count = 0;
};

std::vector<TypeLane> type_lanes(const TraceSource& source)
{
    std::vector<TypeLane> lanes;
    const int count = source.channel_count();
    for (int index = 0; index < count; ++index) {
        const std::optional<TraceSource::Channel> ch = source.channel(index);
        if (!ch) {
            continue;
        }
        const auto it = std::ranges::find(lanes, ch->type_label, &TypeLane::type);
        if (it != lanes.end()) {
            ++it->count;
        } else {
            lanes.push_back({ch->type_label, ch->color, 1});
        }
    }
    return lanes;
}

} // namespace

//=============================================================================================================
// FORWARD SURFACE
//=============================================================================================================

/**
 * The surface of the trace area: forwards frame requests, cursors and the clock to the browser's surface.
 */
class TraceBrowserClient::ForwardSurface : public RenderSurface
{
public:
    explicit ForwardSurface(const TraceBrowserClient& owner)
    : m_owner(owner)
    {
    }

    void request_update() override
    {
        if (m_owner.surface()) {
            m_owner.surface()->request_update();
        }
    }

    void set_cursor(CursorShape shape) override
    {
        if (m_owner.surface()) {
            m_owner.surface()->set_cursor(shape);
        }
    }

    std::int64_t now_ms() const override
    {
        return m_owner.surface() ? m_owner.surface()->now_ms() : 0;
    }

private:
    const TraceBrowserClient& m_owner;
};

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

TraceOverviewEnvelope mne::viz::trace_overview_envelope(const TraceSource& source, const TraceOverview* overview, int first, int last, int columns)
{
    TraceOverviewEnvelope envelope;
    if (columns <= 0 || last <= first || source.channel_count() <= 0) {
        return envelope;
    }
    // The lane of every channel and its scale
    struct ChannelInfo
    {
        int lane = -1;
        float scale = 0.f;
    };
    std::vector<ChannelInfo> channels;
    channels.reserve(static_cast<std::size_t>(source.channel_count()));
    for (int ch = 0; ch < source.channel_count(); ++ch) {
        const std::optional<TraceSource::Channel> info = source.channel(ch);
        if (!info) {
            channels.push_back({-1, 0.f});
            continue;
        }
        auto it = std::ranges::find(envelope.types, info->type_label);
        if (it == envelope.types.end()) {
            envelope.types.push_back(info->type_label);
            envelope.colors.push_back(info->color);
            it = envelope.types.end() - 1;
        }
        // Bad channels are left out, as everywhere: their noise would hide the others
        channels.push_back({static_cast<int>(it - envelope.types.begin()), info->bad ? 0.f : info->amplitude_max});
    }
    envelope.levels.assign(envelope.types.size(), std::vector<float>(static_cast<std::size_t>(columns), 0.f));
    const bool binned = overview != nullptr && overview->valid() && overview->channels == source.channel_count();
    envelope.binned = binned;
    // The bin that holds a sample of the overview
    const auto bin_of = [overview](int sample) {
        int bin = static_cast<int>(static_cast<std::int64_t>(sample - overview->first_sample) * overview->bins / overview->sample_count);
        bin = std::clamp(bin, 0, overview->bins - 1);
        while (bin + 1 < overview->bins && overview->bin_start(bin + 1) <= sample) {
            ++bin;
        }
        while (bin > 0 && overview->bin_start(bin) > sample) {
            --bin;
        }
        return bin;
    };
    const double samplesPerColumn = static_cast<double>(last - first) / columns;
    for (int column = 0; column < columns; ++column) {
        int start = first + static_cast<int>(column * samplesPerColumn);
        int end = std::min(first + static_cast<int>((column + 1) * samplesPerColumn), last);
        if (binned) {
            start = std::max(start, overview->first_sample);
            end = std::min(end, overview->first_sample + overview->sample_count);
        }
        if (end <= start) {
            continue;
        }
        const int firstBin = binned ? bin_of(start) : 0;
        const int lastBin = binned ? bin_of(end - 1) : 0;
        const int step = std::max(1, (end - start) / 4);
        for (int ch = 0; ch < std::ssize(channels); ++ch) {
            const ChannelInfo& info = channels[static_cast<std::size_t>(ch)];
            if (info.lane < 0 || info.scale <= 0.f) {
                continue;
            }
            float amplitude = 0.f;
            if (binned) {
                // The channel's peak-to-peak amplitude over the column, free of its offset
                float low = std::numeric_limits<float>::max();
                float high = std::numeric_limits<float>::lowest();
                const std::size_t row = static_cast<std::size_t>(ch) * static_cast<std::size_t>(overview->bins);
                for (int bin = firstBin; bin <= lastBin; ++bin) {
                    const std::size_t at = row + static_cast<std::size_t>(bin);
                    low = std::min(low, overview->minimum[at]);
                    high = std::max(high, overview->maximum[at]);
                }
                amplitude = (high - low) / 2.f;
            } else {
                // A few samples tell no peak-to-peak amplitude: their largest absolute value
                for (int sample = start; sample < end; sample += step) {
                    amplitude = std::max(amplitude, std::abs(source.value_at(ch, sample)));
                }
            }
            float& level = envelope.levels[static_cast<std::size_t>(info.lane)][static_cast<std::size_t>(column)];
            level = std::max(level, amplitude / info.scale);
        }
    }
    return envelope;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

TraceBrowserClient::TraceBrowserClient()
: m_forward(std::make_unique<ForwardSurface>(*this))
{
    m_trace.attach(m_forward.get());
    m_trace.set_source(&m_order);
    install_effects();

    // The labels, rulers and bars are figure textures drawn 1:1 on their rectangles by the overlay shader
    GPUResources& resources = m_trace.builder().resources();
    GPUPipeline overlay;
    overlay.shader = "overlay";
    overlay.bindings = {{4 * sizeof(float), false}};
    overlay.attributes = {{0, 0, GPUVertexFormat::Float2, 0}, {1, 0, GPUVertexFormat::Float2, 2 * sizeof(float)}};
    overlay.topology = GPUTopology::TriangleStrip;
    overlay.blend = GPUBlend::Alpha;
    m_chromePipeline = resources.create_pipeline(std::move(overlay));
    m_chromeQuad = resources.create_buffer(GPUBufferUsage::Vertex);
    resources.set_buffer_values(m_chromeQuad, std::span<const float>(kQuad));
}

//=============================================================================================================

TraceBrowserClient::~TraceBrowserClient()
{
    m_trace.attach(nullptr);
}

//=============================================================================================================

void TraceBrowserClient::set_callbacks(Callbacks callbacks)
{
    m_callbacks = std::move(callbacks);
}

//=============================================================================================================

void TraceBrowserClient::install_effects()
{
    // The trace client invalidates its caches, animates and requests frames; the browser reports afterwards
    TraceView::Effects effects;
    effects.scroll_changed = [this](double sample) {
        if (m_callbacks.scroll_changed) {
            m_callbacks.scroll_changed(static_cast<int>(sample));
        }
        m_scrollUnsettled = true;
        settle_scroll();
    };
    effects.zoom_changed = [this](double spp) {
        if (m_callbacks.zoom_changed) {
            m_callbacks.zoom_changed(spp);
        }
    };
    effects.channel_offset_changed = [this](int first) {
        if (m_callbacks.channel_offset_changed) {
            m_callbacks.channel_offset_changed(first);
        }
    };
    effects.sample_clicked = [this](int sample) {
        if (m_callbacks.sample_clicked) {
            m_callbacks.sample_clicked(sample);
        }
    };
    effects.range_selected = [this](int start, int end) {
        if (m_callbacks.range_selected) {
            m_callbacks.range_selected(start, end);
        }
    };
    effects.annotation_boundary_moved = [this](int index, bool start, int sample) {
        if (m_callbacks.annotation_boundary_moved) {
            m_callbacks.annotation_boundary_moved(index, start, sample);
        }
    };
    effects.cursor_data_changed = [this](const TraceView::CursorData& data) {
        if (m_callbacks.cursor_data_changed) {
            m_callbacks.cursor_data_changed(data);
        }
    };
    effects.channel_double_clicked = [this](int row) {
        if (m_callbacks.trace_double_clicked) {
            m_callbacks.trace_double_clicked(row);
        } else {
            toggle_bad(row);
        }
    };
    m_trace.set_effects(std::move(effects));
}

//=============================================================================================================

void TraceBrowserClient::set_source(const TraceSource* source)
{
    m_order.set_source(source);
    ++m_dataRevision;
    m_trace.set_source(&m_order);
    view().set_first_visible_channel(view().first_visible_channel());
}

//=============================================================================================================

void TraceBrowserClient::data_changed()
{
    m_untracked = true;
    ++m_dataRevision;
    refresh_rows();
    m_trace.data_changed();
    // Other channels: the column fits their names, the rows their number
    if (m_labelWidth <= 0.0 && std::abs(fitting_label_width() - m_metrics.label_width) > 0.5) {
        relayout();
    } else if (m_rowsPerPage == 0 && m_fitRows == 0 && !m_callbacks.rows_requested) {
        apply_rows();
    }
}

//=============================================================================================================

void TraceBrowserClient::refresh_rows()
{
    if (m_order.refresh()) {
        view().set_first_visible_channel(view().first_visible_channel());
        m_trace.builder().geometry().invalidate();
    }
}

//=============================================================================================================

void TraceBrowserClient::update() const
{
    m_untracked = true;
    request();
}

//=============================================================================================================

void TraceBrowserClient::geometry_changed()
{
    view().set_first_visible_channel(view().first_visible_channel());
    m_trace.builder().geometry().invalidate();
    m_trace.builder().invalidate_overlay();
    update();
}

//=============================================================================================================

void TraceBrowserClient::overlay_changed()
{
    m_trace.builder().invalidate_overlay();
    update();
}

//=============================================================================================================

void TraceBrowserClient::set_metrics(const TraceBrowserMetrics& metrics)
{
    m_metrics = metrics;
    relayout();
}

//=============================================================================================================

void TraceBrowserClient::relayout()
{
    // The channel column as dragged, else as wide as the longest name needs
    m_metrics.label_width = m_labelWidth > 0.0 ? m_labelWidth : fitting_label_width();
    m_layout = TraceBrowserLayout::compute(m_size.width, m_size.height, m_metrics, m_overviewVisible);
    RenderSurfaceSize traces;
    traces.width = static_cast<int>(m_layout.traces.width);
    traces.height = static_cast<int>(m_layout.traces.height);
    traces.device_pixel_ratio = m_size.device_pixel_ratio;
    traces.pixel_width = static_cast<int>(std::lround(traces.width * traces.device_pixel_ratio));
    traces.pixel_height = static_cast<int>(std::lround(traces.height * traces.device_pixel_ratio));
    m_trace.resize(traces);
    geometry_changed();
    apply_window();
    // As many rows as fit, until a zoom chose a number
    if (m_rowsPerPage == 0 && m_fitRows == 0 && !m_callbacks.rows_requested) {
        apply_rows();
    }
}

//=============================================================================================================

double TraceBrowserClient::fitting_label_width() const
{
    if (m_textMetrics == nullptr || m_order.source() == nullptr || m_order.channel_count() == 0) {
        return 96.0;
    }
    if (m_labelFitRevision != m_dataRevision) {
        // The name in the font of a normal row, the colour strip and a margin on both sides
        const Font name = font_of(12.5, true);
        double widest = 0.0;
        for (int row = 0; row < m_order.channel_count(); ++row) {
            if (const std::optional<TraceSource::Channel> info = m_order.channel(row)) {
                widest = std::max(widest, m_textMetrics->advance(name, info->name));
            }
        }
        m_labelFit = std::clamp(std::ceil(kStripWidth + 4.0 + widest + 10.0), 64.0, 200.0);
        m_labelFitRevision = m_dataRevision;
    }
    return m_labelFit;
}

//=============================================================================================================

void TraceBrowserClient::set_label_width(double width)
{
    m_labelWidth = width > 0.0 ? std::clamp(width, 48.0, 400.0) : 0.0;
    relayout();
    overlay_changed();
}

//=============================================================================================================

void TraceBrowserClient::apply_window()
{
    const double width = m_layout.traces.width;
    if (m_windowSeconds <= 0.0 || view().sfreq() <= 0.0 || width <= 0.0) {
        return;
    }
    view().set_samples_per_pixel(std::max(m_windowSeconds * view().sfreq() / width / m_zoom, 1e-4));
    update();
}

//=============================================================================================================

void TraceBrowserClient::set_sfreq(double sfreq)
{
    view().set_sfreq(sfreq);
    overlay_changed();
    apply_window();
}

//=============================================================================================================

void TraceBrowserClient::set_window_seconds(double seconds)
{
    m_windowSeconds = seconds;
    apply_window();
}

//=============================================================================================================

void TraceBrowserClient::set_zoom(double factor)
{
    m_zoom = std::max(factor, 0.001);
    apply_window();
}

//=============================================================================================================

void TraceBrowserClient::scroll_to_sample(int sample, bool animate)
{
    view().scroll_to(sample, animate ? 200 : 0);
}

//=============================================================================================================

void TraceBrowserClient::set_overview(std::shared_ptr<const TraceOverview> overview)
{
    m_overview = std::move(overview);
    // The envelope is drawn anew
    m_envelopeWidth = -1;
    overlay_changed();
}

//=============================================================================================================

void TraceBrowserClient::set_file_bounds(int first, int last)
{
    m_fileFirst = first;
    m_fileLast = last;
    view().set_first_file_sample(first);
    view().set_last_file_sample(last);
    overlay_changed();
}

//=============================================================================================================

int TraceBrowserClient::first_visible_sample() const
{
    return view().visible_first_sample();
}

//=============================================================================================================

int TraceBrowserClient::visible_sample_count() const
{
    return view().visible_sample_count();
}

//=============================================================================================================

int TraceBrowserClient::sample_to_x(int sample) const
{
    const Rect& traces = m_layout.traces;
    const double spp = view().samples_per_pixel();
    if (traces.width <= 0.0 || spp <= 0.0) {
        return static_cast<int>(traces.x);
    }
    const double x = (sample - view().scroll_sample()) / spp;
    return static_cast<int>(traces.x) + std::clamp(static_cast<int>(std::lround(x)), 0, static_cast<int>(traces.width) - 1);
}

//=============================================================================================================

int TraceBrowserClient::x_to_sample(int x) const
{
    const Rect& traces = m_layout.traces;
    if (traces.width <= 0.0) {
        return first_visible_sample();
    }
    const double dx = std::clamp(x - traces.x, 0.0, traces.width - 1.0);
    return first_visible_sample() + static_cast<int>(std::lround(dx * view().samples_per_pixel()));
}

//=============================================================================================================

void TraceBrowserClient::set_scroll_speed_factor(double factor)
{
    view().set_scroll_speed_factor(factor);
}

//=============================================================================================================

void TraceBrowserClient::set_time_format(TraceTimeFormat format)
{
    m_timeFormat = format;
    view().set_clock_time_format(format == TraceTimeFormat::Clock);
    update();
}

//=============================================================================================================

void TraceBrowserClient::toggle_time_format()
{
    set_time_format(m_timeFormat == TraceTimeFormat::Clock ? TraceTimeFormat::Seconds : TraceTimeFormat::Clock);
}

//=============================================================================================================

void TraceBrowserClient::set_hide_bad_channels(bool hide)
{
    m_order.set_hide_bad(hide);
    m_trace.style().hide_bad_channels = hide;
    geometry_changed();
}

//=============================================================================================================

void TraceBrowserClient::set_channel_filter(std::vector<std::string> names)
{
    m_order.set_filter(std::move(names));
    geometry_changed();
}

//=============================================================================================================

void TraceBrowserClient::set_channel_order(std::vector<int> order)
{
    m_order.set_order(std::move(order));
    geometry_changed();
}

//=============================================================================================================

void TraceBrowserClient::sort_channels_by_type()
{
    m_order.sort_by_type();
    geometry_changed();
}

//=============================================================================================================

void TraceBrowserClient::reset_channel_order()
{
    set_channel_order({});
}

//=============================================================================================================

void TraceBrowserClient::set_butterfly_mode(bool enabled)
{
    if (view().set_butterfly_mode(enabled)) {
        geometry_changed();
    }
}

//=============================================================================================================

void TraceBrowserClient::set_events(std::vector<TraceMarkers::Event> events)
{
    std::vector<TraceMarkers::Event> sorted = events;
    std::ranges::stable_sort(sorted, {}, &TraceMarkers::Event::sample);
    if (sorted == m_rulerEvents) {
        return;
    }
    // The lines of events that came or went, and the chips of the ruler, which make room for each other
    const auto track_missing = [this](const std::vector<TraceMarkers::Event>& from, const std::vector<TraceMarkers::Event>& in) {
        for (const TraceMarkers::Event& event : from) {
            if (std::ranges::find(in, event) == in.end()) {
                track_samples(event.sample, event.sample);
            }
        }
    };
    track_missing(m_rulerEvents, sorted);
    track_missing(sorted, m_rulerEvents);
    m_rulerChanged = true;
    m_rulerEvents = std::move(sorted);
    m_trace.markers().set_events(std::move(events));
    m_trace.builder().invalidate_overlay();
    request();
}

//=============================================================================================================

void TraceBrowserClient::set_epoch_markers(std::vector<int> samples)
{
    m_trace.markers().set_epoch_markers(std::move(samples));
    overlay_changed();
}

//=============================================================================================================

void TraceBrowserClient::set_annotations(std::vector<TraceView::Annotation> annotations)
{
    view().set_annotations(std::move(annotations));
    overlay_changed();
}

//=============================================================================================================

void TraceBrowserClient::set_annotation_selection_enabled(bool enabled)
{
    view().set_annotation_selection_enabled(enabled);
    update();
}

//=============================================================================================================

void TraceBrowserClient::set_events_visible(bool visible)
{
    m_trace.markers().set_events_visible(visible);
    overlay_changed();
}

//=============================================================================================================

void TraceBrowserClient::set_annotations_visible(bool visible)
{
    m_trace.markers().set_annotations_visible(visible);
    overlay_changed();
}

//=============================================================================================================

void TraceBrowserClient::set_epoch_markers_visible(bool visible)
{
    m_trace.markers().set_epoch_markers_visible(visible);
    overlay_changed();
}

//=============================================================================================================

void TraceBrowserClient::set_reference_markers(std::vector<ReferenceMark> marks)
{
    m_referenceMarks = std::move(marks);
    update();
}

//=============================================================================================================

int TraceBrowserClient::nearest_reference_marker(int sample, double tolerance) const
{
    const double spp = view().samples_per_pixel();
    if (spp <= 0.0) {
        return -1;
    }
    int nearest = -1;
    double nearestDistance = tolerance * spp;
    for (int i = 0; i < std::ssize(m_referenceMarks); ++i) {
        const double distance = std::abs(m_referenceMarks[static_cast<std::size_t>(i)].sample - sample);
        if (distance <= nearestDistance) {
            nearestDistance = distance;
            nearest = i;
        }
    }
    return nearest;
}

//=============================================================================================================

void TraceBrowserClient::set_time_spacing(double spacing)
{
    m_trace.markers().set_time_spacers(view().first_file_sample(), spacing);
    overlay_changed();
}

//=============================================================================================================

void TraceBrowserClient::set_sweep_cursor(int sample)
{
    const int before = m_trace.markers().sweep_cursor();
    if (before == sample) {
        return;
    }
    // The columns of the old and the new cursor: tracked, so a sweep damages only its strip
    if (before >= 0) {
        track_samples(before, before);
    }
    if (sample >= 0) {
        track_samples(sample, sample);
    }
    m_trace.markers().set_sweep_cursor(sample);
    m_trace.builder().invalidate_overlay();
    request();
}

//=============================================================================================================

void TraceBrowserClient::samples_changed(int first, int last)
{
    ++m_dataRevision;
    if (m_overviewVisible) {
        // The overview shows the whole recording
        m_untracked = true;
    }
    refresh_rows();
    m_trace.data_changed();
    track_samples(std::min(first, last), std::max(first, last));
    request();
}

//=============================================================================================================

void TraceBrowserClient::track_samples(double first, double last)
{
    m_changedSamples.push_back({first, last});
}

//=============================================================================================================

void TraceBrowserClient::request() const
{
    if (surface()) {
        surface()->request_update();
    }
}

//=============================================================================================================

void TraceBrowserClient::set_background_color(Color color)
{
    m_trace.style().background = color;
    overlay_changed();
}

//=============================================================================================================

void TraceBrowserClient::set_colors(const Colors& colors)
{
    m_colors = colors;
    // The overview's envelope image is drawn on its background
    m_envelopeWidth = -1;
    overlay_changed();
}

//=============================================================================================================

void TraceBrowserClient::set_clipping_visible(bool visible)
{
    m_trace.style().show_clipping = visible;
    update();
}

//=============================================================================================================

void TraceBrowserClient::set_z_score_mode(bool enabled)
{
    m_trace.style().z_score = enabled;
    geometry_changed();
}

//=============================================================================================================

void TraceBrowserClient::set_crosshair_enabled(bool enabled)
{
    view().set_crosshair_enabled(enabled);
    update();
}

//=============================================================================================================

void TraceBrowserClient::set_scalebars_visible(bool visible)
{
    view().set_scalebars_visible(visible);
    update();
}

//=============================================================================================================

void TraceBrowserClient::set_overview_visible(bool visible)
{
    if (visible == m_overviewVisible) {
        return;
    }
    m_overviewVisible = visible;
    relayout();
}

//=============================================================================================================

void TraceBrowserClient::set_time_locked(bool locked)
{
    m_timeLocked = locked;
    view().set_frozen(locked);
    update();
}

//=============================================================================================================

void TraceBrowserClient::set_wheel_scrolls_channels(bool channels)
{
    view().set_wheel_scrolls_channels(channels);
    update();
}

//=============================================================================================================

void TraceBrowserClient::report(Toggle toggle, bool on) const
{
    if (m_callbacks.toggled) {
        m_callbacks.toggled(toggle, on);
    }
}

//=============================================================================================================

void TraceBrowserClient::toggle_bad(int row)
{
    const int channel = m_order.actual(row);
    const std::optional<TraceSource::Channel> info = m_order.channel(row);
    if (channel >= 0 && info && m_callbacks.channel_bad_toggled) {
        m_callbacks.channel_bad_toggled(channel, !info->bad);
    }
}

//=============================================================================================================

void TraceBrowserClient::time_range(int& first, int& last) const
{
    if (m_fileFirst >= 0 && m_fileLast > m_fileFirst) {
        first = m_fileFirst;
        last = m_fileLast;
        return;
    }
    first = m_order.first_sample();
    last = first + m_order.sample_count();
}

//=============================================================================================================

TraceScrollBar TraceBrowserClient::time_scrollbar() const
{
    TraceScrollBar bar;
    const int visible = visible_sample_count();
    if (m_fileFirst >= 0 && m_fileLast >= 0) {
        bar.minimum = m_fileFirst;
        bar.maximum = std::max(m_fileFirst, m_fileLast - visible + 1);
    } else {
        bar.minimum = m_order.first_sample();
        bar.maximum = std::max(m_order.first_sample(), m_order.first_sample() + m_order.sample_count() - visible);
    }
    bar.page = std::max(visible, 1);
    bar.value = view().scroll_sample();
    return bar;
}

//=============================================================================================================

TraceScrollBar TraceBrowserClient::channel_scrollbar() const
{
    TraceScrollBar bar;
    bar.vertical = true;
    bar.maximum = std::max(0, view().total_channels() - view().visible_channel_count());
    bar.page = view().visible_channel_count();
    bar.value = view().first_visible_channel();
    return bar;
}

//=============================================================================================================

double TraceBrowserClient::label_lane_height() const
{
    const int lanes = butterfly_mode() ? static_cast<int>(type_lanes(m_order).size()) : view().visible_rows();
    return lanes > 0 ? m_layout.labels.height / lanes : 0.0;
}

//=============================================================================================================

int TraceBrowserClient::label_row_at(double y) const
{
    const Rect& labels = m_layout.labels;
    const double lane = label_lane_height();
    if (butterfly_mode() || lane <= 0.0 || y < labels.y || y >= labels.bottom()) {
        return -1;
    }
    const auto index = static_cast<int>((y - labels.y) / lane);
    return index < view().visible_rows() ? view().first_visible_channel() + index : -1;
}

//=============================================================================================================

std::string TraceBrowserClient::tooltip(double x, double y) const
{
    if (m_layout.hit_test(x, y) != TraceBrowserPart::Labels) {
        return {};
    }
    const int row = label_row_at(y);
    const std::optional<TraceSource::Channel> info = m_order.channel(row);
    if (!info) {
        return {};
    }
    const int first = first_visible_sample();
    const float rms = m_order.rms(row, first, first + visible_sample_count());
    const double level = info->amplitude_max > 0.f ? std::clamp(static_cast<double>(rms) / info->amplitude_max * 100.0, 0.0, 100.0) : 0.0;
    return std::format("{}\nType: {}\nScale: {:.2e}\nLevel: {} %\nBad: {}\nVirtual: {}", info->name, info->type_label,
                       info->amplitude_max, static_cast<int>(level), info->bad ? "yes" : "no", m_order.is_virtual(row) ? "yes" : "no");
}

//=============================================================================================================

void TraceBrowserClient::attach(RenderSurface* surface)
{
    RenderSurfaceClient::attach(surface);
    update();
}

//=============================================================================================================

void TraceBrowserClient::set_text_metrics(const TextMetrics* metrics)
{
    m_textMetrics = metrics ? metrics : &m_approximateMetrics;
    m_trace.set_text_metrics(metrics);
    // The channel column fits the names in the fonts measured now
    m_labelFitRevision = ~std::uint64_t{0};
    if (m_size.width > 0) {
        relayout();
    }
    update();
}

//=============================================================================================================

void TraceBrowserClient::resize(const RenderSurfaceSize& size)
{
    m_untracked = true;
    m_size = size;
    relayout();
}

//=============================================================================================================

bool TraceBrowserClient::handle_pointer(const PointerEvent& event)
{
    // The right edge of the channel column: a drag sets its width, a double click fits it to the names again
    const double edge = m_layout.labels.right();
    const bool overEdge = std::abs(event.x - edge) <= 3.0 && event.y >= m_layout.header.y && event.y < m_layout.labels.bottom() && m_capture == TraceBrowserPart::None;
    if (event.type == PointerEvent::Type::Move && m_edgeHover && !overEdge && !m_labelResize) {
        m_edgeHover = false;
        if (surface() != nullptr) {
            surface()->set_cursor(CursorShape::Default);
        }
    }
    if (m_labelResize || (overEdge && !m_labelDrag.active && !m_toolDrag.active)) {
        if (event.type == PointerEvent::Type::DoubleClick && event.button == MouseButton::Left) {
            m_labelResize = false;
            set_label_width(0.0);
            return true;
        }
        if (event.type == PointerEvent::Type::Press && event.button == MouseButton::Left) {
            m_labelResize = true;
            return true;
        }
        if (event.type == PointerEvent::Type::Move) {
            m_edgeHover = true;
            if (surface() != nullptr) {
                surface()->set_cursor(CursorShape::SizeHorizontal);
            }
            if (m_labelResize) {
                set_label_width(std::max(event.x, 48.0));
            }
            return true;
        }
        if (event.type == PointerEvent::Type::Release && m_labelResize) {
            m_labelResize = false;
            return true;
        }
    }
    const bool press = event.type == PointerEvent::Type::Press || event.type == PointerEvent::Type::DoubleClick;
    TraceBrowserPart part = m_capture != TraceBrowserPart::None ? m_capture : m_layout.hit_test(event.x, event.y);
    if (press && m_capture == TraceBrowserPart::None) {
        m_capture = part;
    }
    if (event.type == PointerEvent::Type::Move && event.buttons == MouseButtons::None && part != m_hover) {
        // Leaving the traces drops a resize cursor of an annotation boundary
        if (m_hover == TraceBrowserPart::Traces && surface()) {
            surface()->set_cursor(CursorShape::Default);
        }
        m_hover = part;
    }

    bool used = false;
    switch (part) {
        case TraceBrowserPart::Traces:
            used = pointer_traces(event);
            break;
        case TraceBrowserPart::Labels:
            used = pointer_labels(event);
            break;
        case TraceBrowserPart::Ruler:
            used = pointer_ruler(event);
            break;
        case TraceBrowserPart::Overview:
            used = pointer_overview(event);
            break;
        case TraceBrowserPart::ChannelScrollBar:
            used = pointer_scrollbar(event, true);
            break;
        case TraceBrowserPart::TimeScrollBar:
            used = pointer_scrollbar(event, false);
            break;
        case TraceBrowserPart::ScrollModeButton:
            used = pointer_mode_button(event);
            break;
        default:
            break;
    }
    if (event.type == PointerEvent::Type::Release && event.buttons == MouseButtons::None) {
        m_capture = TraceBrowserPart::None;
    }
    settle_scroll();
    return used;
}

//=============================================================================================================

bool TraceBrowserClient::scrolling() const
{
    return m_overviewDrag || m_thumbDrag.active || m_trace.view().drag_scrolling() || m_trace.animator().running();
}

//=============================================================================================================

bool TraceBrowserClient::samples_missing() const
{
    if (!m_overview || !m_overview->valid() || butterfly_mode() || m_order.source() == nullptr || m_overview->channels != m_order.source()->channel_count() ||
        m_layout.traces.empty()) {
        return false;
    }
    const int first = first_visible_sample();
    const int last = std::min(first + visible_sample_count(), m_overview->first_sample + m_overview->sample_count);
    const int heldFirst = m_order.first_sample();
    const int heldEnd = heldFirst + m_order.sample_count();
    return last > first && (m_order.sample_count() <= 0 || std::max(first, m_overview->first_sample) < heldFirst || last > heldEnd);
}

//=============================================================================================================

void TraceBrowserClient::draw_stand_in(Canvas& canvas) const
{
    const TraceOverview& overview = *m_overview;
    const Rect& traces = m_layout.traces;
    const double spp = view().samples_per_pixel();
    const int rows = view().visible_rows();
    if (spp <= 0.0 || rows <= 0) {
        return;
    }
    const double lane = traces.height / rows;
    const int heldFirst = m_order.first_sample();
    const int heldEnd = m_order.sample_count() > 0 ? heldFirst + m_order.sample_count() : heldFirst;
    const int recordingEnd = overview.first_sample + overview.sample_count;
    const auto bin_of = [&overview](int sample) {
        const auto bin = static_cast<int>(static_cast<std::int64_t>(sample - overview.first_sample) * overview.bins / overview.sample_count);
        return std::clamp(bin, 0, overview.bins - 1);
    };
    // The pixel columns without samples, each with the bins it covers
    struct Column
    {
        double x = 0.0;
        int first_bin = 0;
        int last_bin = 0;
    };
    std::vector<std::vector<Column>> runs;
    bool open = false;
    for (int x = 0; x < static_cast<int>(traces.width); ++x) {
        const int from = static_cast<int>(view().scroll_sample() + x * spp);
        const int to = static_cast<int>(view().scroll_sample() + (x + 1) * spp);
        const bool missing = from >= overview.first_sample && from < recordingEnd && (from < heldFirst || to > heldEnd);
        if (!missing) {
            open = false;
            continue;
        }
        if (!open) {
            runs.emplace_back();
            open = true;
        }
        runs.back().push_back(Column{traces.x + x + 0.5, bin_of(from), bin_of(std::max(from, to - 1))});
    }
    for (int r = 0; r < rows; ++r) {
        const int row = view().first_visible_channel() + r;
        const int channel = m_order.actual(row);
        const std::optional<TraceSource::Channel> info = m_order.channel(row);
        if (channel < 0 || channel >= overview.channels || !info || info->amplitude_max <= 0.f) {
            continue;
        }
        const std::size_t base = static_cast<std::size_t>(channel) * static_cast<std::size_t>(overview.bins);
        const double centre = traces.y + (r + 0.5) * lane;
        const double toPixels = 0.45 * lane / info->amplitude_max;
        Pen none;
        none.style = LineStyle::None;
        canvas.set_pen(none);
        canvas.set_brush(Brush::solid(with_alpha(info->color, 90)));
        for (const std::vector<Column>& run : runs) {
            // The band about its middle, as the traces show a channel about its mean
            std::vector<std::pair<float, float>> bands;
            double middle = 0.0;
            for (const Column& column : run) {
                float low = overview.minimum[base + static_cast<std::size_t>(column.first_bin)];
                float high = overview.maximum[base + static_cast<std::size_t>(column.first_bin)];
                for (int bin = column.first_bin + 1; bin <= column.last_bin; ++bin) {
                    low = std::min(low, overview.minimum[base + static_cast<std::size_t>(bin)]);
                    high = std::max(high, overview.maximum[base + static_cast<std::size_t>(bin)]);
                }
                bands.emplace_back(low, high);
                middle += 0.5 * (static_cast<double>(low) + high);
            }
            middle /= static_cast<double>(run.size());
            const auto y_of = [&](float value) {
                return std::clamp(centre - (value - middle) * toPixels, centre - 0.5 * lane, centre + 0.5 * lane);
            };
            std::vector<Point> outline;
            outline.reserve(2 * run.size());
            for (std::size_t k = 0; k < run.size(); ++k) {
                outline.push_back({run[k].x, y_of(bands[k].second)});
            }
            for (std::size_t k = run.size(); k-- > 0;) {
                outline.push_back({run[k].x, y_of(bands[k].first) + 1.0});
            }
            canvas.draw_polygon(outline);
        }
    }
}

//=============================================================================================================

void TraceBrowserClient::settle_scroll()
{
    if (!m_scrollUnsettled || scrolling()) {
        return;
    }
    m_scrollUnsettled = false;
    if (m_callbacks.scroll_settled) {
        m_callbacks.scroll_settled(first_visible_sample());
    }
}

//=============================================================================================================

bool TraceBrowserClient::pointer_traces(const PointerEvent& event)
{
    PointerEvent local = event;
    local.x -= m_layout.traces.x;
    local.y -= m_layout.traces.y;
    // The active tool takes the left button; the rest works as with Navigate
    if (pointer_tool(local)) {
        return true;
    }
    return m_trace.handle_pointer(local);
}

//=============================================================================================================

bool TraceBrowserClient::pointer_labels(const PointerEvent& event)
{
    const Rect& labels = m_layout.labels;
    switch (event.type) {
        case PointerEvent::Type::Press: {
            if (event.button != MouseButton::Left || butterfly_mode()) {
                return false;
            }
            m_labelDrag = {};
            m_labelDrag.active = true;
            m_labelDrag.start_y = event.y;
            m_labelDrag.start_first = view().first_visible_channel();
            m_labelDrag.row = label_row_at(event.y);
            m_labelDrag.reorder = has_flag(event.modifiers, Modifier::Shift) || event.x < labels.x + kGripWidth;
            return true;
        }
        case PointerEvent::Type::Move: {
            if (!m_labelDrag.active) {
                return false;
            }
            const double dy = event.y - m_labelDrag.start_y;
            if (!m_labelDrag.activated && std::abs(dy) > kDragThreshold) {
                m_labelDrag.activated = true;
                if (m_labelDrag.reorder && surface()) {
                    surface()->set_cursor(CursorShape::SizeVertical);
                }
            }
            if (!m_labelDrag.activated) {
                return true;
            }
            if (m_labelDrag.reorder) {
                if (m_labelDrag.row >= 0 && view().visible_rows() > 0) {
                    const int row = label_row_at(std::clamp(event.y, labels.y, labels.bottom() - 1.0));
                    m_labelDrag.drop_row = row >= 0 ? row : view().first_visible_channel() + view().visible_rows() - 1;
                    update();
                }
            } else {
                const double lane = label_lane_height() > 0.0 ? label_lane_height() : 30.0;
                // Dragging down shows earlier channels
                view().set_first_visible_channel(m_labelDrag.start_first - static_cast<int>(dy / lane));
            }
            return true;
        }
        case PointerEvent::Type::Release: {
            if (!m_labelDrag.active || event.button != MouseButton::Left) {
                return false;
            }
            const LabelDrag drag = m_labelDrag;
            m_labelDrag = {};
            if (!drag.activated) {
                toggle_bad(label_row_at(event.y));
            } else if (drag.reorder) {
                if (surface()) {
                    surface()->set_cursor(CursorShape::Default);
                }
                if (drag.row >= 0 && drag.drop_row >= 0 && m_order.move(drag.row, drag.drop_row)) {
                    geometry_changed();
                    if (m_callbacks.channel_order_changed) {
                        m_callbacks.channel_order_changed(m_order.order());
                    }
                }
            }
            update();
            return true;
        }
        case PointerEvent::Type::DoubleClick:
            // The press of the double click already toggled the channel
            return !butterfly_mode();
    }
    return false;
}

//=============================================================================================================

bool TraceBrowserClient::pointer_ruler(const PointerEvent& event)
{
    if (event.type != PointerEvent::Type::Press || event.button != MouseButton::Right) {
        return false;
    }
    if (view().samples_per_pixel() <= 0.0 || view().sfreq() <= 0.0) {
        return false;
    }
    RulerMenu menu;
    menu.x = event.x;
    menu.y = event.y;
    const double x = std::clamp(event.x - m_layout.ruler.x, 0.0, std::max(m_layout.ruler.width - 1.0, 0.0));
    menu.sample = static_cast<int>(std::lround(view().scroll_sample() + x * view().samples_per_pixel()));
    menu.nearest_marker = nearest_reference_marker(menu.sample);
    menu.marker_count = static_cast<int>(m_referenceMarks.size());
    if (m_callbacks.ruler_menu_requested) {
        m_callbacks.ruler_menu_requested(menu);
    }
    return true;
}

//=============================================================================================================

bool TraceBrowserClient::pointer_overview(const PointerEvent& event)
{
    if (m_timeLocked) {
        return false;
    }
    if (event.type == PointerEvent::Type::Press && event.button == MouseButton::Left) {
        m_overviewDrag = true;
    } else if (event.type == PointerEvent::Type::Release && event.button == MouseButton::Left) {
        m_overviewDrag = false;
        return true;
    } else if (event.type != PointerEvent::Type::Move || !m_overviewDrag) {
        return false;
    }
    int first = 0;
    int last = 0;
    time_range(first, last);
    const Rect& overview = m_layout.overview;
    if (last <= first || overview.width <= 0.0) {
        return true;
    }
    // A click glides there; a drag follows the pointer at once
    const double fraction = std::clamp((event.x - overview.x) / overview.width, 0.0, 1.0);
    view().scroll_to(first + fraction * (last - first) - visible_sample_count() * 0.5, event.type == PointerEvent::Type::Press ? 150 : 0);
    return true;
}

//=============================================================================================================

bool TraceBrowserClient::pointer_scrollbar(const PointerEvent& event, bool vertical)
{
    if (m_timeLocked && !vertical) {
        return false;
    }
    const Rect& track = vertical ? m_layout.channel_scrollbar : m_layout.time_scrollbar;
    const TraceScrollBar bar = vertical ? channel_scrollbar() : time_scrollbar();
    const double position = vertical ? event.y : event.x;
    const auto apply = [this, vertical](double value, bool animate) {
        if (vertical) {
            view().set_first_visible_channel(static_cast<int>(std::lround(value)));
        } else if (animate) {
            view().scroll_to(value, 150);
        } else {
            view().set_scroll_sample(value);
        }
    };
    switch (event.type) {
        case PointerEvent::Type::Press:
        case PointerEvent::Type::DoubleClick: {
            if (event.button != MouseButton::Left) {
                return false;
            }
            const Rect thumb = bar.thumb(track);
            switch (bar.hit(track, event.x, event.y)) {
                case TraceScrollBar::Hit::Thumb:
                    m_thumbDrag = {true, position - (vertical ? thumb.y : thumb.x)};
                    break;
                case TraceScrollBar::Hit::Before:
                    apply(bar.clamp(bar.value - bar.page), true);
                    break;
                case TraceScrollBar::Hit::After:
                    apply(bar.clamp(bar.value + bar.page), true);
                    break;
                case TraceScrollBar::Hit::None:
                    return false;
            }
            update();
            return true;
        }
        case PointerEvent::Type::Move:
            if (!m_thumbDrag.active) {
                return false;
            }
            apply(bar.value_at(track, position - m_thumbDrag.grab), false);
            return true;
        case PointerEvent::Type::Release:
            m_thumbDrag = {};
            update();
            return true;
    }
    return false;
}

//=============================================================================================================

bool TraceBrowserClient::pointer_mode_button(const PointerEvent& event)
{
    if (event.button != MouseButton::Left) {
        return false;
    }
    if (event.type == PointerEvent::Type::Press) {
        m_modePressed = true;
    } else if (event.type == PointerEvent::Type::Release) {
        const Rect& button = m_layout.scroll_mode_button;
        if (m_modePressed && event.x >= button.x && event.x < button.right() && event.y >= button.y && event.y < button.bottom()) {
            set_wheel_scrolls_channels(!view().wheel_scrolls_channels());
            report(Toggle::WheelScrollsChannels, view().wheel_scrolls_channels());
        }
        m_modePressed = false;
    }
    update();
    return true;
}

//=============================================================================================================

bool TraceBrowserClient::handle_wheel(const WheelEvent& event)
{
    WheelEvent local = event;
    local.x = std::max(event.x - m_layout.traces.x, 0.0);
    local.y = std::max(event.y - m_layout.traces.y, 0.0);
    const TraceBrowserPart part = m_layout.hit_test(event.x, event.y);
    // Over the traces and labels the wheel with Alt zooms the amplitude, with Ctrl+Shift the channels at once (Ctrl
    // alone zooms the time); up is larger
    const bool overTraces = part == TraceBrowserPart::Traces || part == TraceBrowserPart::Labels;
    const bool ctrl = has_flag(event.modifiers, Modifier::Ctrl);
    const double notch = std::abs(event.angle_delta_y) >= std::abs(event.angle_delta_x) ? event.angle_delta_y : event.angle_delta_x;
    if (overTraces && notch != 0.0 && has_flag(event.modifiers, Modifier::Alt) && !ctrl) {
        apply_amplitude(m_amplitudeZoom * (notch > 0.0 ? 1.25 : 0.8));
        tool_changed();
        return true;
    }
    if (overTraces && notch != 0.0 && ctrl && has_flag(event.modifiers, Modifier::Shift) && !butterfly_mode()) {
        const int rows = std::clamp(view().visible_channel_count() + (notch > 0.0 ? -1 : 1), 1, std::max(m_order.channel_count(), 1));
        set_rows_per_page(rows);
        tool_changed();
        return true;
    }
    if (m_timeLocked) {
        // Only the vertical wheel over the traces and labels does something: it scrolls channels
        if ((part != TraceBrowserPart::Traces && part != TraceBrowserPart::Labels) || has_flag(event.modifiers, Modifier::Ctrl) || std::abs(event.angle_delta_x) > std::abs(event.angle_delta_y)) {
            return part == TraceBrowserPart::Traces || part == TraceBrowserPart::Labels;
        }
        view().set_first_visible_channel(view().first_visible_channel() + (event.angle_delta_y > 0.0 ? -1 : 1));
        return true;
    }
    switch (part) {
        case TraceBrowserPart::Traces:
        case TraceBrowserPart::Labels:
            return m_trace.handle_wheel(local);
        case TraceBrowserPart::ChannelScrollBar:
            if (event.angle_delta_y == 0.0) {
                return false;
            }
            view().set_first_visible_channel(view().first_visible_channel() + (event.angle_delta_y > 0.0 ? -1 : 1));
            return true;
        case TraceBrowserPart::Ruler:
        case TraceBrowserPart::Overview:
        case TraceBrowserPart::TimeScrollBar:
        case TraceBrowserPart::ScrollModeButton:
            // Over the time axis the wheel scrolls time, whatever the scroll mode
            if (!has_flag(event.modifiers, Modifier::Ctrl)) {
                local.angle_delta_x = std::abs(event.angle_delta_x) > std::abs(event.angle_delta_y) ? event.angle_delta_x : event.angle_delta_y;
                local.angle_delta_y = 0.0;
                if (local.angle_delta_x == 0.0) {
                    return false;
                }
            }
            return m_trace.handle_wheel(local);
        default:
            return false;
    }
}

//=============================================================================================================

bool TraceBrowserClient::handle_key(const KeyEvent& event)
{
    // Ctrl (Cmd) with = or +, − and 0 zoom in any tool, as in an image editor; the window's View menu has them too
    if (event.key == Key::Character && (has_flag(event.modifiers, Modifier::Ctrl) || has_flag(event.modifiers, Modifier::Meta)) &&
        !has_flag(event.modifiers, Modifier::Alt)) {
        const char32_t c = event.character;
        if (c == U'=' || c == U'+') {
            zoom_time(0.5);
            return true;
        }
        if (c == U'-' || c == U'_') {
            zoom_time(2.0);
            return true;
        }
        if (c == U'0') {
            zoom_fit();
            return true;
        }
    }
    if (key_tool(event)) {
        return true;
    }
    const double visible = visible_sample_count();
    if (m_timeLocked && (event.key != Key::Character || event.character == U'+' || event.character == U'=' || event.character == U'-')) {
        // Neither scrolling nor zooming in time
        return false;
    }
    switch (event.key) {
        case Key::Left:
            view().scroll_by(-visible * 0.1, 150);
            return true;
        case Key::Right:
            view().scroll_by(visible * 0.1, 150);
            return true;
        case Key::PageUp:
            view().scroll_by(-visible * 0.9, 200);
            return true;
        case Key::PageDown:
            view().scroll_by(visible * 0.9, 200);
            return true;
        case Key::Home:
            view().scroll_to(time_scrollbar().minimum, 300);
            return true;
        case Key::End:
            view().scroll_to(time_scrollbar().maximum, 300);
            return true;
        case Key::Character:
            break;
        default:
            return false;
    }

    const char32_t c = event.character;
    if (c == U'+' || c == U'=') {
        view().zoom_to(view().samples_per_pixel() * 0.75, 200);
    } else if (c == U'-') {
        view().zoom_to(view().samples_per_pixel() * 1.33, 200);
    } else if (event.is_character(U'B')) {
        set_butterfly_mode(!butterfly_mode());
        report(Toggle::Butterfly, butterfly_mode());
    } else if (event.is_character(U'D')) {
        if (m_callbacks.detrend_cycle_requested) {
            m_callbacks.detrend_cycle_requested();
        }
    } else if (event.is_character(U'S')) {
        set_scalebars_visible(!scalebars_visible());
        report(Toggle::Scalebars, scalebars_visible());
    } else if (event.is_character(U'X')) {
        set_crosshair_enabled(!crosshair_enabled());
        report(Toggle::Crosshair, crosshair_enabled());
    } else if (event.is_character(U'E')) {
        set_events_visible(!events_visible());
        report(Toggle::Events, events_visible());
    } else if (event.is_character(U'G')) {
        set_epoch_markers_visible(!epoch_markers_visible());
        report(Toggle::EpochMarkers, epoch_markers_visible());
    } else if (event.is_character(U'C')) {
        set_clipping_visible(!clipping_visible());
        report(Toggle::Clipping, clipping_visible());
    } else if (event.is_character(U'Z')) {
        set_z_score_mode(!z_score_mode());
        report(Toggle::ZScore, z_score_mode());
    } else if (event.is_character(U'A') && (has_flag(event.modifiers, Modifier::Shift) || c == U'A')) {
        set_annotations_visible(!annotations_visible());
        report(Toggle::Annotations, annotations_visible());
    } else if (event.is_character(U'O')) {
        set_overview_visible(!overview_visible());
        report(Toggle::OverviewBar, overview_visible());
    } else if (c == U']' || c == U'[') {
        set_scroll_speed_factor(c == U']' ? scroll_speed_factor() * 1.5 : scroll_speed_factor() / 1.5);
        if (m_callbacks.scroll_speed_changed) {
            m_callbacks.scroll_speed_changed(scroll_speed_factor());
        }
    } else if (event.is_character(U'T')) {
        toggle_time_format();
    } else {
        return false;
    }
    return true;
}

//=============================================================================================================

bool TraceBrowserClient::tick(std::int64_t now_ms)
{
    const bool running = m_trace.tick(now_ms);
    settle_scroll();
    return running;
}

//=============================================================================================================

const GPUResources& TraceBrowserClient::resources() const
{
    return m_trace.resources();
}

//=============================================================================================================

GPUFrame TraceBrowserClient::frame(const GPUFrameTarget& target)
{
    refresh_rows();
    const double scale = m_size.width > 0 && target.pixel_width > 0
        ? static_cast<double>(target.pixel_width) / m_size.width
        : (target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0);

    // The traces, drawn into their rectangle
    const GPURect traceRect = to_pixels(m_layout.traces, scale);
    GPUFrameTarget traceTarget = target;
    traceTarget.pixel_width = traceRect.width;
    traceTarget.pixel_height = traceRect.height;
    traceTarget.device_pixel_ratio = scale;
    GPUFrame frame = m_trace.frame(traceTarget);
    frame.pixel_width = target.pixel_width;
    frame.pixel_height = target.pixel_height;
    frame.device_pixel_ratio = scale;
    if (frame.passes.empty()) {
        GPUPass& pass = frame.passes.emplace_back();
        pass.clear_color = m_trace.style().background;
        pass.clear_depth = false;
    }
    GPUPass& pass = frame.passes.front();
    for (GPUDraw& draw : pass.draws) {
        draw.viewport = traceRect;
        draw.scissor = traceRect;
    }

    // Where the source holds no samples yet, the overview of the whole recording stands in for them
    if (samples_missing()) {
        Canvas canvas(m_layout.traces.width, m_layout.traces.height);
        canvas.translate(-m_layout.traces.x, -m_layout.traces.y);
        draw_stand_in(canvas);
        pass.draws.push_back(chrome_draw(4, m_layout.traces, canvas.take(), scale));
        m_untracked = true;
        m_standInShown = true;
    } else if (m_standInShown) {
        m_untracked = true;
        m_standInShown = false;
    }

    // What the active tool shows over the traces: a box, a span, cursors
    if (!m_tool.empty() && m_tool != trace_tool::navigate && !m_layout.traces.empty()) {
        Canvas canvas(m_layout.traces.width, m_layout.traces.height);
        canvas.set_antialiasing(true);
        canvas.translate(-m_layout.traces.x, -m_layout.traces.y);
        draw_tool(canvas);
        pass.draws.push_back(chrome_draw(5, m_layout.traces, canvas.take(), scale));
    }

    // Labels, ruler and bars, each a figure on its rectangle
    const Rect& layoutLabels = m_layout.labels;
    const double width = m_size.width;
    const double height = m_size.height;
    const double bottomTop = m_layout.overview.height > 0.0 ? m_layout.overview.y : m_layout.time_scrollbar.y;
    const std::array<Rect, 4> regions = {
        Rect{0.0, 0.0, layoutLabels.width, layoutLabels.bottom()},
        Rect{m_layout.ruler.x, 0.0, std::max(width - m_layout.ruler.x, 0.0), m_layout.ruler.height},
        m_layout.channel_scrollbar,
        Rect{0.0, bottomTop, width, std::max(height - bottomTop, 0.0)},
    };
    for (std::size_t index = 0; index < regions.size(); ++index) {
        const Rect& region = regions[index];
        if (region.width < 1.0 || region.height < 1.0) {
            continue;
        }
        Canvas canvas(region.width, region.height);
        canvas.translate(-region.x, -region.y);
        switch (index) {
            case 0:
                draw_header(canvas);
                draw_labels(canvas);
                break;
            case 1:
                draw_ruler(canvas);
                draw_corner(canvas);
                break;
            case 2:
                draw_channel_scrollbar(canvas);
                break;
            default:
                draw_overview(canvas);
                draw_bottom_bar(canvas);
                break;
        }
        pass.draws.push_back(chrome_draw(index, region, canvas.take(), scale));
    }

    // The damage, when every change since the last frame was tracked: columns of the traces, the ruler and the
    // chrome whose drawing changed
    const auto chromeChanged = [this](std::size_t index) {
        const GPUTexture* texture = m_chromeTextures[index] != 0 ? m_trace.builder().resources().texture(m_chromeTextures[index]) : nullptr;
        return texture != nullptr && texture->revision != m_chromeRevisions[index];
    };
    if (!m_untracked && (!m_changedSamples.empty() || m_rulerChanged)) {
        std::vector<GPURect> damage;
        const double spp = view().samples_per_pixel();
        const Rect& traces = m_layout.traces;
        for (const SampleSpan& span : m_changedSamples) {
            if (spp <= 0.0) {
                break;
            }
            // A margin for the width of lines, the cursor and antialiasing
            const double left = std::max(traces.x, traces.x + (span.first - view().scroll_sample()) / spp - 3.0);
            const double right = std::min(traces.right(), traces.x + (span.last + 1.0 - view().scroll_sample()) / spp + 3.0);
            if (right > left) {
                add_damage(damage, to_pixels(Rect{left, traces.y, right - left, traces.height}, scale));
            }
        }
        if (m_rulerChanged) {
            add_damage(damage, to_pixels(regions[1], scale));
        }
        for (std::size_t index = 0; index < regions.size(); ++index) {
            if (chromeChanged(index)) {
                add_damage(damage, to_pixels(regions[index], scale));
            }
        }
        frame.damage = std::move(damage);
    }
    for (std::size_t index = 0; index < m_chromeTextures.size(); ++index) {
        const GPUTexture* texture = m_chromeTextures[index] != 0 ? m_trace.builder().resources().texture(m_chromeTextures[index]) : nullptr;
        m_chromeRevisions[index] = texture != nullptr ? texture->revision : 0;
    }
    m_changedSamples.clear();
    m_rulerChanged = false;
    m_untracked = false;
    return frame;
}

//=============================================================================================================

GPUDraw TraceBrowserClient::chrome_draw(std::size_t index, const Rect& rect, DisplayList list, double scale)
{
    GPUResources& resources = m_trace.builder().resources();
    GpuHandle& texture = m_chromeTextures[index];
    if (texture == 0) {
        texture = resources.create_texture(GPUTexture{std::move(list), scale});
    } else {
        resources.set_texture(texture, std::move(list), scale);
    }
    TraceOverlayUniforms uniforms;
    uniforms.view_width = static_cast<float>(rect.width);
    uniforms.overlay_total_samples = static_cast<float>(rect.width);
    GPUDraw draw;
    draw.pipeline = m_chromePipeline;
    draw.vertex_buffers = {m_chromeQuad};
    draw.count = 4;
    draw.set_uniforms(2, uniforms);
    draw.textures = {{1, texture}};
    draw.viewport = to_pixels(rect, scale);
    draw.scissor = draw.viewport;
    return draw;
}

//=============================================================================================================

void TraceBrowserClient::draw_header(Canvas& canvas) const
{
    const Rect& header = m_layout.header;
    if (header.empty()) {
        return;
    }
    const double timeHeight = std::min(m_metrics.ruler_time_height, header.height);
    canvas.fill_rect({header.x, header.y, header.width, timeHeight}, Brush::solid(m_colors.ruler_time));
    canvas.fill_rect({header.x, header.y + timeHeight, header.width, header.height - timeHeight}, Brush::solid(m_colors.ruler_stim));
    line(canvas, {header.x, header.y + timeHeight + 0.5}, {header.right(), header.y + timeHeight + 0.5}, m_colors.rule);
    line(canvas, {header.right() - 0.5, header.y}, {header.right() - 0.5, header.bottom()}, m_colors.edge);

    text(canvas, {header.x, header.y, header.width, timeHeight / 2.0 + 2.0}, Align::Center, "Time", font_of(10.5, true), m_colors.header_text);
    const char* format = m_timeFormat == TraceTimeFormat::Clock ? "mm:ss.ms" : m_timeFormat == TraceTimeFormat::Samples ? "samples"
                                                                                                                        : "seconds";
    text(canvas, {header.x, header.y + timeHeight / 2.0, header.width, timeHeight / 2.0}, Align::Center, format, font_of(8.5), m_colors.subtle_text);
    text(canvas, {header.x, header.y + timeHeight, header.width, header.height - timeHeight}, Align::Center, "Stim", font_of(9.5, true),
         m_colors.stim_text);
}

//=============================================================================================================

void TraceBrowserClient::draw_labels(Canvas& canvas) const
{
    const Rect& labels = m_layout.labels;
    if (labels.empty()) {
        return;
    }
    canvas.fill_rect(labels, Brush::solid(m_colors.label_background));
    canvas.save();
    canvas.clip_rect(labels);

    if (butterfly_mode()) {
        const std::vector<TypeLane> lanes = type_lanes(m_order);
        if (lanes.empty()) {
            canvas.restore();
            return;
        }
        const double lane = labels.height / static_cast<double>(lanes.size());
        const Font nameFont = font_of(std::clamp(lane * 0.33, 10.5, 17.5), true);
        const Font countFont = font_of(std::clamp(lane * 0.21, 8.5, 12.0));
        for (std::size_t i = 0; i < lanes.size(); ++i) {
            const double top = labels.y + static_cast<double>(i) * lane;
            if (i > 0) {
                line(canvas, {labels.x, top + 0.5}, {labels.right(), top + 0.5}, m_colors.divider);
            }
            canvas.fill_rect({labels.x, top, kStripWidth, lane}, Brush::solid(lanes[i].color));
            const double textWidth = labels.width - kStripWidth - 8.0;
            text(canvas, {labels.x + kStripWidth + 4.0, top + 1.0, textWidth, lane * 0.5}, Align::Left | Align::VCenter, lanes[i].type, nameFont,
                 m_colors.text);
            text(canvas, {labels.x + kStripWidth + 4.0, top + lane * 0.52, textWidth, lane * 0.3}, Align::Left | Align::VCenter,
                 std::format("{} ch", lanes[i].count), countFont, m_colors.muted_text);
        }
        canvas.restore();
        return;
    }

    const int rows = view().visible_rows();
    if (rows <= 0) {
        canvas.restore();
        return;
    }
    const double lane = labels.height / rows;
    const int first = view().first_visible_channel();
    const int firstSample = first_visible_sample();
    const int lastSample = firstSample + visible_sample_count();
    // A lane too low for name, type and level bar shows the name alone, over a thin level bar; the colour strip and
    // the tooltip still tell the type
    const bool compact = lane < 30.0;
    const Font nameFont = compact ? font_of(std::clamp(lane * 0.6, 8.0, 11.5), true) : font_of(std::clamp(lane * 0.29, 9.5, 12.5), true);
    const Font typeFont = font_of(std::clamp(lane * 0.2, 8.0, 10.0));
    const bool reordering = m_labelDrag.active && m_labelDrag.activated && m_labelDrag.reorder;

    for (int i = 0; i < rows; ++i) {
        const int row = first + i;
        const std::optional<TraceSource::Channel> info = m_order.channel(row);
        if (!info) {
            continue;
        }
        const double top = labels.y + i * lane;
        if (i > 0) {
            line(canvas, {labels.x, top + 0.5}, {labels.right(), top + 0.5}, m_colors.divider);
        }
        if (info->bad) {
            canvas.fill_rect({labels.x, top, labels.width, lane}, Brush::solid({255, 225, 225}));
        }
        if (reordering && row == m_labelDrag.row) {
            canvas.fill_rect({labels.x, top, labels.width, lane}, Brush::solid(m_colors.selection));
        }
        canvas.fill_rect({labels.x, top, kStripWidth, lane}, Brush::solid(info->color));

        // The BAD badge where the column has room for it beside the name; else the red name and row say it
        const double textLeft = labels.x + kStripWidth + 4.0;
        const bool badge = info->bad && m_textMetrics != nullptr && labels.right() - textLeft - m_textMetrics->advance(nameFont, info->name) >= kBadBadgeWidth + 8.0;
        if (badge) {
            const Rect box{labels.right() - kBadBadgeWidth - 2.0, top + 2.0, kBadBadgeWidth, kBadBadgeHeight};
            canvas.fill_rect(box, Brush::solid({210, 30, 30}));
            text(canvas, box, Align::Center, "BAD", font_of(8.0, true), Color::white());
        }

        // Name, elided before the badge
        const double gap = badge ? kBadBadgeWidth + 4.0 : 4.0;
        const Rect nameBox{labels.x + kStripWidth + 4.0, top + 1.0, labels.width - kStripWidth - gap - 4.0, compact ? lane - 4.0 : lane * 0.48};
        text(canvas, nameBox, Align::Left | Align::VCenter, elided(*m_textMetrics, nameFont, info->name, nameBox.width), nameFont,
             info->bad ? Color{180, 20, 20} : m_colors.text);

        // Below the name, on one line: the short type ("grad", "mag", "eeg"; "deriv" for a derived channel) and the RMS
        // level of the visible window as a bar after it. A low lane shows the name over a thin level bar alone
        double barLeft = textLeft;
        if (!compact) {
            std::string type = m_order.is_virtual(row) ? std::string("deriv") : short_type(info->type_label);
            const double lineY = top + lane * 0.52;
            const double lineH = std::min(lane * 0.36, 16.0);
            const double typeWidth = m_textMetrics != nullptr ? m_textMetrics->advance(typeFont, type) + 1.0 : 0.0;
            text(canvas, {textLeft, lineY, typeWidth, lineH}, Align::Left | Align::VCenter, type, typeFont, info->bad ? Color{190, 60, 60} : m_colors.muted_text);
            barLeft = textLeft + typeWidth + 5.0;
        }
        const float rms = firstSample < lastSample ? m_order.rms(row, firstSample, lastSample) : 0.f;
        const double level = info->amplitude_max > 0.f ? std::clamp(static_cast<double>(rms) / info->amplitude_max, 0.0, 1.0) : 0.0;
        const Rect bar = compact ? Rect{textLeft, top + lane - 3.0, labels.right() - 4.0 - textLeft, 2.0}
                                 : Rect{barLeft, top + lane * 0.52 + std::min(lane * 0.36, 16.0) / 2.0 - 1.5, std::max(0.0, labels.right() - 6.0 - barLeft), 3.0};
        canvas.fill_rect(bar, Brush::solid(m_colors.level_track));
        if (level > 0.0) {
            Color color = level < 0.5 ? Color{50, 180, 80} : level < 0.85 ? Color{220, 160, 30}
                                                                          : Color{210, 50, 40};
            if (info->bad) {
                color = {static_cast<std::uint8_t>(color.r * 0.87), static_cast<std::uint8_t>(color.g * 0.87), static_cast<std::uint8_t>(color.b * 0.87)};
            }
            canvas.fill_rect({bar.x, bar.y, bar.width * level, bar.height}, Brush::solid(color));
        }
    }

    // Where a dragged label lands
    if (reordering && m_labelDrag.drop_row >= first && m_labelDrag.drop_row < first + rows) {
        const int offset = m_labelDrag.drop_row - first + (m_labelDrag.drop_row > m_labelDrag.row ? 1 : 0);
        const double y = std::clamp(labels.y + offset * lane, labels.y + 1.0, labels.bottom() - 1.0);
        line(canvas, {labels.x, y}, {labels.right(), y}, {40, 110, 220}, 2.0);
    }
    canvas.restore();
}

//=============================================================================================================

void TraceBrowserClient::draw_ruler(Canvas& canvas) const
{
    const Rect& ruler = m_layout.ruler;
    if (ruler.empty()) {
        return;
    }
    const double timeHeight = std::min(m_metrics.ruler_time_height, ruler.height);
    const double stimHeight = ruler.height - timeHeight;
    canvas.fill_rect({ruler.x, ruler.y, ruler.width, timeHeight}, Brush::solid(m_colors.ruler_time));
    canvas.fill_rect({ruler.x, ruler.y + timeHeight, ruler.width, stimHeight}, Brush::solid(m_colors.ruler_stim));
    line(canvas, {ruler.x, ruler.y + timeHeight + 0.5}, {ruler.right(), ruler.y + timeHeight + 0.5}, m_colors.rule);
    line(canvas, {ruler.x, ruler.bottom() - 0.5}, {ruler.right(), ruler.bottom() - 0.5}, m_colors.edge);

    const double spp = view().samples_per_pixel();
    const double sfreq = view().sfreq();
    if (spp <= 0.0 || sfreq <= 0.0) {
        return;
    }
    canvas.save();
    canvas.clip_rect(ruler);
    const double scroll = view().scroll_sample();
    const auto xOf = [&](double sample) {
        return ruler.x + (sample - scroll) / spp;
    };

    // Reference marks: a line through the ruler and a chip at the top
    const Font markerFont = font_of(9.0, true);
    for (const ReferenceMark& mark : m_referenceMarks) {
        const double x = std::round(xOf(mark.sample)) + 0.5;
        if (x < ruler.x - 2.0 || x > ruler.right() + 2.0) {
            continue;
        }
        line(canvas, {x, ruler.y}, {x, ruler.bottom()}, with_alpha(mark.color, 210));
        const std::string label = mark.label.empty() ? std::to_string(mark.sample) : mark.label;
        const double chipWidth = std::max(20.0, m_textMetrics->advance(markerFont, label) + 10.0);
        const double chipX = std::clamp(x - chipWidth / 2.0, ruler.x + 2.0, std::max(ruler.x + 2.0, ruler.right() - chipWidth - 2.0));
        const Rect chip{chipX, ruler.y + 2.0, chipWidth, 12.0};
        canvas.fill_rect(chip, Brush::solid(with_alpha(mark.color, 220)));
        text(canvas, chip, Align::Center, label, markerFont, Color::white());
    }

    // Event chips in the stimulus lane; a chip that would overlap the previous one keeps only its tick
    constexpr double kChipWidth = 26.0;
    constexpr double kChipHeight = 11.0;
    const double chipY = ruler.y + timeHeight + (stimHeight - kChipHeight) / 2.0;
    double lastChipRight = ruler.x - kChipWidth;
    for (const TraceMarkers::Event& event : m_rulerEvents) {
        const double x = xOf(event.sample);
        if (x < ruler.x - 2.0 || x > ruler.right() + 2.0) {
            continue;
        }
        const double tickX = std::floor(x) + 0.5;
        line(canvas, {tickX, ruler.y + timeHeight}, {tickX, ruler.y + timeHeight + 3.0}, with_alpha(event.color, 200));
        const double chipX = std::max(ruler.x, std::floor(x) - kChipWidth / 2.0);
        if (chipX + kChipWidth > ruler.right() || chipX < lastChipRight + 2.0) {
            continue;
        }
        const Rect chip{chipX, chipY, kChipWidth, kChipHeight};
        canvas.fill_rect(chip, Brush::solid(with_alpha(event.color, 150)));
        text(canvas, chip, Align::Center, event.label.empty() ? std::string("?") : event.label, font_of(9.0, true), Color::white());
        lastChipRight = chipX + kChipWidth;
    }

    // Ticks and time labels
    const Font tickFont = font_of(10.0);
    const double tickBase = ruler.y + timeHeight - 1.0;
    for (const TraceRulerTick& tick : trace_ruler_ticks(scroll, spp, sfreq, view().first_file_sample(), ruler.width, m_timeFormat)) {
        const double x = std::round(ruler.x + tick.x) + 0.5;
        if (!tick.major) {
            line(canvas, {x, tickBase - kMinorTick}, {x, tickBase - 1.0}, m_colors.tick_minor);
            continue;
        }
        line(canvas, {x, tickBase - kMajorTick}, {x, tickBase - 1.0}, m_colors.tick_major);
        if (tick.label.empty()) {
            continue;
        }
        const double labelWidth = m_textMetrics->advance(tickFont, tick.label);
        const double labelX = std::clamp(x - labelWidth / 2.0, ruler.x + 2.0, std::max(ruler.x + 2.0, ruler.right() - labelWidth - 2.0));
        canvas.set_font(tickFont);
        canvas.set_pen(m_colors.tick_label);
        canvas.draw_text(Point{labelX, tickBase - kMajorTick - kLabelGap}, tick.label);
    }
    canvas.restore();
}

//=============================================================================================================

void TraceBrowserClient::draw_corner(Canvas& canvas) const
{
    const Rect& corner = m_layout.corner;
    if (corner.empty()) {
        return;
    }
    const double timeHeight = std::min(m_metrics.ruler_time_height, corner.height);
    canvas.fill_rect({corner.x, corner.y, corner.width, timeHeight}, Brush::solid(m_colors.ruler_time));
    canvas.fill_rect({corner.x, corner.y + timeHeight, corner.width, corner.height - timeHeight}, Brush::solid(m_colors.ruler_stim));
    line(canvas, {corner.x, corner.bottom() - 0.5}, {corner.right(), corner.bottom() - 0.5}, m_colors.edge);
}

//=============================================================================================================

void TraceBrowserClient::draw_channel_scrollbar(Canvas& canvas) const
{
    const Rect& track = m_layout.channel_scrollbar;
    if (track.empty()) {
        return;
    }
    canvas.fill_rect(track, Brush::solid(m_colors.track));
    line(canvas, {track.x + 0.5, track.y}, {track.x + 0.5, track.bottom()}, m_colors.track_edge);
    const TraceScrollBar bar = channel_scrollbar();
    if (bar.maximum > bar.minimum) {
        const Rect thumb = bar.thumb(track).adjusted(3.0, 1.0, -2.0, -1.0);
        const bool dragged = m_thumbDrag.active && m_capture == TraceBrowserPart::ChannelScrollBar;
        rounded(canvas, thumb, 3.0, dragged ? m_colors.thumb_pressed : m_colors.thumb);
    }
}

//=============================================================================================================

void TraceBrowserClient::rebuild_envelope()
{
    const Rect& overview = m_layout.overview;
    int first = 0;
    int last = 0;
    time_range(first, last);
    const int width = static_cast<int>(overview.width);
    const int height = static_cast<int>(overview.height);
    const TraceSource* source = m_order.source();
    std::uint64_t key = m_dataRevision;
    if (m_overview && m_overview->valid() && source != nullptr && m_overview->channels == source->channel_count()) {
        // The envelope of the whole recording does not change with the samples the source holds, only with its
        // channels (types, scales, bad ones)
        const auto mix = [&key](std::uint64_t value) {
            key ^= value + 0x9e3779b97f4a7c15ULL + (key << 6U) + (key >> 2U);
        };
        key = reinterpret_cast<std::uintptr_t>(m_overview.get());
        for (int ch = 0; ch < source->channel_count(); ++ch) {
            if (const std::optional<TraceSource::Channel> info = source->channel(ch)) {
                mix(std::hash<std::string>{}(info->type_label));
                mix(std::hash<float>{}(info->amplitude_max));
                mix((static_cast<std::uint64_t>(info->color.r) << 24U) | (static_cast<std::uint64_t>(info->color.g) << 16U) | (static_cast<std::uint64_t>(info->color.b) << 8U) |
                    (info->bad ? 1U : 0U));
            }
        }
    }
    if (m_envelopeRevision == key && m_envelopeWidth == width && m_envelopeFirst == first && m_envelopeLast == last) {
        return;
    }
    m_envelopeRevision = key;
    m_envelopeWidth = width;
    m_envelopeFirst = first;
    m_envelopeLast = last;
    m_envelope.reset();
    if (!source || width <= 0 || height <= 0 || last <= first || source->channel_count() <= 0) {
        return;
    }

    const TraceOverviewEnvelope envelope = trace_overview_envelope(*source, m_overview.get(), first, last, width);
    if (envelope.types.empty()) {
        return;
    }
    const std::vector<std::vector<float>>& envelopes = envelope.levels;

    // Filled areas from the bottom of each type's lane, blended over the dark ground
    Image image = Image::transparent(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            image.set_pixel(x, y, m_colors.overview_background);
        }
    }
    const double lane = static_cast<double>(height) / static_cast<double>(envelope.types.size());
    for (std::size_t ti = 0; ti < envelope.types.size(); ++ti) {
        const Color color = envelope.colors[ti];
        const auto blend = [](std::uint8_t c, std::uint8_t ground) {
            return static_cast<std::uint8_t>((c * 160 + ground * 95) / 255);
        };
        const Color fill{blend(color.r, m_colors.overview_background.r), blend(color.g, m_colors.overview_background.g), blend(color.b, m_colors.overview_background.b)};
        const double base = static_cast<double>(ti + 1) * lane;
        // The whole recording: the lane scaled to its largest column; samples of the source: relative to the scale
        double full = 1.0;
        if (envelope.binned) {
            const float largest = *std::ranges::max_element(envelopes[ti]);
            full = largest > 0.f ? static_cast<double>(largest) : 1.0;
        }
        for (int x = 0; x < width; ++x) {
            const double bar = std::clamp(static_cast<double>(envelopes[ti][static_cast<std::size_t>(x)]) / full, 0.0, 1.0) * lane * 0.9;
            if (bar < 0.5) {
                continue;
            }
            const int y0 = std::clamp(static_cast<int>(std::lround(base - bar)), 0, height);
            const int y1 = std::clamp(static_cast<int>(std::lround(base)), 0, height);
            for (int y = y0; y < y1; ++y) {
                image.set_pixel(x, y, fill);
            }
        }
    }
    m_envelope = std::make_shared<const Image>(std::move(image));
    m_envelopeTypes = envelope.types;
}

//=============================================================================================================

void TraceBrowserClient::draw_overview(Canvas& canvas)
{
    const Rect& overview = m_layout.overview;
    if (overview.empty()) {
        return;
    }
    rebuild_envelope();
    if (m_envelope) {
        canvas.draw_image(overview, m_envelope);
        const double lane = overview.height / static_cast<double>(std::max<std::size_t>(m_envelopeTypes.size(), 1));
        for (std::size_t i = 0; i < m_envelopeTypes.size(); ++i) {
            text(canvas, {overview.x + 2.0, overview.y + static_cast<double>(i) * lane, 60.0, lane * 0.5}, Align::Left | Align::Top, m_envelopeTypes[i],
                 font_of(9.0), m_colors.overview_text);
        }
    } else {
        canvas.fill_rect(overview, Brush::solid(m_colors.overview_background));
    }

    int first = 0;
    int last = 0;
    time_range(first, last);
    if (last <= first) {
        text(canvas, overview, Align::Center, "No data", font_of(11.0), m_colors.overview_empty_text);
        return;
    }
    canvas.save();
    canvas.clip_rect(overview);
    const double samplesPerPixel = static_cast<double>(last - first) / overview.width;
    const auto xOf = [&](double sample) {
        return overview.x + (sample - first) / samplesPerPixel;
    };
    if (m_trace.markers().annotations_visible()) {
        for (const TraceView::Annotation& annotation : view().annotations()) {
            const double x0 = std::clamp(xOf(annotation.start_sample), overview.x, overview.right());
            const double x1 = std::clamp(xOf(annotation.end_sample), overview.x, overview.right());
            if (x1 > x0) {
                canvas.fill_rect({x0, overview.y, x1 - x0, overview.height}, Brush::solid(with_alpha(annotation.color, 60)));
            }
        }
    }
    for (const TraceMarkers::Event& event : m_rulerEvents) {
        const double x = xOf(event.sample);
        if (x < overview.x || x > overview.right()) {
            continue;
        }
        line(canvas, {std::floor(x) + 0.5, overview.bottom() - 6.0}, {std::floor(x) + 0.5, overview.bottom()}, with_alpha(event.color, 200));
    }

    // The visible window: the rest dimmed, a frame around it
    double viewX = std::clamp(xOf(view().scroll_sample()), overview.x, overview.right());
    const double viewWidth = std::clamp(visible_sample_count() / samplesPerPixel, 2.0, std::max(overview.right() - viewX, 2.0));
    viewX = std::min(viewX, overview.right() - viewWidth);
    const Color dim{0, 0, 0, 100};
    if (viewX > overview.x) {
        canvas.fill_rect({overview.x, overview.y, viewX - overview.x, overview.height}, Brush::solid(dim));
    }
    if (viewX + viewWidth < overview.right()) {
        canvas.fill_rect({viewX + viewWidth, overview.y, overview.right() - viewX - viewWidth, overview.height}, Brush::solid(dim));
    }
    Pen frame{Color{255, 255, 255, 200}};
    frame.width = 1.5;
    canvas.set_pen(frame);
    canvas.set_brush(Brush{});
    canvas.draw_rect({viewX, overview.y + 0.75, viewWidth, overview.height - 1.5});
    canvas.restore();
}

//=============================================================================================================

void TraceBrowserClient::draw_bottom_bar(Canvas& canvas) const
{
    const Rect& track = m_layout.time_scrollbar;
    if (!track.empty()) {
        canvas.fill_rect(track, Brush::solid(m_colors.track));
        line(canvas, {track.x, track.y + 0.5}, {track.right(), track.y + 0.5}, m_colors.track_edge);
        const TraceScrollBar bar = time_scrollbar();
        if (bar.maximum > bar.minimum) {
            const Rect thumb = bar.thumb(track).adjusted(1.0, 3.0, -1.0, -2.0);
            const bool dragged = m_thumbDrag.active && m_capture == TraceBrowserPart::TimeScrollBar;
            rounded(canvas, thumb, 3.0, dragged ? m_colors.thumb_pressed : m_colors.thumb);
        }
    }
    const Rect& button = m_layout.scroll_mode_button;
    if (!button.empty()) {
        const bool channels = view().wheel_scrolls_channels();
        canvas.fill_rect(button, Brush::solid(m_modePressed ? m_colors.button_pressed : channels ? m_colors.button_active
                                                                                                 : m_colors.button));
        line(canvas, {button.x + 0.5, button.y}, {button.x + 0.5, button.bottom()}, m_colors.button_edge);
        line(canvas, {button.x, button.y + 0.5}, {button.right(), button.y + 0.5}, m_colors.track_edge);
        text(canvas, button, Align::Center, channels ? "Ch" : "Time", font_of(9.0, true), m_colors.button_text);
    }
}
