//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_modality_views.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Head position, images, fNIRS, closed loop, connectivity and impedance views of the MNE Scan window.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_modality_views.h"
#include "scan_alpha_replay.h"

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
#include <map>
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

constexpr Color kWell{8, 11, 15};
constexpr Color kWellInk{196, 210, 224};
/** z of the activation map of real-time fMRI. */
constexpr double kActivationThreshold = 4.0;

/** @return The "hot" colour of a power-Doppler value 0..1: black, deep red, orange, yellow, white. */
Color hot_color(double v)
{
    const double x = std::clamp(v, 0.0, 1.0);
    const auto c = [](double value) {
        return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0, 1.0) * 255.0));
    };
    return Color{c(x * 2.6), c(x * 2.6 - 0.95), c(x * 3.0 - 2.0), 255};
}

/** Draws an image well with its captions and returns where the image goes. */
Rect paint_well(Canvas& canvas, const Rect& area, const ChromePainter& painter, const std::vector<std::string>& captions)
{
    const Theme& t = painter.theme();
    const Rect well = area.adjusted(10.0, 10.0, -10.0, -10.0);
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(kWell));
    canvas.draw_rounded_rect(well, 8.0, 8.0);
    const Font font = t.mono_font(t.caption_font_size);
    for (std::size_t i = 0; i < captions.size() && i < 4; ++i) {
        const bool right = i % 2 == 1;
        const bool bottom = i >= 2;
        const Rect box{right ? well.right() - 230.0 : well.x + 12.0, bottom ? well.bottom() - 26.0 : well.y + 10.0, 218.0, 16.0};
        painter.text(box, captions[i], font, kWellInk, (right ? Align::Right : Align::Left) | Align::VCenter);
    }
    return well.adjusted(12.0, 30.0, -12.0, -34.0);
}

/** @return A rectangle of the aspect @p aspect (width over height) centred in @p box. */
Rect fit(const Rect& box, double aspect)
{
    double w = box.width;
    double h = w / std::max(1e-6, aspect);
    if (h > box.height) {
        h = box.height;
        w = h * aspect;
    }
    return Rect{box.center().x - w / 2.0, box.center().y - h / 2.0, w, h};
}

/** @return The pairs of HbO and HbR rows of an fNIRS stream by the source-detector name, in stream order. */
std::vector<std::tuple<std::string, int, int>> haemoglobin_pairs(const ScanStreamData& stream)
{
    std::vector<std::tuple<std::string, int, int>> pairs;
    std::map<std::string, std::size_t> index;
    for (int c = 0; c < static_cast<int>(stream.channels().size()); ++c) {
        const ScanChannel& channel = stream.channels()[static_cast<std::size_t>(c)];
        if (channel.type != ScanChannelType::HbO && channel.type != ScanChannelType::HbR) {
            continue;
        }
        std::string name = channel.name;
        if (const std::size_t space = name.rfind(' '); space != std::string::npos) {
            name = name.substr(0, space);
        }
        auto it = index.find(name);
        if (it == index.end()) {
            it = index.emplace(name, pairs.size()).first;
            pairs.emplace_back(name, -1, -1);
        }
        auto& pair = pairs[it->second];
        if (channel.type == ScanChannelType::HbO) {
            std::get<1>(pair) = c;
        } else {
            std::get<2>(pair) = c;
        }
    }
    return pairs;
}

/** @return A source-detector name for display, e.g. "S1–D1" for "S1_D1". */
std::string pair_label(std::string name)
{
    std::ranges::replace(name, '_', '-');
    if (const std::size_t dash = name.find('-'); dash != std::string::npos) {
        name.replace(dash, 1, "\xE2\x80\x93");
    }
    return name;
}

} // namespace

//=============================================================================================================
// ScanHeadPositionView
//=============================================================================================================

ScanHeadPositionView::ScanHeadPositionView(const Theme& theme)
: ScanView(theme)
{
}

//=============================================================================================================

void ScanHeadPositionView::add_fit(const ScanResultData& result, double time)
{
    const auto version = static_cast<std::uint64_t>(result.scalars["version"].to_integer(0));
    if (version == 0 || version == m_version) {
        return;
    }
    m_version = version;
    m_limit = result.scalars["movement_threshold_mm"].to_double();
    m_rotation = result.scalars["rotation"].to_double();
    m_rotationLimit = result.scalars["rotation_threshold_deg"].to_double();
    m_aboveLimit = result.scalars["large_movement"].to_bool();
    m_trend.emplace_back(time, result.scalars["movement"].to_double(0.0) * 1000.0);
    while (!m_trend.empty() && m_trend.front().first < time - 60.0) {
        m_trend.pop_front();
    }
    m_goodness.assign(result.values.data(), result.values.data() + result.values.size());
    changed();
}

//=============================================================================================================

bool ScanHeadPositionView::above_limit() const
{
    return m_aboveLimit;
}

//=============================================================================================================

double ScanHeadPositionView::displacement() const
{
    return m_trend.empty() ? -1.0 : m_trend.back().second;
}

//=============================================================================================================

double ScanHeadPositionView::worst_goodness() const
{
    return m_goodness.empty() ? -1.0 : *std::ranges::min_element(m_goodness);
}

//=============================================================================================================

std::string ScanHeadPositionView::kind() const
{
    return "head_position";
}

//=============================================================================================================

JSONObject ScanHeadPositionView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("displacement_mm", displacement());
    json.insert("movement_threshold_mm", m_limit);
    json.insert("rotation_deg", m_rotation);
    json.insert("rotation_threshold_deg", m_rotationLimit);
    json.insert("large_movement", m_aboveLimit);
    json.insert("coils", static_cast<std::int64_t>(m_goodness.size()));
    json.insert("worst_goodness", worst_goodness());
    return json;
}

//=============================================================================================================

