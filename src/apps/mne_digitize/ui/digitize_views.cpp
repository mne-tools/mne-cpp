//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitize_views.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The 2-D views of MNE Digitize.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "digitize_views.h"
#include "digitize_scene.h"

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr double kPad = 20.0;

/** @return @p text cut to @p width with an ellipsis. */
std::string elide(const TextMetrics& metrics, const Font& font, const std::string& text, double width)
{
    if (width <= 0.0) {
        return {};
    }
    if (metrics.advance(font, text) <= width) {
        return text;
    }
    std::string cut = text;
    while (!cut.empty() && metrics.advance(font, cut + "\xE2\x80\xA6") > width) {
        do {
            cut.pop_back();
        } while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80);
        if (!cut.empty() && static_cast<unsigned char>(cut.back()) >= 0xC0) {
            cut.pop_back();
        }
    }
    return cut + "\xE2\x80\xA6";
}

/** @return Metres as millimetres rounded to a tenth, without a sign on zero. */
double tidy_mm(double metres)
{
    return std::round(metres * 10000.0) / 10.0 + 0.0;
}

std::string kind_text(int kind)
{
    switch (kind) {
        case FIFFV_POINT_CARDINAL:
            return "Fiducial";
        case FIFFV_POINT_HPI:
            return "HPI coil";
        case FIFFV_POINT_EEG:
            return "EEG";
        default:
            break;
    }
    return "Head shape";
}

/** What to do for the next point, in the words of the operator. */
std::string instruction(const DigitizationTarget& target)
{
    if (target.repeat) {
        return std::format("Take {} again: touch it with the stylus and press the button.", target.label);
    }
    switch (target.phase) {
        case DigitizationPhase::Fiducials:
            return target.ident == 2 ? std::string("Touch the nasion, the deepest point of the bridge of the nose, and press the button.")
                                     : std::format("Touch the {} preauricular point, in front of the {} ear, and press the button.", target.ident == 1 ? "left" : "right",
                                                   target.ident == 1 ? "left" : "right");
        case DigitizationPhase::HPI:
            return std::format("Touch the centre of HPI coil {} and press the button.", target.ident);
        case DigitizationPhase::EEG:
            return std::format("Touch electrode {} and press the button.", target.label);
        case DigitizationPhase::HeadShape:
            break;
    }
    return "Touch the scalp where no point is yet - forehead, nose and the back of the head - and press the button.";
}

/** A pill of progress: done of total, the current one emphasised. */
double draw_progress(Canvas& canvas, const TextMetrics& metrics, const Theme& t, double x, double y, const std::string& label, int done, int total, bool current)
{
    const Font font = t.font(t.small_font_size, current);
    const std::string text = total > 0 ? std::format("{}  {}/{}", label, done, total) : std::format("{}  {}", label, done);
    const double width = metrics.advance(font, text) + 22.0;
    const bool finished = total > 0 && done >= total;
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(current ? t.accent_subtle : (finished ? with_alpha(t.positive, 30) : t.surface_sunken)));
    canvas.draw_rounded_rect(Rect{x, y, width, 24.0}, 12.0, 12.0);
    canvas.set_font(font);
    canvas.set_pen(current ? t.accent_foreground : (finished ? t.positive : t.muted_text));
    canvas.draw_text(Rect{x, y, width, 24.0}, Align::Center, text);
    return width;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

DigitizeFigure::DigitizeFigure(const DigitizeSession& session)
: m_session(session)
, m_theme(Theme::light(ThemeAccent::Teal))
{
}

//=============================================================================================================

void DigitizeFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    changed();
}

//=============================================================================================================

void DigitizeFigure::refresh()
{
    changed(Change::Bounds);
}

//=============================================================================================================

Rect DigitizeFigure::bounds() const
{
    return {0.0, 0.0, m_width, std::max(m_height, m_contentHeight)};
}

//=============================================================================================================

bool DigitizeFigure::zoomable() const
{
    return false;
}

//=============================================================================================================

