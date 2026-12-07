//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     filterplot.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of the FilterPlot class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "filterplot.h"
#include <mne/viz/backends/qt/renderer/scenepainter.h>

#include <mne/dsp/filter/filter_kernel.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QPainter>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FilterPlot::FilterPlot(QWidget* parent)
: QWidget(parent)
{
}

//=============================================================================================================

void FilterPlot::setFilter(const FilterKernel& filter)
{
    const Eigen::RowVectorXcd& spectrum = filter.fft_coefficients();
    if (filter.coefficients().cols() == 0 || spectrum.cols() == 0) {
        return;
    }
    std::vector<double> magnitude(static_cast<std::size_t>(spectrum.cols()));
    for (Eigen::Index i = 0; i < spectrum.cols(); ++i) {
        magnitude[static_cast<std::size_t>(i)] = std::abs(spectrum(i));
    }
    const double nyquist = filter.sampling_frequency() / 2.0;
    std::vector<double> cutoffs;
    for (double hz : {filter.highpass_freq(), filter.lowpass_freq()}) {
        if (hz > 0.0 && hz < nyquist) {
            cutoffs.push_back(hz);
        }
    }
    m_plot.set_response(std::move(magnitude), nyquist);
    m_plot.set_cutoffs(std::move(cutoffs));
    m_plot.set_title(filter.name());
    update();
}

//=============================================================================================================

mne::viz::DisplayList FilterPlot::figure(const QSize& size) const
{
    viz::FilterResponsePlot printable = m_plot;
    printable.set_colors(viz::Color::black());
    return printable.render(size.width(), size.height(), QtTextMetrics(font()), to_scene_font(font()));
}

//=============================================================================================================

void FilterPlot::paintEvent(QPaintEvent* /*event*/)
{
    // In the palette's text colour, which follows the light or dark style
    viz::FilterResponsePlot onScreen = m_plot;
    onScreen.set_colors(to_scene_color(palette().text().color()));
    QPainter painter(this);
    viz::Canvas canvas(width(), height());
    onScreen.draw(canvas, QtTextMetrics(font()), to_scene_font(font()));
    paint_scene(painter, canvas.display_list(), font());
}