void ScanHeadPositionView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    if (m_trend.empty()) {
        scan_draw_empty(painter, area, Icon::Head, "No head position yet", "Continuous HPI fits the coils once their frequencies are found in the data.");
        return;
    }
    const double mm = m_trend.back().second;
    painter.text(Rect{area.x + 18.0, area.y + 14.0, area.width - 36.0, 34.0}, std::format("{:.1f} mm", mm), t.mono_font(t.display_font_size), mm > m_limit ? t.negative : t.text);
    painter.text(Rect{area.x + 18.0, area.y + 46.0, area.width - 36.0, 16.0}, std::format("From initial pose · {:.1f}° (limit {}°)", m_rotation, m_rotationLimit), t.font(t.caption_font_size + 0.5), m_rotation > m_rotationLimit ? t.negative : t.muted_text);

    // The coils on the head seen from above; the list beside it when there is room, below it otherwise
    const std::size_t coils = m_goodness.size();
    const bool listBeside = area.width >= 360.0;
    const double listHeight = listBeside ? 0.0 : 24.0 * std::ceil(static_cast<double>(coils) / 2.0) + 8.0;
    const double size = std::clamp(std::min(listBeside ? area.width * 0.48 : area.width - 36.0, area.height * 0.42 - listHeight), 60.0, 260.0);
    const Rect head{area.x + 18.0, area.y + 76.0, size, size};
    const Point c{head.center().x, head.center().y + 4.0};
    const double r = size / 2.0 - 6.0;
    canvas.set_pen(Pen{t.separator, 1.0});
    canvas.set_brush(Brush::solid(t.surface_sunken));
    canvas.draw_ellipse(c, r + 6.0, r + 6.0);
    canvas.set_pen(scan_round_pen(t.is_dark ? t.muted_text : t.border_strong, 1.5));
    canvas.set_brush(Brush::solid(t.surface));
    canvas.draw_ellipse(c, r * 0.80, r * 0.92);
    const std::array<Point, 3> nose = {Point{c.x - r * 0.1, c.y - r * 0.9}, Point{c.x, c.y - r * 1.03}, Point{c.x + r * 0.1, c.y - r * 0.9}};
    canvas.set_brush(Brush{});
    canvas.draw_polyline(nose);
    const double listX = listBeside ? head.right() + 22.0 : area.x + 18.0;
    const double listY = listBeside ? head.y + 6.0 : head.bottom() + 10.0;
    const double columnWidth = listBeside ? area.right() - listX - 18.0 : (area.width - 36.0) / 2.0;
    for (std::size_t i = 0; i < coils; ++i) {
        const double angle = -std::numbers::pi / 2.0 + 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(std::max<std::size_t>(1, coils)) + 0.35;
        const Point q{c.x + std::cos(angle) * r * 0.62, c.y + std::sin(angle) * r * 0.7};
        const double gof = m_goodness[i];
        const bool good = gof >= 0.98;
        const StatusSeverity severity = good ? StatusSeverity::Positive : StatusSeverity::AlarmMedium;
        const Color color = good ? (t.is_dark ? t.lime : t.positive) : t.alarm_medium;
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(color, 46)));
        canvas.draw_ellipse(q, 12.0, 12.0);
        canvas.set_pen(Pen{t.surface, 1.5});
        canvas.set_brush(Brush::solid(color));
        if (good) {
            canvas.draw_ellipse(q, 7.5, 7.5);
        } else {
            const std::array<Point, 3> triangle = {Point{q.x, q.y - 9.5}, Point{q.x + 9.0, q.y + 6.5}, Point{q.x - 9.0, q.y + 6.5}};
            canvas.draw_polygon(triangle);
        }
        const std::string name = std::to_string(i + 1);
        painter.text(Rect{q.x - 8.0, q.y - 8.0 + (good ? 0.0 : 1.5), 16.0, 16.0}, name, t.font(9.5, true), good && t.is_dark ? Color{14, 30, 8} : Color::white(), Align::Center);
        // One row per coil: beside the head in one column, below it in two
        const double rowX = listBeside ? listX : listX + columnWidth * static_cast<double>(i % 2);
        const double rowY = listBeside ? listY + 24.0 * static_cast<double>(i) : listY + 24.0 * std::floor(static_cast<double>(i) / 2.0);
        if (columnWidth >= 90.0) {
            painter.status_mark({rowX + 4.0, rowY + 9.0}, 8.0, severity);
            painter.text(Rect{rowX + 16.0, rowY, 60.0, 18.0}, "Coil " + name, t.font(t.font_size - 0.5), t.muted_text);
            painter.text(Rect{rowX + 16.0, rowY, columnWidth - 28.0, 18.0}, std::format("{:.3f}", gof), t.mono_font(t.font_size - 0.5),
                         good ? t.text : (t.is_dark ? t.alarm_medium : t.warning), Align::Right | Align::VCenter);
        }
    }

    // Displacement over the last minute
    const double top = listBeside ? head.bottom() + 40.0 : head.bottom() + listHeight + 40.0;
    const Rect plot{area.x + 18.0, top, area.width - 36.0, area.bottom() - top - 30.0};
    if (plot.width > 60.0 && plot.height > 30.0) {
        double highest = std::max(0.1, m_limit * 1.2);
        for (const auto& [time, value] : m_trend) {
            highest = std::max(highest, value * 1.1);
        }
        const double now = m_trend.back().first;
        const auto x_of = [&](double time) {
            return plot.x + plot.width * (1.0 - (now - time) / 60.0);
        };
        const auto y_of = [&](double value) {
            return plot.bottom() - value / highest * plot.height;
        };
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(t.alarm_medium, t.is_dark ? 26 : 30)));
        canvas.draw_rect(Rect{plot.x, plot.y, plot.width, std::max(0.0, y_of(m_limit) - plot.y)});
        Pen dashed{with_alpha(t.alarm_medium, 200), 1.0};
        dashed.style = LineStyle::Dash;
        canvas.set_pen(dashed);
        canvas.draw_line({plot.x, y_of(m_limit)}, {plot.right(), y_of(m_limit)});
        painter.text(Rect{plot.right() - 120.0, plot.y - 18.0, 120.0, 14.0}, std::format("{} mm limit", m_limit), t.font(t.caption_font_size - 0.5),
                     t.is_dark ? t.alarm_medium : t.warning, Align::Right | Align::VCenter);
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({plot.x, plot.bottom() + 0.5}, {plot.right(), plot.bottom() + 0.5});
        std::vector<Point> line;
        line.reserve(m_trend.size() + 2);
        for (const auto& [time, value] : m_trend) {
            line.push_back({x_of(time), y_of(value)});
        }
        if (line.size() > 1) {
            std::vector<Point> fill = line;
            fill.push_back({line.back().x, plot.bottom()});
            fill.push_back({line.front().x, plot.bottom()});
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::linear_gradient({0.0, plot.y}, {0.0, plot.bottom()}, {{0.0, with_alpha(t.accent_foreground, 70)}, {1.0, with_alpha(t.accent_foreground, 0)}}));
            canvas.draw_polygon(fill);
            canvas.set_pen(scan_round_pen(t.accent_foreground, 1.8));
            canvas.set_brush(Brush{});
            canvas.draw_polyline(line);
        }
        canvas.set_pen(Pen{t.surface, 2.0});
        canvas.set_brush(Brush::solid(t.accent_foreground));
        canvas.draw_ellipse(line.back(), 4.0, 4.0);
        const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
        painter.text(Rect{plot.x, plot.bottom() + 6.0, 60.0, 14.0}, "-60 s", tickFont, t.subtle_text);
        painter.text(Rect{plot.right() - 60.0, plot.bottom() + 6.0, 60.0, 14.0}, "now", tickFont, t.subtle_text, Align::Right | Align::VCenter);
        painter.text(Rect{plot.x, plot.y - 18.0, 200.0, 14.0}, "Last minute", t.font(t.caption_font_size, true), t.muted_text);
    }
}

//=============================================================================================================
// ScanImageView
//=============================================================================================================

ScanImageView::ScanImageView(const Theme& theme, Mode mode)
: ScanView(theme)
, m_mode(mode)
{
}

//=============================================================================================================

void ScanImageView::set_image(const ScanResultData& result)
{
    if (result.matrix.size() == 0) {
        return;
    }
    m_magnitude = result.matrix;
    m_complex = result.image;
    m_lines = static_cast<int>(result.scalars["lines"].to_integer(-1));
    ++m_frames;
    make_image();
    changed();
}

//=============================================================================================================

void ScanImageView::set_frame(const ScanStreamData& stream)
{
    const ScanStreamGeometry& g = stream.geometry();
    const std::int64_t newest = stream.frames() - 1;
    const int voxels = g.shape[0] * g.shape[1] * std::max(1, g.shape[2]);
    if (newest < 0 || voxels <= 0 || voxels != static_cast<int>(stream.channels().size())) {
        return;
    }
    const std::array<int, 3> shape{g.shape[0], g.shape[1], std::max(1, g.shape[2])};
    if (shape != m_shape || m_cursor[0] < 0) {
        m_cursor = {shape[0] / 2, shape[1] / 2, shape[2] / 2};
    }
    m_shape = shape;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        m_voxel.at(axis) = g.voxel_size.at(axis) > 0.0 ? g.voxel_size.at(axis) : 1.0;
    }
    m_volume.resize(static_cast<std::size_t>(voxels));
    for (int v = 0; v < voxels; ++v) {
        m_volume[static_cast<std::size_t>(v)] = stream.value(v, newest);
    }
    if (m_mode == Mode::Slices) {
        // Activation: the mean of the last volumes against a slow running baseline of every voxel, in units of the
        // noise of that mean. A threshold of z > 4 keeps the noise of tens of thousands of voxels out of the map; the
        // task response of a block design (a few percent, held over several volumes) stands far above it.
        constexpr std::size_t kRecent = 4;
        m_recent.push_back(m_volume);
        while (m_recent.size() > kRecent) {
            m_recent.pop_front();
        }
        m_mean.resize(m_volume.size(), 0.0);
        m_variance.resize(m_volume.size(), 0.0);
        m_activation.assign(m_volume.size(), 0.f);
        const double alpha = m_frames < 10 ? 1.0 / static_cast<double>(m_frames + 1) : 0.03;
        const float maximum = *std::ranges::max_element(m_volume);
        double best = 0.0;
        std::size_t peak = 0;
        for (std::size_t v = 0; v < m_volume.size(); ++v) {
            if (m_frames >= 10 && m_recent.size() == kRecent && m_volume[v] > 0.15f * maximum) {
                double recent = 0.0;
                for (const std::vector<float>& volume : m_recent) {
                    recent += volume[v];
                }
                recent /= static_cast<double>(kRecent);
                const double z = (recent - m_mean[v]) / std::sqrt(std::max(m_variance[v], 1e-12) / static_cast<double>(kRecent));
                m_activation[v] = static_cast<float>(z);
                if (z > best) {
                    best = z;
                    peak = v;
                }
            }
            const double d = m_volume[v] - m_mean[v];
            m_mean[v] += alpha * d;
            m_variance[v] = (1.0 - alpha) * (m_variance[v] + alpha * d * d);
        }
        // The slices follow the peak of a clear activation, so all three views go through it
        m_peak = best;
        if (best > kActivationThreshold + 1.0) {
            const auto nx = static_cast<std::size_t>(m_shape[0]);
            const auto ny = static_cast<std::size_t>(m_shape[1]);
            m_cursor = {static_cast<int>(peak % nx), static_cast<int>((peak / nx) % ny), static_cast<int>(peak / (nx * ny))};
        }
    }
    ++m_frames;
    make_image();
    changed();
}

//=============================================================================================================

void ScanImageView::set_plane(Plane plane)
{
    m_plane = plane;
    make_image();
    changed();
}

//=============================================================================================================

void ScanImageView::set_logarithmic(bool logarithmic)
{
    m_log = logarithmic;
    make_image();
    changed();
}

//=============================================================================================================

void ScanImageView::set_captions(std::vector<std::string> corners)
{
    m_captions = std::move(corners);
    changed();
}

//=============================================================================================================