void DigitizeFigure::set_content_height(double height) const
{
    if (std::abs(height - m_contentHeight) > 0.5) {
        m_contentHeight = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

void DigitizeFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

void DigitizeNextFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    const Theme& t = m_theme;
    canvas.set_antialiasing(true);
    canvas.fill_rect(Rect{0.0, 0.0, m_width, std::max(m_height, m_contentHeight)}, Brush::solid(t.surface));
    const double width = m_width - 2.0 * kPad;
    const HeadDigitization& digitization = m_session.digitization();
    const DigitizationTarget target = digitization.next_target();
    double y = 16.0;

    // The digitizer
    canvas.set_font(t.font(t.caption_font_size, true));
    canvas.set_pen(t.subtle_text);
    const std::string device = m_session.device().empty() ? std::string("NO DIGITIZER") : (m_session.device() == "simulated" ? std::string("SIMULATED DIGITIZER") : std::string("POLHEMUS FASTRAK"));
    canvas.draw_text(Rect{kPad, y, width, 16.0}, Align::Left | Align::VCenter, std::format("NEXT POINT \xC2\xB7 {}", device));
    y += 24.0;

    // The point, large, with its kind
    const Color tint = digitize_point_color(DigitizationPoint{target.kind, target.ident, target.label, Vector3d::Zero()});
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(with_alpha(tint, 40)));
    canvas.draw_ellipse(Point{kPad + 20.0, y + 22.0}, 20.0, 20.0);
    canvas.set_brush(Brush::solid(tint));
    canvas.draw_ellipse(Point{kPad + 20.0, y + 22.0}, 8.0, 8.0);
    const Font big = t.font(t.display_font_size, true);
    canvas.set_font(big);
    canvas.set_pen(t.text);
    canvas.draw_text(Rect{kPad + 52.0, y, width - 52.0, 30.0}, Align::Left | Align::VCenter, elide(metrics, big, target.label, width - 52.0));
    canvas.set_font(t.font(t.font_size));
    canvas.set_pen(t.muted_text);
    std::string kind = kind_text(target.kind);
    if (target.kind == FIFFV_POINT_EEG) {
        const auto& electrodes = digitization.montage().electrodes;
        const auto found = std::ranges::find(electrodes, target.label, &DigitizationElectrode::name);
        kind = std::format("EEG electrode {} of {} \xC2\xB7 {}", found - electrodes.begin() + 1, electrodes.size(), digitization.montage().name);
    } else if (target.repeat) {
        kind += " \xC2\xB7 again";
    }
    canvas.draw_text(Rect{kPad + 52.0, y + 28.0, width - 52.0, 20.0}, Align::Left | Align::VCenter, elide(metrics, t.font(t.font_size), kind, width - 52.0));
    y += 60.0;

    // What to do, and how far the stylus is from where the point should be
    canvas.set_font(t.font(t.font_size));
    canvas.set_pen(t.text);
    canvas.draw_text(Rect{kPad, y, width, 20.0}, Align::Left | Align::VCenter, elide(metrics, t.font(t.font_size), instruction(target), width));
    y += 24.0;
    const std::optional<Vector3d> stylus = m_session.stylus_head();
    const std::optional<Vector3d> expected = m_session.expected_position(target);
    std::string where = m_session.device().empty() ? std::string("Connect a digitizer to take points.") : std::string("Waiting for the stylus");
    if (stylus && expected) {
        where = std::format("Stylus {:.0f} mm from where {} should be", (*stylus - *expected).norm() * 1000.0, target.label);
    } else if (stylus) {
        where = std::format("Stylus at ({:.0f}, {:.0f}, {:.0f}) mm, head coordinates", stylus->x() * 1000.0, stylus->y() * 1000.0, stylus->z() * 1000.0);
    } else if (!m_session.device().empty() && !digitization.reference_to_head()) {
        where = "The stylus is placed once the LPA, nasion and RPA are taken";
    }
    canvas.set_font(t.font(t.small_font_size));
    canvas.set_pen(t.muted_text);
    canvas.draw_text(Rect{kPad, y, width, 18.0}, Align::Left | Align::VCenter, elide(metrics, t.font(t.small_font_size), where, width));
    y += 30.0;

    // The progress
    int electrodes = 0;
    for (const DigitizationElectrode& electrode : digitization.montage().electrodes) {
        electrodes += std::ranges::find(digitization.skipped(), electrode.name) == digitization.skipped().end() ? 1 : 0;
    }
    double x = kPad;
    x += draw_progress(canvas, metrics, t, x, y, "Fiducials", digitization.count(FIFFV_POINT_CARDINAL), 3, target.phase == DigitizationPhase::Fiducials) + 6.0;
    x += draw_progress(canvas, metrics, t, x, y, "HPI", digitization.count(FIFFV_POINT_HPI), digitization.hpi_count(), target.phase == DigitizationPhase::HPI) + 6.0;
    if (x + 120.0 > kPad + width) {
        x = kPad;
        y += 30.0;
    }
    x += draw_progress(canvas, metrics, t, x, y, "EEG", digitization.count(FIFFV_POINT_EEG), electrodes, target.phase == DigitizationPhase::EEG) + 6.0;
    if (x + 120.0 > kPad + width) {
        x = kPad;
        y += 30.0;
    }
    draw_progress(canvas, metrics, t, x, y, "Head shape", digitization.count(FIFFV_POINT_EXTRA), 0, target.phase == DigitizationPhase::HeadShape);
    y += 38.0;

    // The checks
    const std::vector<DigitizationWarning> warnings = digitization.warnings();
    for (const DigitizationWarning& warning : warnings) {
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(t.warning, 34)));
        canvas.draw_rounded_rect(Rect{kPad, y, width, 44.0}, t.radius_medium, t.radius_medium);
        draw_icon(canvas, Icon::AlertTriangle, Rect{kPad + 10.0, y + 13.0, 18.0, 18.0}, t.warning, 1.8);
        canvas.set_font(t.font(t.small_font_size, true));
        canvas.set_pen(t.text);
        canvas.draw_text(Rect{kPad + 38.0, y + 4.0, width - 46.0, 18.0}, Align::Left | Align::VCenter, elide(metrics, t.font(t.small_font_size, true), warning.message, width - 46.0));
        canvas.set_font(t.font(t.small_font_size));
        canvas.set_pen(t.muted_text);
        canvas.draw_text(Rect{kPad + 38.0, y + 22.0, width - 46.0, 18.0}, Align::Left | Align::VCenter, elide(metrics, t.font(t.small_font_size), warning.hint, width - 46.0));
        y += 50.0;
    }
    if (warnings.empty() && digitization.reference_to_head()) {
        draw_icon(canvas, Icon::CheckCircle, Rect{kPad, y + 1.0, 16.0, 16.0}, t.positive, 1.6);
        canvas.set_font(t.font(t.small_font_size));
        canvas.set_pen(t.muted_text);
        canvas.draw_text(Rect{kPad + 24.0, y, width - 24.0, 18.0}, Align::Left | Align::VCenter, "No check found anything");
        y += 26.0;
    }
    set_content_height(y + 10.0);
}

