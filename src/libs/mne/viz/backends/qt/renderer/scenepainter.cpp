//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scenepainter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of paint_scene and QtTextMetrics.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scenepainter.h"

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QColor>
#include <QFontMetrics>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QTransform>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace mne::viz::qt;

namespace
{

/** A copy of @p image whose corners beyond arcs of @p radius (in the units of @p target) are transparent, anti-aliased. */
viz::Image with_rounded_corners(const viz::Image& image, const viz::Rect& target, double radius)
{
    viz::Image out = image;
    const double rx = target.width > 0.0 ? radius * image.width / target.width : 0.0;
    const double ry = target.height > 0.0 ? radius * image.height / target.height : 0.0;
    if (rx <= 0.0 || ry <= 0.0) {
        return out;
    }
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const double dx = std::max({rx - (x + 0.5), x + 0.5 - (image.width - rx), 0.0}) / rx;
            const double dy = std::max({ry - (y + 0.5), y + 0.5 - (image.height - ry), 0.0}) / ry;
            const double covered = std::clamp((1.0 - std::hypot(dx, dy)) * std::min(rx, ry) + 0.5, 0.0, 1.0);
            viz::Color c = out.pixel(x, y);
            c.a = static_cast<std::uint8_t>(std::lround(c.a * covered));
            out.set_pixel(x, y, c);
        }
    }
    return out;
}

QColor to_qcolor(viz::Color c)
{
    return QColor(c.r, c.g, c.b, c.a);
}

QTransform toQTransform(const viz::Affine2D& t)
{
    return QTransform(t.m11, t.m12, t.m21, t.m22, t.dx, t.dy);
}

QRectF toQRect(const viz::Rect& r)
{
    return QRectF(r.x, r.y, r.width, r.height);
}

QPointF toQPoint(viz::Point p)
{
    return QPointF(p.x, p.y);
}

QPen toQPen(const viz::Pen& pen)
{
    if (!pen.visible()) {
        return QPen(Qt::NoPen);
    }
    Qt::PenStyle style = Qt::SolidLine;
    switch (pen.style) {
        case viz::LineStyle::Dash:
            style = Qt::DashLine;
            break;
        case viz::LineStyle::Dot:
            style = Qt::DotLine;
            break;
        case viz::LineStyle::DashDot:
            style = Qt::DashDotLine;
            break;
        case viz::LineStyle::DashDotDot:
            style = Qt::DashDotDotLine;
            break;
        default:
            break;
    }
    const Qt::PenCapStyle cap = pen.cap == viz::LineCap::Flat ? Qt::FlatCap : pen.cap == viz::LineCap::Round ? Qt::RoundCap
                                                                                                             : Qt::SquareCap;
    const Qt::PenJoinStyle join = pen.join == viz::LineJoin::Miter ? Qt::MiterJoin : pen.join == viz::LineJoin::Round ? Qt::RoundJoin
                                                                                                                      : Qt::BevelJoin;
    return QPen(QBrush(to_qcolor(pen.color)), pen.width, style, cap, join);
}

QBrush toQBrush(const viz::Brush& brush)
{
    switch (brush.style) {
        case viz::Brush::Style::Solid:
            return QBrush(to_qcolor(brush.color));
        case viz::Brush::Style::LinearGradient: {
            QLinearGradient gradient(toQPoint(brush.start), toQPoint(brush.end));
            for (const viz::GradientStop& stop : brush.stops) {
                gradient.setColorAt(stop.position, to_qcolor(stop.color));
            }
            return QBrush(gradient);
        }
        default:
            return QBrush(Qt::NoBrush);
    }
}

class Painter
{
public:
    Painter(QPainter& painter, const QFont& baseFont)
    : m_painter(painter)
    , m_base(painter.worldTransform())
    , m_baseOpacity(painter.opacity())
    , m_baseFont(baseFont)
    {
    }

    void draw(const viz::Command& command)
    {
        m_painter.save();
        m_painter.setRenderHint(QPainter::Antialiasing, command.antialias);
        m_painter.setOpacity(m_baseOpacity * command.opacity);
        for (const viz::Clip& clip : command.clips) {
            m_painter.setWorldTransform(toQTransform(clip.transform) * m_base);
            m_painter.setClipRect(toQRect(clip.rect), Qt::IntersectClip);
        }
        m_painter.setWorldTransform(toQTransform(command.transform) * m_base);
        std::visit([this](const auto& shape) { paint(shape); }, command.shape);
        m_painter.restore();
    }

private:
    void paint(const viz::LineShape& line)
    {
        m_painter.setPen(toQPen(line.pen));
        m_painter.drawLine(toQPoint(line.from), toQPoint(line.to));
    }

    void paint(const viz::PathShape& path)
    {
        if (path.cubic) {
            QPainterPath curve(toQPoint(path.points[0]));
            for (std::size_t i = 1; i + 2 < path.points.size(); i += 3) {
                curve.cubicTo(toQPoint(path.points[i]), toQPoint(path.points[i + 1]), toQPoint(path.points[i + 2]));
            }
            if (path.closed) {
                curve.closeSubpath();
            }
            m_painter.setPen(toQPen(path.pen));
            m_painter.setBrush(path.closed ? toQBrush(path.brush) : QBrush(Qt::NoBrush));
            m_painter.drawPath(curve);
            return;
        }
        QPolygonF polygon;
        polygon.reserve(static_cast<qsizetype>(path.points.size()));
        for (const viz::Point& p : path.points) {
            polygon.append(toQPoint(p));
        }
        m_painter.setPen(toQPen(path.pen));
        if (path.closed) {
            m_painter.setBrush(toQBrush(path.brush));
            m_painter.drawPolygon(polygon);
        } else {
            m_painter.setBrush(Qt::NoBrush);
            m_painter.drawPolyline(polygon);
        }
    }