void ScanImageView::make_image()
{
    m_overlay.reset();
    if (m_mode == Mode::Frame || m_mode == Mode::KSpace) {
        if (m_magnitude.size() == 0) {
            return;
        }
        const auto rows = static_cast<int>(m_magnitude.rows());
        const auto cols = static_cast<int>(m_magnitude.cols());
        m_image = std::make_shared<Image>(Image::transparent(cols, rows));
        if (m_mode == Mode::Frame) {
            const double maximum = std::max(1e-12, m_magnitude.maxCoeff());
            for (int y = 0; y < rows; ++y) {
                for (int x = 0; x < cols; ++x) {
                    const auto g = static_cast<std::uint8_t>(std::lround(std::clamp(m_magnitude(y, x) / maximum, 0.0, 1.0) * 255.0));
                    m_image->set_pixel(x, y, Color{g, g, g, 255});
                }
            }
            return;
        }
        // k-space: the centred 2-D Fourier transform of the complex image (of the magnitude if there is none)
        Eigen::MatrixXcd image = m_complex.size() == m_magnitude.size() ? m_complex : m_magnitude.cast<std::complex<double>>();
        Eigen::FFT<double> fft;
        std::vector<std::complex<double>> in;
        std::vector<std::complex<double>> out;
        for (int y = 0; y < rows; ++y) {
            in.assign(static_cast<std::size_t>(cols), {});
            for (int x = 0; x < cols; ++x) {
                in[static_cast<std::size_t>(x)] = image(y, x) * ((x % 2 == 0) ? 1.0 : -1.0);
            }
            fft.fwd(out, in);
            for (int x = 0; x < cols; ++x) {
                image(y, x) = out[static_cast<std::size_t>(x)];
            }
        }
        for (int x = 0; x < cols; ++x) {
            in.assign(static_cast<std::size_t>(rows), {});
            for (int y = 0; y < rows; ++y) {
                in[static_cast<std::size_t>(y)] = image(y, x) * ((y % 2 == 0) ? 1.0 : -1.0);
            }
            fft.fwd(out, in);
            for (int y = 0; y < rows; ++y) {
                image(y, x) = out[static_cast<std::size_t>(y)];
            }
        }
        Eigen::MatrixXd magnitude = image.cwiseAbs();
        if (m_log) {
            magnitude = magnitude.array().log1p();
        }
        const double maximum = std::max(1e-12, magnitude.maxCoeff());
        for (int y = 0; y < rows; ++y) {
            const bool acquired = m_lines < 0 || y < m_lines;
            for (int x = 0; x < cols; ++x) {
                const double v = std::pow(std::clamp(magnitude(y, x) / maximum, 0.0, 1.0), m_log ? 1.6 : 0.5);
                const double g = acquired ? v * 255.0 : v * 46.0;
                m_image->set_pixel(x, y, Color{static_cast<std::uint8_t>(std::lround(g * 0.86)), static_cast<std::uint8_t>(std::lround(g * 0.97)), static_cast<std::uint8_t>(std::lround(g)), 255});
            }
        }
        return;
    }
    if (m_volume.empty()) {
        return;
    }
    const int nx = m_shape[0];
    const int ny = m_shape[1];
    const int nz = m_shape[2];
    const auto voxel = [&](int x, int y, int z) {
        return static_cast<std::size_t>(x) + static_cast<std::size_t>(nx) * (static_cast<std::size_t>(y) + static_cast<std::size_t>(ny) * static_cast<std::size_t>(z));
    };
    if (m_mode == Mode::Doppler) {
        float maximum = 1e-12f;
        for (const float v : m_volume) {
            maximum = std::max(maximum, v);
        }
        m_image = std::make_shared<Image>(Image::transparent(nx, ny));
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                m_image->set_pixel(x, y, hot_color(std::sqrt(static_cast<double>(m_volume[voxel(x, y, 0)] / maximum))));
            }
        }
        return;
    }
    // A slice through the centre of the volume and its activation
    int width = nx;
    int height = ny;
    if (m_plane == Plane::Sagittal) {
        width = ny;
        height = nz;
    } else if (m_plane == Plane::Coronal) {
        width = nx;
        height = nz;
    }
    const int cx = std::clamp(m_cursor[0], 0, nx - 1);
    const int cy = std::clamp(m_cursor[1], 0, ny - 1);
    const int cz = std::clamp(m_cursor[2], 0, nz - 1);
    const auto index = [&](int u, int v) {
        switch (m_plane) {
            case Plane::Axial:
                return voxel(u, ny - 1 - v, cz);
            case Plane::Sagittal:
                return voxel(cx, u, nz - 1 - v);
            case Plane::Coronal:
                break;
        }
        return voxel(u, cy, nz - 1 - v);
    };
    float maximum = 1e-12f;
    for (const float v : m_volume) {
        maximum = std::max(maximum, v);
    }
    m_image = std::make_shared<Image>(Image::transparent(width, height));
    m_overlay = std::make_shared<Image>(Image::transparent(width, height));
    for (int v = 0; v < height; ++v) {
        for (int u = 0; u < width; ++u) {
            const std::size_t i = index(u, v);
            const auto g = static_cast<std::uint8_t>(std::lround(std::clamp(m_volume[i] / maximum, 0.f, 1.f) * 255.f));
            m_image->set_pixel(u, v, Color{g, g, g, 255});
            if (i < m_activation.size()) {
                const double z = m_activation[i];
                if (z > kActivationThreshold) {
                    const double a = std::clamp((z - kActivationThreshold) / 4.0, 0.0, 1.0);
                    m_overlay->set_pixel(u, v, Color{255, static_cast<std::uint8_t>(std::lround(120.0 + 120.0 * a)), 0, static_cast<std::uint8_t>(std::lround(140.0 + 100.0 * a))});
                }
            }
        }
    }
}

//=============================================================================================================

std::string ScanImageView::kind() const
{
    switch (m_mode) {
        case Mode::Frame:
            return "image";
        case Mode::KSpace:
            return "kspace";
        case Mode::Doppler:
            return "doppler";
        case Mode::Slices:
            break;
    }
    return "slices";
}

//=============================================================================================================

JSONObject ScanImageView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("frames", static_cast<std::int64_t>(m_frames));
    json.insert("image_width", m_image ? m_image->width : 0);
    json.insert("image_height", m_image ? m_image->height : 0);
    if (m_lines >= 0) {
        json.insert("lines", m_lines);
    }
    if (m_mode == Mode::Slices) {
        json.insert("cursor", JSONArray{m_cursor[0], m_cursor[1], m_cursor[2]});
        json.insert("peak_z", m_peak);
    }
    return json;
}

//=============================================================================================================

void ScanImageView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    std::vector<std::string> captions = m_captions;
    if (m_mode == Mode::Slices && m_frames > 0) {
        // The volume and where the slices go through
        captions.resize(4);
        captions[2] = std::format("volume {}", m_frames);
        captions[3] = m_peak > kActivationThreshold ? std::format("peak z {:.1f} \xC2\xB7 {} {} {}", m_peak, m_cursor[0], m_cursor[1], m_cursor[2])
                                                    : std::format("slice {} {} {}", m_cursor[0], m_cursor[1], m_cursor[2]);
    }
    const Rect box = paint_well(canvas, area, painter, captions);
    if (!m_image) {
        painter.text(Rect{box.x, box.center().y - 10.0, box.width, 20.0}, m_mode == Mode::Slices ? "Waiting for the first volume" : "Waiting for the first frame",
                     t.font(t.font_size), kWellInk, Align::Center);
        return;
    }
    double aspect = static_cast<double>(m_image->width) / std::max(1, m_image->height);
    if (m_mode == Mode::Slices) {
        // In millimetres: voxels of a volume are rarely cubes
        const double u = m_plane == Plane::Sagittal ? m_voxel[1] : m_voxel[0];
        const double v = m_plane == Plane::Axial ? m_voxel[1] : m_voxel[2];
        aspect = (m_image->width * u) / std::max(1e-9, m_image->height * v);
    }
    const Rect target = fit(box, aspect);
    canvas.draw_image(target, m_image, m_mode != Mode::KSpace);
    if (m_overlay) {
        canvas.draw_image(target, m_overlay, true);
    }
    if (m_mode == Mode::KSpace && m_lines >= 0 && m_lines < m_image->height) {
        const double y = target.y + target.height * (m_lines + 0.5) / m_image->height;
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(t.ice, 70)));
        canvas.draw_rect(Rect{target.x, y - 3.0, target.width, 6.0});
        canvas.set_brush(Brush::solid(t.ice));
        canvas.draw_rect(Rect{target.x, y - 0.75, target.width, 1.5});
    }
    if (m_mode == Mode::Frame || m_mode == Mode::Slices) {
        // The crosshair: the centre of a frame, the voxel the other slices go through in a volume
        Point cross = target.center();
        if (m_mode == Mode::Slices && m_shape[0] > 0 && m_image) {
            const std::array<double, 2> uv = m_plane == Plane::Axial ? std::array<double, 2>{m_cursor[0] + 0.5, m_shape[1] - m_cursor[1] - 0.5}
                : m_plane == Plane::Sagittal                         ? std::array<double, 2>{m_cursor[1] + 0.5, m_shape[2] - m_cursor[2] - 0.5}
                                                                     : std::array<double, 2>{m_cursor[0] + 0.5, m_shape[2] - m_cursor[2] - 0.5};
            cross = {target.x + target.width * uv[0] / m_image->width, target.y + target.height * uv[1] / m_image->height};
        }
        Pen pen{with_alpha(t.lime, 160), 1.0};
        pen.style = LineStyle::Dash;
        canvas.set_pen(pen);
        canvas.draw_line({cross.x, target.y + 8.0}, {cross.x, target.bottom() - 8.0});
        canvas.draw_line({target.x + 8.0, cross.y}, {target.right() - 8.0, cross.y});
    }
}