//=============================================================================================================

void DigitizePointsFigure::set_click_handler(std::function<void(const std::string& label)> clicked)
{
    m_clicked = std::move(clicked);
}

//=============================================================================================================

void DigitizePointsFigure::set_selected(std::string label)
{
    m_selected = std::move(label);
    changed();
}

//=============================================================================================================

bool DigitizePointsFigure::press(Point point, Modifier /*modifiers*/)
{
    for (const auto& [rect, label] : m_rows) {
        if (rect.contains(point) && m_clicked) {
            m_clicked(label);
            return true;
        }
    }
    return false;
}

//=============================================================================================================

void DigitizePointsFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    const Theme& t = m_theme;
    canvas.set_antialiasing(true);
    canvas.fill_rect(Rect{0.0, 0.0, m_width, std::max(m_height, m_contentHeight)}, Brush::solid(t.surface));
    m_rows.clear();
    constexpr double kSide = 12.0;
    const double width = m_width - 2.0 * kSide;
    const HeadDigitization& digitization = m_session.digitization();
    const std::vector<DigitizationDistances> distances = digitization.distances();
    const std::vector<DigitizationWarning> warnings = digitization.warnings();
    const Font caption = t.font(t.caption_font_size, true);
    const Font body = t.font(t.font_size);
    const Font mono = t.mono_font(t.small_font_size);

    // The columns: point, position, to the head shape, to the montage; a narrow list leaves out the position
    const bool positions = width >= 420.0;
    const double labelWidth = width * (positions ? 0.30 : 0.44);
    const double positionWidth = positions ? width * 0.40 : 0.0;
    const double distanceWidth = (width - labelWidth - positionWidth) / 2.0;
    double y = 8.0;
    canvas.set_font(caption);
    canvas.set_pen(t.subtle_text);
    canvas.draw_text(Rect{kSide + 28.0, y, labelWidth - 28.0, 18.0}, Align::Left | Align::VCenter, "POINT");
    if (positions) {
        canvas.draw_text(Rect{kSide + labelWidth, y, positionWidth, 18.0}, Align::Left | Align::VCenter, "HEAD X, Y, Z (MM)");
    }
    canvas.draw_text(Rect{kSide + labelWidth + positionWidth, y, distanceWidth, 18.0}, Align::Right | Align::VCenter, "SPHERE");
    canvas.draw_text(Rect{kSide + labelWidth + positionWidth + distanceWidth, y, distanceWidth - 4.0, 18.0}, Align::Right | Align::VCenter, "MONTAGE");
    y += 24.0;
    const std::vector<DigitizationPoint>& points = digitization.points();
    for (std::size_t n = points.size(); n-- > 0;) {
        const DigitizationPoint& point = points[n];
        const bool flagged = std::ranges::any_of(warnings, [&point](const DigitizationWarning& warning) { return warning.label == point.label; });
        const Rect row{kSide, y, width, 30.0};
        m_rows.emplace_back(row, point.label);
        if (point.label == m_selected) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.selection));
            canvas.draw_rounded_rect(row, t.radius_small, t.radius_small);
        }
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(digitize_point_color(point)));
        canvas.draw_ellipse(Point{row.x + 12.0, y + 15.0}, 5.0, 5.0);
        canvas.set_font(body);
        canvas.set_pen(flagged ? t.negative : t.text);
        canvas.draw_text(Rect{row.x + 28.0, y, labelWidth - 32.0, 30.0}, Align::Left | Align::VCenter, elide(metrics, body, point.label, labelWidth - 32.0));
        canvas.set_font(mono);
        canvas.set_pen(t.muted_text);
        const std::optional<Vector3d> position = positions ? digitization.head_position(point) : std::nullopt;
        const std::string text = position ? std::format("{:7.1f} {:7.1f} {:7.1f}", tidy_mm(position->x()), tidy_mm(position->y()), tidy_mm(position->z())) : std::string("before the fiducials");
        if (positions) {
            canvas.draw_text(Rect{row.x + labelWidth, y, positionWidth, 30.0}, Align::Left | Align::VCenter, text);
        }
        const auto distance_text = [](const std::optional<double>& value) {
            return value ? std::format("{:.1f}", *value) : std::string("\xE2\x80\x93");
        };
        const DigitizationDistances& distance = distances[n];
        const DigitizationThresholds& thresholds = digitization.thresholds();
        canvas.set_pen(distance.head_shape_mm && *distance.head_shape_mm > thresholds.head_shape_mm ? t.negative : t.muted_text);
        canvas.draw_text(Rect{row.x + labelWidth + positionWidth, y, distanceWidth, 30.0}, Align::Right | Align::VCenter, distance_text(distance.head_shape_mm));
        canvas.set_pen(distance.montage_mm && *distance.montage_mm > thresholds.montage_mm ? t.negative : t.muted_text);
        canvas.draw_text(Rect{row.x + labelWidth + positionWidth + distanceWidth, y, distanceWidth - 4.0, 30.0}, Align::Right | Align::VCenter,
                         distance_text(distance.montage_mm));
        y += 30.0;
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line(Point{kSide, y}, Point{kSide + width, y});
    }
    for (const std::string& skipped : digitization.skipped()) {
        canvas.set_font(body);
        canvas.set_pen(t.subtle_text);
        canvas.draw_text(Rect{kSide + 28.0, y, width - 28.0, 28.0}, Align::Left | Align::VCenter, std::format("{} \xC2\xB7 skipped, not on the head", skipped));
        y += 28.0;
    }
    if (points.empty() && digitization.skipped().empty()) {
        canvas.set_font(t.font(t.small_font_size));
        canvas.set_pen(t.muted_text);
        canvas.draw_text(Rect{kSide, y + 8.0, width, 20.0}, Align::Center, "No point taken yet");
        y += 36.0;
    }
    canvas.set_font(t.font(t.caption_font_size));
    canvas.set_pen(t.subtle_text);
    canvas.draw_text(Rect{kSide, y + 6.0, width, 18.0}, Align::Center, "Distances in mm \xC2\xB7 click a point to take it again or remove it");
    set_content_height(y + 36.0);
}
