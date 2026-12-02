//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     figureexporter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Definition of the FigureExporter class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "figureexporter.h"

#include <mne/base/raster_image.h>
#include <mne/viz/figures/figure_writer.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QImage>
#include <QPainter>
#include <QWidget>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

constexpr qreal kPixelRatio = 2.0;

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::filesystem::path FigureExporter::directory()
{
    return FigureWriter::directory();
}

//=============================================================================================================

std::filesystem::path FigureExporter::save(QWidget& widget,
                                           const std::string& name,
                                           const std::string& caption,
                                           const QSize& size)
{
    if (directory().empty()) {
        return {};
    }
    widget.resize(size);
    widget.setAttribute(Qt::WA_DontShowOnScreen);
    widget.show();
    QApplication::processEvents();

    QImage image(size * kPixelRatio, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(kPixelRatio);
    image.fill(Qt::white);
    QPainter painter(&image);
    widget.render(&painter);
    painter.end();
    widget.hide();
    return save(image, name, caption);
}

//=============================================================================================================

std::filesystem::path FigureExporter::save(const QImage& image,
                                           const std::string& name,
                                           const std::string& caption)
{
    if (image.isNull() || !FigureWriter::enabled()) {
        return {};
    }
    // Numbered and written by FigureWriter, so Qt and Qt-free figures of a program share one order
    const QImage figure = image.convertToFormat(QImage::Format_RGB888);
    mne::RasterImage rgb(figure.width(), figure.height());
    for (int y = 0; y < figure.height(); ++y) {
        const auto* line = reinterpret_cast<const std::uint8_t*>(figure.constScanLine(y));
        for (int x = 0; x < figure.width(); ++x) {
            rgb.set_pixel(x, y, mne::RGB{line[3 * x], line[3 * x + 1], line[3 * x + 2]});
        }
    }
    return FigureWriter::save(rgb, name, caption);
}