//=============================================================================================================
// ScanOptodeView
//=============================================================================================================

ScanOptodeView::ScanOptodeView(const Theme& theme, const ScanStreamData& stream)
: ScanView(theme)
, m_stream(stream)
{
}

//=============================================================================================================

std::vector<std::pair<std::string, double>> ScanOptodeView::update_quality()
{
    m_quality.clear();
    const double sfreq = m_stream.sfreq();
    const std::int64_t newest = m_stream.frames() - 1;
    const auto count = static_cast<std::int64_t>(std::min<double>(static_cast<double>(newest - m_stream.oldest()), 10.0 * sfreq));
    for (const auto& [name, hbo, hbr] : haemoglobin_pairs(m_stream)) {
        // Unknown (-1) until a few heart beats were seen
        if (hbo < 0 || hbr < 0 || count < std::max<std::int64_t>(16, std::llround(5.0 * sfreq))) {
            m_quality.emplace_back(name, -1.0);
            continue;
        }
        // The cardiac band by differences of a smoothed signal: slow drifts and the haemodynamics drop out
        const int smooth = std::max(1, static_cast<int>(std::lround(sfreq / 12.0)));
        std::vector<double> a;
        std::vector<double> b;
        a.reserve(static_cast<std::size_t>(count));
        b.reserve(static_cast<std::size_t>(count));
        double previousA = 0.0;
        double previousB = 0.0;
        for (std::int64_t f = newest - count + smooth; f <= newest; ++f) {
            double sa = 0.0;
            double sb = 0.0;
            for (int k = 0; k < smooth; ++k) {
                sa += m_stream.value(hbo, f - k);
                sb += m_stream.value(hbr, f - k);
            }
            if (f > newest - count + smooth) {
                a.push_back(sa - previousA);
                b.push_back(sb - previousB);
            }
            previousA = sa;
            previousB = sb;
        }
        double ma = 0.0;
        double mb = 0.0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            ma += a[i];
            mb += b[i];
        }
        ma /= static_cast<double>(std::max<std::size_t>(1, a.size()));
        mb /= static_cast<double>(std::max<std::size_t>(1, b.size()));
        double sab = 0.0;
        double saa = 0.0;
        double sbb = 0.0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            sab += (a[i] - ma) * (b[i] - mb);
            saa += (a[i] - ma) * (a[i] - ma);
            sbb += (b[i] - mb) * (b[i] - mb);
        }
        const double correlation = saa > 0.0 && sbb > 0.0 ? sab / std::sqrt(saa * sbb) : 0.0;
        m_quality.emplace_back(name, std::clamp(std::abs(correlation), 0.0, 1.0));
    }
    changed();
    return m_quality;
}

//=============================================================================================================

int ScanOptodeView::poor_channels() const
{
    return static_cast<int>(std::ranges::count_if(m_quality, [](const auto& q) { return q.second >= 0.0 && q.second < 0.5; }));
}

//=============================================================================================================

std::string ScanOptodeView::kind() const
{
    return "optodes";
}

//=============================================================================================================

JSONObject ScanOptodeView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("channels", static_cast<std::int64_t>(m_quality.size()));
    json.insert("poor", poor_channels());
    return json;
}

//=============================================================================================================

void ScanOptodeView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    const auto pairs = haemoglobin_pairs(m_stream);
    if (pairs.empty()) {
        scan_draw_empty(painter, area, Icon::Droplet, "No fNIRS channels", "The optode map needs a stream with HbO and HbR channels.");
        return;
    }
    // Each channel at the midpoint of its source and detector; without positions on a grid
    std::map<std::string, Point> sourcePoints;
    std::map<std::string, Point> detectorPoints;
    const double size = std::min(area.width - 40.0, area.height - 90.0);
    if (size < 60.0) {
        return;
    }
    const Point c{area.x + area.width / 2.0, area.y + 36.0 + size / 2.0};
    const double r = size / 2.0;
    scan_draw_head(canvas, c, r, t.is_dark ? t.muted_text : t.border_strong, t.surface_sunken);
    std::vector<std::string> names;
    names.reserve(pairs.size());
    for (const auto& [name, hbo, hbr] : pairs) {
        names.push_back(name);
    }
    // The optodes where the montage puts them (loc[3..5] and loc[6..8]); without positions on a grid
    const auto optode_names = [](const std::string& name) {
        const std::size_t underscore = name.find('_');
        return underscore == std::string::npos ? std::pair{name, name} : std::pair{name.substr(0, underscore), name.substr(underscore + 1)};
    };
    std::vector<Eigen::Vector3f> optodes;
    std::vector<std::string> optodeNames;
    bool positioned = true;
    for (const auto& [name, hbo, hbr] : pairs) {
        const ScanChannel& channel = m_stream.channels()[static_cast<std::size_t>(hbo >= 0 ? hbo : hbr)];
        positioned = positioned && channel.source.norm() > 1e-6f && channel.detector.norm() > 1e-6f;
        const auto [source, detector] = optode_names(name);
        for (const auto& [optode, position] : {std::pair{"S:" + source, channel.source}, std::pair{"D:" + detector, channel.detector}}) {
            if (std::ranges::find(optodeNames, optode) == optodeNames.end()) {
                optodeNames.push_back(optode);
                optodes.push_back(position);
            }
        }
    }
    if (positioned && optodes.size() >= 2) {
        std::vector<Point> plane = scan_head_plane(optodes);
        double radius = 1e-6;
        for (const Point& p : plane) {
            radius = std::max(radius, std::hypot(p.x, p.y));
        }
        for (std::size_t i = 0; i < plane.size(); ++i) {
            const Point at{c.x + plane[i].x / radius * r * 0.8, c.y - plane[i].y / radius * r * 0.8};
            (optodeNames[i].starts_with("S:") ? sourcePoints : detectorPoints)[optodeNames[i].substr(2)] = at;
        }
    } else {
        const auto columns = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(names.size()))));
        const double offset = std::clamp(r * 0.06, 8.0, 16.0);
        for (std::size_t i = 0; i < names.size(); ++i) {
            const auto col = static_cast<double>(static_cast<int>(i) % columns);
            const double row = std::floor(static_cast<double>(i) / columns);
            const Point at{c.x + (col - (columns - 1) / 2.0) * r * 1.2 / columns, c.y + (row - (columns - 1) / 2.0) * r * 1.2 / columns};
            const auto [source, detector] = optode_names(names[i]);
            sourcePoints.try_emplace(source, Point{at.x - offset, at.y});
            detectorPoints.try_emplace(detector, Point{at.x + offset, at.y});
        }
    }
    // Dense montages get smaller optodes, and their names only where they fit
    double spacing = 2.0 * r;
    std::vector<Point> all;
    for (const auto* points : {&sourcePoints, &detectorPoints}) {
        for (const auto& [name, p] : *points) {
            all.push_back(p);
        }
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        for (std::size_t j = i + 1; j < all.size(); ++j) {
            spacing = std::min(spacing, std::hypot(all[i].x - all[j].x, all[i].y - all[j].y));
        }
    }
    const double marker = std::clamp(spacing * 0.45, 4.0, 10.5);
    const bool labelled = marker >= 8.0;
    // Each channel is a link between its source and detector, coloured by quality; optodes at the ends
    for (std::size_t i = 0; i < names.size(); ++i) {
        const std::size_t underscore = names[i].find('_');
        const std::string source = underscore == std::string::npos ? names[i] : names[i].substr(0, underscore);
        const std::string detector = underscore == std::string::npos ? names[i] : names[i].substr(underscore + 1);
        const auto quality = std::ranges::find(m_quality, names[i], &std::pair<std::string, double>::first);
        const double q = quality == m_quality.end() ? -1.0 : quality->second;
        const Color color = q < 0.0 ? t.border_strong : (q >= 0.8 ? (t.is_dark ? t.lime : t.positive) : (q >= 0.5 ? t.alarm_medium : t.alarm_high));
        canvas.set_pen(scan_round_pen(with_alpha(color, 230), labelled ? 4.0 : 2.5));
        canvas.draw_line(sourcePoints[source], detectorPoints[detector]);
    }
    const Font font = t.font(9.5, true);
    for (const auto& [name, p] : sourcePoints) {
        canvas.set_pen(Pen{t.surface, 1.5});
        canvas.set_brush(Brush::solid(t.trace_color(Theme::TraceType::HbO)));
        canvas.draw_ellipse(p, marker, marker);
        if (labelled) {
            painter.text(Rect{p.x - 12.0, p.y - 8.0, 24.0, 16.0}, name, font, Color::white(), Align::Center);
        }
    }
    for (const auto& [name, p] : detectorPoints) {
        canvas.set_pen(Pen{t.surface, 1.5});
        canvas.set_brush(Brush::solid(t.trace_color(Theme::TraceType::HbR)));
        canvas.draw_rounded_rect(Rect{p.x - marker, p.y - marker, 2.0 * marker, 2.0 * marker}, marker * 0.4, marker * 0.4);
        if (labelled) {
            painter.text(Rect{p.x - 12.0, p.y - 8.0, 24.0, 16.0}, name, font, Color::white(), Align::Center);
        }
    }
    const std::array<std::pair<std::string, StatusSeverity>, 3> legend = {std::pair{std::string("SCI \xE2\x89\xA5 0.8"), StatusSeverity::Positive},
                                                                          std::pair{std::string("0.5\xE2\x80\x93"
                                                                                                "0.8"),
                                                                                    StatusSeverity::AlarmMedium},
                                                                          std::pair{std::string("< 0.5"), StatusSeverity::AlarmHigh}};
    scan_draw_legend(painter, Point{area.x + 16.0, area.bottom() - 28.0}, legend);
}

