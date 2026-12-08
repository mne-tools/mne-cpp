//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     chart_figure.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ChartFigure class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "chart_figure.h"
#include "canvas.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ChartFigure::ChartFigure(Painter painter)
: m_painter(std::move(painter))
{
}

//=============================================================================================================

void ChartFigure::set_painter(Painter painter)
{
    m_painter = std::move(painter);
    changed();
}

//=============================================================================================================

void ChartFigure::refresh()
{
    changed();
}

//=============================================================================================================

DisplayList ChartFigure::picture(double width, double height, const TextMetrics& metrics, const Font& font) const
{
    Canvas canvas(width, height);
    draw(canvas, metrics, font);
    return canvas.take();
}

//=============================================================================================================

Rect ChartFigure::bounds() const
{
    return {0.0, 0.0, m_width, m_height};
}

//=============================================================================================================

void ChartFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const
{
    if (m_painter) {
        m_painter(canvas, metrics, font);
    }
}

//=============================================================================================================

bool ChartFigure::zoomable() const
{
    return false;
}

//=============================================================================================================

void ChartFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}