    void paint(const viz::RectShape& rect)
    {
        m_painter.setPen(toQPen(rect.pen));
        m_painter.setBrush(toQBrush(rect.brush));
        if (rect.rx > 0.0 || rect.ry > 0.0) {
            m_painter.drawRoundedRect(toQRect(rect.rect), rect.rx, rect.ry);
        } else if (!rect.pen.visible()) {
            m_painter.fillRect(toQRect(rect.rect), toQBrush(rect.brush));
        } else {
            m_painter.drawRect(toQRect(rect.rect));
        }
    }

    void paint(const viz::EllipseShape& ellipse)
    {
        m_painter.setPen(toQPen(ellipse.pen));
        m_painter.setBrush(toQBrush(ellipse.brush));
        m_painter.drawEllipse(toQPoint(ellipse.center), ellipse.rx, ellipse.ry);
    }

    void paint(const viz::TextShape& text)
    {
        m_painter.setPen(to_qcolor(text.color));
        m_painter.setFont(to_qfont(text.font, m_baseFont));
        const QString string = QString::fromStdString(text.text);
        if (viz::has_flag(text.align, viz::Align::Baseline)) {
            m_painter.drawText(QPointF(text.box.x, text.box.y), string);
        } else {
            m_painter.drawText(toQRect(text.box), static_cast<int>(text.align), string);
        }
    }

    void paint(const viz::ImageShape& shape)
    {
        // Rounded corners: the pixels beyond the arcs become transparent, in the image's own resolution
        const viz::Image rounded = shape.radius > 0.0 ? with_rounded_corners(*shape.image, shape.target, shape.radius) : viz::Image{};
        const viz::Image& image = shape.radius > 0.0 ? rounded : *shape.image;
        const QImage view(image.rgba.data(), image.width, image.height, image.width * 4, QImage::Format_RGBA8888);
        m_painter.setRenderHint(QPainter::SmoothPixmapTransform, shape.smooth);
        m_painter.drawImage(toQRect(shape.target), view);
    }

    QPainter& m_painter;
    QTransform m_base;
    qreal m_baseOpacity;
    QFont m_baseFont;
};

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

void mne::viz::qt::paint_scene(QPainter& painter, const viz::DisplayList& list, const QFont& baseFont)
{
    if (list.background) {
        painter.fillRect(QRectF(0, 0, list.width, list.height), to_qcolor(*list.background));
    }
    Painter backend(painter, baseFont);
    for (const viz::Command& command : list.commands) {
        backend.draw(command);
    }
}

//=============================================================================================================

QFont mne::viz::qt::to_qfont(const viz::Font& font, const QFont& baseFont)
{
    QFont result = baseFont;
    if (!font.family.empty()) {
        result.setFamily(QString::fromStdString(font.family));
    }
    if (font.pixel_size > 0.0) {
        result.setPixelSize(qMax(1, qRound(font.pixel_size)));
    } else if (font.point_size > 0.0) {
        result.setPointSizeF(font.point_size);
    }
    result.setBold(font.bold);
    result.setItalic(font.italic);
    return result;
}

//=============================================================================================================

mne::viz::Font mne::viz::qt::to_scene_font(const QFont& font)
{
    viz::Font result;
    if (font.pixelSize() > 0) {
        result.pixel_size = font.pixelSize();
    } else {
        result.point_size = font.pointSizeF();
    }
    result.bold = font.bold();
    result.italic = font.italic();
    return result;
}

//=============================================================================================================

mne::viz::Color mne::viz::qt::to_scene_color(const QColor& color)
{
    // An invalid colour paints opaque black in QPainter, and its components say so
    const QColor rgb = color.isValid() ? color.toRgb() : color;
    return {static_cast<std::uint8_t>(rgb.red()), static_cast<std::uint8_t>(rgb.green()), static_cast<std::uint8_t>(rgb.blue()),
            static_cast<std::uint8_t>(rgb.alpha())};
}

//=============================================================================================================

mne::viz::LineStyle mne::viz::qt::to_scene_line_style(Qt::PenStyle style)
{
    switch (style) {
        case Qt::NoPen:
            return viz::LineStyle::None;
        case Qt::DashLine:
            return viz::LineStyle::Dash;
        case Qt::DotLine:
            return viz::LineStyle::Dot;
        case Qt::DashDotLine:
            return viz::LineStyle::DashDot;
        case Qt::DashDotDotLine:
            return viz::LineStyle::DashDotDot;
        default:
            return viz::LineStyle::Solid;
    }
}

//=============================================================================================================

QtTextMetrics::QtTextMetrics(const QFont& baseFont)
: m_baseFont(baseFont)
{
}

//=============================================================================================================

double QtTextMetrics::pixel_size(const viz::Font& font) const
{
    const QFont qfont = to_qfont(font, m_baseFont);
    return qfont.pixelSize() > 0 ? qfont.pixelSize() : QFontInfo(qfont).pixelSize();
}

//=============================================================================================================

double QtTextMetrics::advance(const viz::Font& font, std::string_view text) const
{
    return QFontMetrics(to_qfont(font, m_baseFont)).horizontalAdvance(QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size())));
}

//=============================================================================================================

double QtTextMetrics::ascent(const viz::Font& font) const
{
    return QFontMetrics(to_qfont(font, m_baseFont)).ascent();
}

//=============================================================================================================

double QtTextMetrics::descent(const viz::Font& font) const
{
    return QFontMetrics(to_qfont(font, m_baseFont)).descent();
}

//=============================================================================================================

double QtTextMetrics::height(const viz::Font& font) const
{
    return QFontMetrics(to_qfont(font, m_baseFont)).height();
}