//=============================================================================================================
// ScanHaemoglobinView
//=============================================================================================================

ScanHaemoglobinView::ScanHaemoglobinView(const Theme& theme, const ScanStreamData& stream)
: ScanView(theme)
, m_stream(stream)
{
}

//=============================================================================================================

void ScanHaemoglobinView::set_visible_rows(int rows)
{
    m_visible = std::max(1, rows);
    changed();
}

//=============================================================================================================

std::string ScanHaemoglobinView::kind() const
{
    return "haemoglobin";
}

//=============================================================================================================

JSONObject ScanHaemoglobinView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("pairs", static_cast<std::int64_t>(haemoglobin_pairs(m_stream).size()));
    json.insert("frames", m_stream.frames());
    return json;
}

//=============================================================================================================

void ScanHaemoglobinView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    const auto pairs = haemoglobin_pairs(m_stream);
    if (pairs.empty() || m_stream.frames() < 2) {
        scan_draw_empty(painter, area, Icon::Droplet, "Waiting for haemoglobin", "HbO and HbR appear when the fNIRS acquisition runs.");
        return;
    }
    const Rect plot{area.x + 86.0, area.y + 54.0, area.width - 100.0, area.height - 84.0};
    if (plot.width < 40.0 || plot.height < 40.0) {
        return;
    }
    const std::int64_t newest = m_stream.frames() - 1;
    const std::int64_t oldest = m_stream.oldest();
    const double history = static_cast<double>(m_stream.capacity()) / m_stream.sfreq();
    const double tNow = m_stream.time_of(newest);
    // The traces fill the window from its left end, the window grows in steps of 30 s up to the history, then scrolls:
    // the axis starts where the data do
    const double tFirst = m_stream.time_of(oldest);
    const double seconds = std::min(history, std::max(30.0, 30.0 * std::ceil((tNow - tFirst) / 30.0)));
    const double tStart = std::max(tFirst, tNow - seconds);
    const auto x_of = [&](double time) {
        return plot.x + (time - tStart) / seconds * plot.width;
    };
    // Task blocks from the triggers
    for (const ScanStreamData::Trigger& trigger : m_stream.triggers()) {
        const double start = m_stream.time_of(trigger.frame);
        const double length = trigger.duration > 0 ? static_cast<double>(trigger.duration) / m_stream.sfreq() : 15.0;
        const double x0 = std::max(plot.x, x_of(start));
        const double x1 = std::min(plot.right(), x_of(start + length));
        if (x1 <= x0) {
            continue;
        }
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(t.ice, t.is_dark ? 22 : 60)));
        canvas.draw_rect(Rect{x0, plot.y, x1 - x0, plot.height});
        painter.text(Rect{x0 + 4.0, plot.bottom() - 16.0, 80.0, 14.0}, "Task", t.font(t.caption_font_size - 0.5, true), t.accent_foreground);
    }
    const int shown = std::min<int>(m_visible, static_cast<int>(pairs.size()));
    const double row = plot.height / shown;
    const Font labelFont = t.mono_font(t.caption_font_size);
    std::vector<Point> line;
    const auto step = std::max<std::int64_t>(1, (newest - oldest) / static_cast<std::int64_t>(std::max(64.0, plot.width)));
    for (int i = 0; i < shown; ++i) {
        const auto& [name, hbo, hbr] = pairs[static_cast<std::size_t>(i)];
        const double cy = plot.y + row * (i + 0.5);
        painter.text(Rect{area.x + 14.0, cy - 8.0, 70.0, 16.0}, pair_label(name), labelFont, t.muted_text);
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({plot.x, cy}, {plot.right(), cy});
        double peak = 1e-12;
        for (const int channel : {hbo, hbr}) {
            if (channel < 0) {
                continue;
            }
            for (std::int64_t f = oldest; f <= newest; f += step) {
                peak = std::max(peak, static_cast<double>(std::abs(m_stream.value(channel, f) - m_stream.value(channel, oldest))));
            }
        }
        for (const auto& [channel, type] : {std::pair{hbo, Theme::TraceType::HbO}, std::pair{hbr, Theme::TraceType::HbR}}) {
            if (channel < 0) {
                continue;
            }
            line.clear();
            const float base = m_stream.value(channel, oldest);
            for (std::int64_t f = oldest; f <= newest; f += step) {
                line.push_back({x_of(m_stream.time_of(f)), cy - (m_stream.value(channel, f) - base) / peak * row * 0.42});
            }
            canvas.save();
            canvas.clip_rect(plot);
            canvas.set_pen(scan_round_pen(t.trace_color(type), 1.3));
            canvas.draw_polyline(line);
            canvas.restore();
        }
    }
    // Legend and time axis
    double x = plot.x - 70.0;
    for (const auto& [label, type] : {std::pair{"HbO", Theme::TraceType::HbO}, std::pair{"HbR", Theme::TraceType::HbR}}) {
        canvas.set_pen(scan_round_pen(t.trace_color(type), 2.2));
        canvas.draw_line({x, area.y + 26.0}, {x + 18.0, area.y + 26.0});
        painter.text(Rect{x + 24.0, area.y + 19.0, 40.0, 14.0}, label, t.font(t.caption_font_size, true), t.muted_text);
        x += 88.0;
    }
    const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
    for (const double time : scan_time_ticks(tStart, seconds, std::clamp(static_cast<int>(plot.width / 70.0), 2, 7))) {
        painter.text(Rect{x_of(time) - 30.0, plot.bottom() + 8.0, 60.0, 14.0}, std::format("{:.0f} s", time), tickFont, t.subtle_text, Align::Center);
    }
}

//=============================================================================================================
// ScanBlockAverageView
//=============================================================================================================

ScanBlockAverageView::ScanBlockAverageView(const Theme& theme, const ScanStreamData& stream)
: ScanView(theme)
, m_stream(stream)
{
}

//=============================================================================================================

void ScanBlockAverageView::set_block(double seconds)
{
    m_block = seconds;
    changed();
}

//=============================================================================================================

std::string ScanBlockAverageView::kind() const
{
    return "block_average";
}

//=============================================================================================================

JSONObject ScanBlockAverageView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("blocks", blocks());
    return json;
}

//=============================================================================================================

double ScanBlockAverageView::block_seconds() const
{
    // The length of the blocks as their triggers give it, else as the setup describes it
    const auto described = std::ranges::find_if(m_stream.triggers(), [](const ScanStreamData::Trigger& trigger) { return trigger.duration > 0; });
    return described != m_stream.triggers().end() && m_stream.sfreq() > 0.0 ? static_cast<double>(described->duration) / m_stream.sfreq() : m_block;
}

//=============================================================================================================

int ScanBlockAverageView::blocks() const
{
    const double sfreq = m_stream.sfreq();
    if (sfreq <= 0.0 || haemoglobin_pairs(m_stream).empty()) {
        return 0;
    }
    const auto pre = static_cast<std::int64_t>(std::llround(2.0 * sfreq));
    const auto post = static_cast<std::int64_t>(std::llround((block_seconds() + 10.0) * sfreq));
    return static_cast<int>(std::ranges::count_if(m_stream.triggers(), [&](const ScanStreamData::Trigger& trigger) {
        return trigger.frame - pre >= m_stream.oldest() && trigger.frame + post < m_stream.frames();
    }));
}

//=============================================================================================================

void ScanBlockAverageView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    const double sfreq = m_stream.sfreq();
    const double block = block_seconds();
    const double before = 2.0;
    const double after = block + 10.0;
    const auto pre = static_cast<std::int64_t>(std::llround(before * sfreq));
    const auto post = static_cast<std::int64_t>(std::llround(after * sfreq));
    const auto pairs = haemoglobin_pairs(m_stream);
    // Epochs of the mean HbO and HbR over all channels, baseline-corrected
    std::array<std::vector<std::vector<double>>, 2> epochs;
    for (const ScanStreamData::Trigger& trigger : m_stream.triggers()) {
        if (trigger.frame - pre < m_stream.oldest() || trigger.frame + post >= m_stream.frames() || pairs.empty()) {
            continue;
        }
        for (int kind = 0; kind < 2; ++kind) {
            std::vector<double> epoch(static_cast<std::size_t>(pre + post + 1), 0.0);
            int used = 0;
            for (const auto& [name, hbo, hbr] : pairs) {
                const int channel = kind == 0 ? hbo : hbr;
                if (channel < 0) {
                    continue;
                }
                double baseline = 0.0;
                for (std::int64_t f = trigger.frame - pre; f < trigger.frame; ++f) {
                    baseline += m_stream.value(channel, f);
                }
                baseline /= static_cast<double>(std::max<std::int64_t>(1, pre));
                for (std::int64_t k = -pre; k <= post; ++k) {
                    epoch[static_cast<std::size_t>(k + pre)] += m_stream.value(channel, trigger.frame + k) - baseline;
                }
                ++used;
            }
            for (double& v : epoch) {
                v = v / std::max(1, used) * 1e6;
            }
            epochs.at(static_cast<std::size_t>(kind)).push_back(std::move(epoch));
        }
    }
    const auto averaged = static_cast<int>(epochs[0].size());
    if (averaged == 0 || sfreq <= 0.0) {
        scan_draw_empty(painter, area, Icon::Activity, "No complete block yet", "The block average appears after the first task block and its recovery.");
        return;
    }
    const Rect plot{area.x + 60.0, area.y + 40.0, area.width - 80.0, area.height - 80.0};
    if (plot.width < 40.0 || plot.height < 40.0) {
        return;
    }
    const auto samples = static_cast<std::size_t>(pre + post + 1);
    std::array<std::vector<double>, 2> mean;
    std::array<std::vector<double>, 2> error;
    double extreme = 1e-3;
    for (std::size_t kind = 0; kind < 2; ++kind) {
        mean.at(kind).assign(samples, 0.0);
        error.at(kind).assign(samples, 0.0);
        for (std::size_t s = 0; s < samples; ++s) {
            double sum = 0.0;
            double squares = 0.0;
            for (const std::vector<double>& epoch : epochs.at(kind)) {
                sum += epoch[s];
                squares += epoch[s] * epoch[s];
            }
            const double n = static_cast<double>(epochs.at(kind).size());
            mean.at(kind)[s] = sum / n;
            const double variance = std::max(0.0, squares / n - mean.at(kind)[s] * mean.at(kind)[s]);
            error.at(kind)[s] = std::sqrt(variance / n);
            extreme = std::max(extreme, std::abs(mean.at(kind)[s]) + error.at(kind)[s]);
        }
    }
    const auto x_of = [&](double time) {
        return plot.x + (time + before) / (before + after) * plot.width;
    };
    const auto y_of = [&](double v) {
        return plot.center().y - v / (extreme * 1.15) * plot.height / 2.0;
    };
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(with_alpha(t.ice, t.is_dark ? 22 : 60)));
    canvas.draw_rect(Rect{x_of(0.0), plot.y, x_of(block) - x_of(0.0), plot.height});
    canvas.set_pen(Pen{t.border_strong, 1.0});
    canvas.draw_line({plot.x, y_of(0.0)}, {plot.right(), y_of(0.0)});
    for (std::size_t kind = 0; kind < 2; ++kind) {
        const Color color = t.trace_color(kind == 0 ? Theme::TraceType::HbO : Theme::TraceType::HbR);
        std::vector<Point> band;
        std::vector<Point> line;
        band.reserve(samples * 2);
        line.reserve(samples);
        for (std::size_t s = 0; s < samples; ++s) {
            const double time = static_cast<double>(static_cast<std::int64_t>(s) - pre) / sfreq;
            band.push_back({x_of(time), y_of(mean.at(kind)[s] + error.at(kind)[s])});
            line.push_back({x_of(time), y_of(mean.at(kind)[s])});
        }
        for (std::size_t s = samples; s-- > 0;) {
            const double time = static_cast<double>(static_cast<std::int64_t>(s) - pre) / sfreq;
            band.push_back({x_of(time), y_of(mean.at(kind)[s] - error.at(kind)[s])});
        }
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(color, t.is_dark ? 50 : 46)));
        canvas.draw_polygon(band);
        canvas.set_pen(scan_round_pen(color, 2.0));
        canvas.set_brush(Brush{});
        canvas.draw_polyline(line);
    }
    const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
    for (int k = 0; k * 5.0 <= after + 1e-9; ++k) {
        const double time = k * 5.0;
        painter.text(Rect{x_of(time) - 30.0, plot.bottom() + 8.0, 60.0, 14.0}, std::format("{:.0f} s", time), tickFont, t.subtle_text, Align::Center);
    }
    painter.text(Rect{area.x + 12.0, area.y + 12.0, 60.0, 14.0}, "\xC2\xB5M", tickFont, t.subtle_text);
    painter.text(Rect{plot.right() - 200.0, area.y + 12.0, 200.0, 14.0}, std::format("{} block{}  \xC2\xB7  mean \xC2\xB1 s.e.", averaged, averaged == 1 ? "" : "s"), t.font(t.caption_font_size), t.subtle_text,
                 Align::Right | Align::VCenter);
}

//=============================================================================================================
// ScanClosedLoopView
//=============================================================================================================

ScanClosedLoopView::ScanClosedLoopView(const Theme& theme)
: ScanView(theme)
{
}

//=============================================================================================================

void ScanClosedLoopView::set_loop(std::vector<Stage> stages, std::string feedback, double budget_ms)
{
    m_stages = std::move(stages);
    m_feedback = std::move(feedback);
    m_budget = budget_ms;
    changed();
}

//=============================================================================================================

double ScanClosedLoopView::latency_ms() const
{
    double sum = 0.0;
    for (const Stage& stage : m_stages) {
        sum += std::max(0.0, stage.latency_ms);
    }
    return sum;
}

//=============================================================================================================

std::string ScanClosedLoopView::kind() const
{
    return "closed_loop";
}

//=============================================================================================================

JSONObject ScanClosedLoopView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("stages", static_cast<std::int64_t>(m_stages.size()));
    json.insert("latency_ms", latency_ms());
    return json;
}

//=============================================================================================================

void ScanClosedLoopView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    if (m_stages.empty()) {
        scan_draw_empty(painter, area, Icon::Zap, "No closed loop", "Load a setup with sequence feedback to see its loop.");
        return;
    }
    const auto n = static_cast<double>(m_stages.size());
    // The arrows between the boxes shorten before the boxes do; a short tile makes the boxes lower, so the loop
    // latency below them stays in view
    const double gap = std::clamp((area.width - 40.0 - 130.0 * n) / std::max(1.0, n - 1.0), 22.0, 34.0);
    const double w = (area.width - 40.0 - gap * (n - 1.0)) / n;
    const double h = std::clamp(area.height - 26.0 - 26.0 - 42.0 - 10.0 - 14.0, 96.0, 122.0);
    const double y = area.y + 26.0;
    if (w < 90.0) {
        // Too narrow for the boxes side by side: the stages as rows
        for (std::size_t i = 0; i < m_stages.size(); ++i) {
            const Stage& s = m_stages[i];
            const Rect row{area.x + 12.0, area.y + 16.0 + static_cast<double>(i) * 48.0, area.width - 24.0, 40.0};
            if (row.bottom() > area.bottom() - 8.0 || row.width < 60.0) {
                break;
            }
            painter.surface(row, 8.0, t.surface, t.border, Theme::Elevation::Raised);
            const Rect badge{row.x + 8.0, row.y + 8.0, 24.0, 24.0};
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.accent_subtle));
            canvas.draw_rounded_rect(badge, 6.0, 6.0);
            painter.icon(s.icon, badge.adjusted(5.0, 5.0, -5.0, -5.0), t.accent_foreground);
            double right = row.right() - 8.0;
            if (s.latency_ms >= 0.0) {
                const std::string latency = std::format("{:.0f} ms", s.latency_ms);
                const double cw = painter.chip_width(latency);
                painter.chip(Rect{right - cw, row.y + 10.0, cw, 20.0}, latency, s.severity);
                right -= cw + 6.0;
            }
            const Font font = t.font(t.font_size, true);
            painter.text(Rect{badge.right() + 8.0, row.y + 11.0, std::max(0.0, right - badge.right() - 8.0), 18.0}, painter.elided(s.name, font, std::max(0.0, right - badge.right() - 8.0)), font, t.text);
        }
        return;
    }
    for (std::size_t i = 0; i < m_stages.size(); ++i) {
        const Stage& s = m_stages[i];
        const Rect box{area.x + 20.0 + static_cast<double>(i) * (w + gap), y, w, h};
        painter.surface(box, 10.0, t.surface, t.border, Theme::Elevation::Raised);
        const Rect badge{box.x + 12.0, box.y + 14.0, 30.0, 30.0};
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(t.accent_subtle));
        canvas.draw_rounded_rect(badge, 8.0, 8.0);
        painter.icon(s.icon, badge.adjusted(7.0, 7.0, -7.0, -7.0), t.accent_foreground);
        if (s.latency_ms >= 0.0) {
            const std::string latency = std::format("{:.0f} ms", s.latency_ms);
            const double cw = painter.chip_width(latency);
            painter.chip(Rect{box.right() - cw - 12.0, box.y + 18.0, cw, 20.0}, latency, s.severity);
        }
        // The name in a smaller size before it is shortened; the detail on up to two lines where the box is high
        const double room = box.width - 20.0;
        Font nameFont = t.font(t.font_size, true);
        if (painter.text_width(nameFont, s.name) > room) {
            nameFont = t.font(t.caption_font_size + 0.5, true);
        }
        const double nameY = box.y + (h >= 110.0 ? 54.0 : 50.0);
        painter.text(Rect{box.x + 10.0, nameY, room, 18.0}, painter.elided(s.name, nameFont, room), nameFont, t.text);
        const Font detailFont = t.font(t.caption_font_size);
        double detailY = nameY + 20.0;
        for (const std::string& line : painter.wrapped(s.detail, detailFont, room, box.bottom() - detailY >= 36.0 ? 2 : 1)) {
            painter.text(Rect{box.x + 10.0, detailY, room, 16.0}, line, detailFont, t.muted_text);
            detailY += 15.0;
        }
        if (i + 1 < m_stages.size()) {
            const double ax = box.right() + 6.0;
            canvas.set_pen(scan_round_pen(t.border_strong, 1.5));
            canvas.draw_line({ax, box.center().y}, {ax + gap - 12.0, box.center().y});
            const std::array<Point, 3> head = {Point{ax + gap - 17.0, box.center().y - 4.5}, Point{ax + gap - 12.0, box.center().y}, Point{ax + gap - 17.0, box.center().y + 4.5}};
            canvas.draw_polyline(head);
        }
    }
    const double left = area.x + 20.0 + w / 2.0;
    const double right = area.x + 20.0 + (n - 1.0) * (w + gap) + w / 2.0;
    const double fy = y + h + 26.0;
    Pen feedback = scan_round_pen(t.lime, 1.8);
    feedback.style = LineStyle::Dash;
    canvas.set_pen(feedback);
    canvas.set_brush(Brush{});
    const std::array<Point, 4> curve = {Point{right, y + h}, Point{right, fy + 6.0}, Point{left, fy + 6.0}, Point{left, y + h}};
    canvas.draw_bezier(curve);
    const std::array<Point, 3> arrow = {Point{left - 5.0, y + h + 7.0}, Point{left, y + h + 1.0}, Point{left + 5.0, y + h + 7.0}};
    canvas.set_pen(scan_round_pen(t.lime, 1.8));
    canvas.draw_polyline(arrow);
    if (!m_feedback.empty()) {
        const Font font = t.font(t.caption_font_size + 0.5, true);
        const double lw = std::min(painter.text_width(font, m_feedback) + 20.0, right - left);
        const Rect pill{(left + right) / 2.0 - lw / 2.0, fy - 6.0, lw, 22.0};
        painter.surface(pill, 11.0, t.surface_raised, with_alpha(t.lime, 160), Theme::Elevation::Flat);
        painter.text(pill, painter.elided(m_feedback, font, lw - 12.0), font, t.is_dark ? t.lime : t.positive, Align::Center);
    }
    const Rect budget{area.x + 20.0, fy + 42.0, area.width - 40.0, 10.0};
    if (budget.bottom() < area.bottom() - 10.0) {
        painter.text(Rect{budget.x, budget.y - 22.0, 320.0, 16.0}, std::format("Loop latency  {:.0f} ms of {:.0f} ms", latency_ms(), m_budget), t.font(t.caption_font_size + 0.5, true),
                     latency_ms() > m_budget ? t.negative : t.text);
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(t.is_dark ? t.border : t.separator));
        canvas.draw_rounded_rect(budget, 5.0, 5.0);
        const std::array<Color, 4> colors = {t.accent_foreground, t.trace_color(Theme::TraceType::MEGMagnetometer), t.trace_color(Theme::TraceType::EOG), t.lime};
        double x = budget.x;
        for (std::size_t i = 0; i < m_stages.size(); ++i) {
            const double pw = std::min(budget.right() - x, budget.width * std::max(0.0, m_stages[i].latency_ms) / std::max(1.0, m_budget));
            if (pw <= 0.0) {
                continue;
            }
            canvas.set_brush(Brush::solid(colors.at(i % colors.size())));
            canvas.draw_rect(Rect{x, budget.y, std::max(0.0, pw - 1.0), budget.height});
            x += pw;
        }
    }
}

//=============================================================================================================
// ScanConnectivityView
//=============================================================================================================

ScanConnectivityView::ScanConnectivityView(const Theme& theme)
: ScanView(theme)
{
}

//=============================================================================================================

void ScanConnectivityView::set_result(std::shared_ptr<const ScanResultData> result)
{
    m_result = std::move(result);
    changed();
}

//=============================================================================================================

std::string ScanConnectivityView::kind() const
{
    return "connectivity";
}

//=============================================================================================================

JSONObject ScanConnectivityView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("nodes", m_result ? static_cast<std::int64_t>(m_result->matrix.rows()) : 0);
    return json;
}

//=============================================================================================================

void ScanConnectivityView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    if (!m_result || m_result->matrix.rows() < 2 || m_result->matrix.rows() != m_result->matrix.cols()) {
        scan_draw_empty(painter, area, Icon::Pipeline, "No network yet", "The network is estimated from the first complete trials.");
        return;
    }
    const Eigen::MatrixXd& m = m_result->matrix;
    const auto n = static_cast<int>(m.rows());
    const double size = std::min(area.width - 40.0, area.height - 60.0);
    const Point c{area.center().x, area.y + 30.0 + size / 2.0};
    const double r = size / 2.0 - 10.0;
    if (r < 20.0) {
        return;
    }
    std::vector<std::tuple<double, int, int>> edges;
    for (int i = 0; i < n; ++i) {
        for (int j = i + 1; j < n; ++j) {
            edges.emplace_back(std::abs(m(i, j)), i, j);
        }
    }
    std::ranges::sort(edges, std::greater{});
    const std::size_t shown = std::min<std::size_t>(edges.size(), static_cast<std::size_t>(std::max(8, n * 2)));
    const double strongest = edges.empty() ? 1.0 : std::max(1e-12, std::get<0>(edges.front()));
    const auto point_of = [&](int i) {
        const double angle = -std::numbers::pi / 2.0 + 2.0 * std::numbers::pi * i / n;
        return Point{c.x + std::cos(angle) * r, c.y + std::sin(angle) * r};
    };
    canvas.set_brush(Brush{});
    for (std::size_t e = shown; e-- > 0;) {
        const auto [weight, i, j] = edges[e];
        const double a = weight / strongest;
        const std::array<Point, 3> curve = {point_of(i), c, point_of(j)};
        canvas.set_pen(Pen{with_alpha(t.accent_foreground, static_cast<std::uint8_t>(std::lround(40.0 + 180.0 * a))), 0.6 + 2.2 * a});
        canvas.draw_bezier(std::array<Point, 4>{curve[0], Point{(curve[0].x + c.x) / 2.0, (curve[0].y + c.y) / 2.0}, Point{(curve[2].x + c.x) / 2.0, (curve[2].y + c.y) / 2.0}, curve[2]});
    }
    canvas.set_pen(Pen{t.surface, 1.0});
    canvas.set_brush(Brush::solid(t.trace_color(Theme::TraceType::MEGGradiometer)));
    for (int i = 0; i < n; ++i) {
        canvas.draw_ellipse(point_of(i), n > 60 ? 2.0 : 3.5, n > 60 ? 2.0 : 3.5);
    }
    painter.text(Rect{area.x + 14.0, area.y + 8.0, area.width - 28.0, 16.0},
                 std::format("{} nodes  \xC2\xB7  strongest {} connections  \xC2\xB7  trial {}", n, shown, m_result->scalars["trial"].to_integer(0)), t.font(t.caption_font_size), t.subtle_text);
}

//=============================================================================================================
// ScanImpedanceView
//=============================================================================================================

ScanImpedanceView::ScanImpedanceView(const Theme& theme)
: ScanView(theme)
{
}

//=============================================================================================================

void ScanImpedanceView::set_electrodes(std::vector<Electrode> electrodes)
{
    m_electrodes = std::move(electrodes);
    changed();
}

//=============================================================================================================

void ScanImpedanceView::set_threshold(double kohm)
{
    m_threshold = kohm;
    changed();
}

//=============================================================================================================

void ScanImpedanceView::set_list(bool list)
{
    m_list = list;
    changed();
}

//=============================================================================================================

int ScanImpedanceView::good() const
{
    return static_cast<int>(std::ranges::count_if(m_electrodes, [this](const Electrode& e) { return e.kohm <= m_threshold; }));
}

//=============================================================================================================

StatusSeverity ScanImpedanceView::severity_of(double kohm) const
{
    return kohm <= m_threshold ? StatusSeverity::Positive : (kohm <= 2.0 * m_threshold ? StatusSeverity::AlarmMedium : StatusSeverity::AlarmHigh);
}

//=============================================================================================================

std::string ScanImpedanceView::kind() const
{
    return "impedance";
}

//=============================================================================================================

JSONObject ScanImpedanceView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("electrodes", count());
    json.insert("good", good());
    json.insert("threshold_kohm", m_threshold);
    return json;
}

//=============================================================================================================

void ScanImpedanceView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    if (m_electrodes.empty()) {
        scan_draw_empty(painter, area, Icon::Target, "No impedances measured", "Measure impedances from the device panel before the acquisition starts.");
        return;
    }
    // The legend stays at the top: toasts appear in the bottom-right corner of the window
    const std::array<std::pair<std::string, StatusSeverity>, 3> legend = {
        std::pair{std::format("\xE2\x89\xA4 {:.0f} k\xCE\xA9", m_threshold), StatusSeverity::Positive},
        std::pair{std::format("{:.0f}\xE2\x80\x93{:.0f} k\xCE\xA9", m_threshold, 2.0 * m_threshold), StatusSeverity::AlarmMedium},
        std::pair{std::format("> {:.0f} k\xCE\xA9", 2.0 * m_threshold), StatusSeverity::AlarmHigh}};
    scan_draw_legend(painter, Point{area.x + 16.0, area.y + 14.0}, legend);
    const Rect content{area.x, area.y + 44.0, area.width, area.height - 44.0};
    if (m_list) {
        double y = content.y + 4.0;
        const double columnWidth = std::max(180.0, content.width / std::max(1.0, std::floor(content.width / 220.0)));
        double x = content.x + 16.0;
        for (const Electrode& e : m_electrodes) {
            if (y + 24.0 > content.bottom()) {
                y = content.y + 4.0;
                x += columnWidth;
            }
            if (x + 120.0 > content.right()) {
                break;
            }
            painter.status_mark({x + 6.0, y + 10.0}, 8.0, severity_of(e.kohm));
            painter.text(Rect{x + 18.0, y, 80.0, 20.0}, e.name, t.font(t.font_size), t.text);
            painter.text(Rect{x + 18.0, y, columnWidth - 40.0, 20.0}, std::format("{:.1f} k\xCE\xA9", e.kohm), t.mono_font(t.font_size), t.muted_text, Align::Right | Align::VCenter);
            y += 24.0;
        }
        return;
    }
    std::vector<Eigen::Vector3f> positions;
    std::vector<std::size_t> placed;
    for (std::size_t i = 0; i < m_electrodes.size(); ++i) {
        if (m_electrodes[i].has_position) {
            positions.push_back(m_electrodes[i].position);
            placed.push_back(i);
        }
    }
    const double size = std::min(content.width - 60.0, content.height - 30.0);
    if (size < 60.0) {
        return;
    }
    const Point c{content.center().x, content.center().y + 6.0};
    const double r = size / 2.0;
    scan_draw_head(canvas, c, r, t.border_strong, t.surface_sunken);
    std::vector<Point> plane;
    if (positions.size() >= 3) {
        plane = scan_head_plane(positions);
        double radius = 1e-6;
        for (const Point& p : plane) {
            radius = std::max(radius, std::hypot(p.x, p.y));
        }
        for (Point& p : plane) {
            p = Point{c.x + p.x / radius * r * 0.86, c.y - p.y / radius * r * 0.86};
        }
    } else {
        placed.clear();
        const auto count = static_cast<double>(m_electrodes.size());
        for (std::size_t i = 0; i < m_electrodes.size(); ++i) {
            const double ring = i < 8 ? 0.35 : 0.75;
            const double angle = 2.0 * std::numbers::pi * static_cast<double>(i) / std::min(count, i < 8 ? 8.0 : count - 8.0);
            plane.push_back(Point{c.x + std::cos(angle) * r * ring, c.y + std::sin(angle) * r * ring});
            placed.push_back(i);
        }
    }
    const double dot = std::clamp(r / 11.0, 12.0, 21.0);
    for (std::size_t k = 0; k < placed.size(); ++k) {
        const Electrode& e = m_electrodes[placed[k]];
        const StatusSeverity severity = severity_of(e.kohm);
        const Color fill = severity == StatusSeverity::Positive ? t.positive : (severity == StatusSeverity::AlarmMedium ? t.alarm_medium : t.alarm_high);
        const Color ink = severity == StatusSeverity::AlarmMedium ? t.alarm_medium_text : Color::white();
        canvas.set_pen(Pen{t.surface, 1.5});
        canvas.set_brush(Brush::solid(fill));
        canvas.draw_ellipse(plane[k], dot, dot);
        painter.text(Rect{plane[k].x - dot, plane[k].y - dot * 0.62, 2.0 * dot, dot * 0.7}, e.name, t.font(9.0, true), ink, Align::Center);
        painter.text(Rect{plane[k].x - dot, plane[k].y + dot * 0.02, 2.0 * dot, dot * 0.6}, std::format("{:.0f}", e.kohm), t.font(8.0), ink, Align::Center);
    }
}

//=============================================================================================================
// ScanAlphaView
//=============================================================================================================

ScanAlphaView::ScanAlphaView(const Theme& theme)
: ScanView(theme)
{
}

//=============================================================================================================

void ScanAlphaView::clear(std::string status)
{
    if (status == "stopped" || status == "lost") {
        m_version = 0;
    }
    if (m_status != status || !m_summary.empty()) {
        m_summary = {};
        m_status = std::move(status);
        changed();
    }
}

//=============================================================================================================

void ScanAlphaView::expire(std::int64_t now_ms)
{
    if (!m_summary.empty() && (now_ms < m_updated || now_ms - m_updated >= 1000)) {
        clear("stale");
    }
}

//=============================================================================================================

void ScanAlphaView::set_result(const JSONObject& summary, std::int64_t now_ms)
{
    if (summary["status"].to_string() != "feedback") {
        clear(summary["status"].to_std_string());
        return;
    }
    const auto& score = summary["z_score"];
    const auto& power = summary["power_v2"];
    const auto version = summary["version"].to_integer();
    if (summary["name"].to_string() != "alpha" || summary["channel"].to_string().empty() || !summary["sample"].is_integer() ||
        summary["sample"].to_integer() < 0 || !summary["version"].is_integer() || version <= 0 ||
        !score.is_number() || !std::isfinite(score.to_double()) || !power.is_number() || !std::isfinite(power.to_double() * 1e12) || power.to_double() < 0) {
        clear("invalid");
        return;
    }
    // Account for time already elapsed before the service answered. Round up to milliseconds
    // and measure from the request to avoid extending the deadline by the round trip.
    const auto age = summary["age_ns"].to_integer();
    if ((summary.contains("age_ns") && !summary["age_ns"].is_integer()) || age < 0 || age >= 1'000'000'000 || version < m_version) {
        clear("stale");
    } else if (version == m_version) {
        expire(now_ms);
    } else {
        m_version = version;
        m_updated = now_ms - (age + 999'999) / 1'000'000;
        m_summary = summary;
        m_status = "feedback";
        changed();
    }
}

//=============================================================================================================

std::string ScanAlphaView::kind() const
{
    return "alpha";
}

//=============================================================================================================

JSONObject ScanAlphaView::inspect() const
{
    auto json = ScanView::inspect();
    json.insert("status", m_status);
    json.insert("level", nullptr);
    if (!m_summary.empty()) {
        json.insert("summary", m_summary);
        json.insert("level", scan_alpha_level(m_summary["z_score"].to_double()));
    }
    return json;
}

//=============================================================================================================

void ScanAlphaView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    if (m_summary.empty()) {
        const auto empty = [&](const char* title, const char* text) {
            scan_draw_empty(painter, area, Icon::Activity, title, text);
        };
        if (m_status == "waiting") {
            empty("Waiting for EEG", "Start acquisition to measure alpha power.");
        } else if (m_status == "calibrating") {
            empty("Calibrating", "Collecting clean windows for the baseline.");
        } else if (m_status == "stopped") {
            empty("Acquisition stopped", "Start again to calibrate a new baseline.");
        } else if (m_status == "zero_variance") {
            empty("Flat baseline", "Check the EEG signal and restart calibration.");
        } else if (m_status == "rejected") {
            empty("Window rejected", "Check electrode contact and avoid movement.");
        } else if (m_status == "gap") {
            empty("Gap in EEG", "Waiting for clean data to recalibrate.");
        } else {
            empty("Feedback unavailable", "Check the EEG source and service connection.");
        }
        return;
    }
    const auto& t = theme();
    const double z = m_summary["z_score"].to_double();
    const double level = scan_alpha_level(z);
    const auto center = area.center();
    const double width = std::clamp(area.width - 44.0, 1.0, 440.0);
    const auto label = [&](double y, const std::string& text, const Font& font, Color ink) {
        const Rect row{center.x - width * 0.5, center.y + y - 18.0, width, 36.0};
        painter.text(row, painter.elided(text, font, width), font, ink, Align::Center);
    };
    const bool compact = area.height < 172 || width < 140;
    const auto caption = t.font(t.caption_font_size, true);
    label(compact ? 0.0 : -22.0, std::format("z = {:+.2f}", z), t.font(compact ? 15.0 : 24.0, true), t.text);
    if (compact) {
        return;
    }
    label(-58.0, std::format("{}  ·  8–13 Hz", m_summary["channel"].to_string()), t.font(t.font_size, true), t.muted_text);
    const Rect track{center.x - width * 0.5, center.y + 6, width, 10.0};
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(t.is_dark ? t.border : t.separator));
    canvas.draw_rounded_rect(track, 5.0, 5.0);
    canvas.set_brush(Brush::solid(t.accent_foreground));
    const double x = track.x + level * width;
    if (level > 0) {
        const double radius = std::min(5.0, level * width * 0.5);
        canvas.draw_rounded_rect({track.x, track.y, level * width, track.height}, radius, radius);
    }
    canvas.set_brush(Brush::solid(t.text));
    canvas.draw_rounded_rect({x - 2.0, track.y - 4.0, 4.0, 18.0}, 2.0, 2.0);
    const Rect ticks{track.x, track.y + 17.0, width, 16.0};
    painter.text(ticks, "−2", caption, t.muted_text, Align::Left | Align::VCenter);
    painter.text(ticks, "Baseline", caption, t.muted_text, Align::Center);
    painter.text(ticks, "+2", caption, t.muted_text, Align::Right | Align::VCenter);
    label(64.0, std::format("{:.3g} µV²", m_summary["power_v2"].to_double() * 1e12), t.mono_font(t.font_size), t.text);
}
