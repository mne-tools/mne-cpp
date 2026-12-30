//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     filter_response_figure.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    FilterResponseFigure class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "filter_response_figure.h"
#include "canvas.h"
#include <mne/dsp/filter/filter_design.h>
#include <mne/dsp/filter/filter_kernel.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void FilterResponseFigure::set_filter(const mne::FilterKernel& filter)
{
    const Eigen::RowVectorXcd& spectrum = filter.fft_coefficients();
    if (filter.coefficients().cols() == 0 || spectrum.cols() == 0) {
        return;
    }
    std::vector<double> magnitude;
    magnitude.reserve(static_cast<std::size_t>(spectrum.cols()));
    for (Eigen::Index i = 0; i < spectrum.cols(); ++i) {
        magnitude.push_back(std::abs(spectrum(i)));
    }
    const double nyquist = filter.sampling_frequency() / 2.0;
    std::vector<double> cutoffs;
    cutoffs.reserve(2);
    for (double hz : {filter.highpass_freq(), filter.lowpass_freq()}) {
        if (hz > 0.0 && hz < nyquist) {
            cutoffs.push_back(hz);
        }
    }
    m_plot.set_response(std::move(magnitude), nyquist);
    m_plot.set_cutoffs(std::move(cutoffs));
    m_plot.set_title(filter.name());
    changed();
}

//=============================================================================================================

void FilterResponseFigure::set_filters(const std::vector<const mne::DesignedFilter*>& filters, std::string title)
{
    FilterResponsePlot plot;
    plot.set_colors(m_plot.foreground(), m_plot.cutoff_color());
    plot.set_phase_color(m_plot.foreground());
    plot.set_title(std::move(title));
    plot.set_normalized(false);
    plot.set_floor_db(-120.0);
    plot.set_reference_levels({-3.0, -6.0});
    constexpr std::size_t points = 16385;
    std::vector<double> magnitude(points, 1.0);
    std::vector<double> delay(points);
    mne::Vector<double> impulse(1);
    impulse[0] = 1.0;
    double firstTime = 0.0;
    double sfreq = 0.0;
    std::vector<double> cutoffs;
    std::vector<double> stops;
    for (const mne::DesignedFilter* filter : filters) {
        if (filter == nullptr || filter->sfreq <= 0.0 || (filter->is_fir() && filter->fir.size() == 0)) {
            continue;
        }
        sfreq = filter->sfreq;
        const mne::FilterResponse response = mne::filter_frequency_response(*filter, points);
        for (std::size_t i = 0; i < points; ++i) {
            magnitude[i] *= response.magnitude[i];
            delay[i] += response.delay[i];
        }
        // The impulse response of the cascade: the convolution of the responses
        const mne::ImpulseResponse one = mne::filter_impulse_response(*filter);
        mne::Vector<double> combined(impulse.size() + one.values.size() - 1);
        for (std::size_t i = 0; i < impulse.size(); ++i) {
            for (std::size_t j = 0; j < one.values.size(); ++j) {
                combined[i + j] += impulse[i] * one.values[j];
            }
        }
        impulse = std::move(combined);
        firstTime += one.times[0];
        cutoffs.insert(cutoffs.end(), filter->pass_edges.begin(), filter->pass_edges.end());
        cutoffs.insert(cutoffs.end(), filter->notch_freqs.begin(), filter->notch_freqs.end());
        stops.insert(stops.end(), filter->stop_edges.begin(), filter->stop_edges.end());
    }
    if (sfreq > 0.0) {
        // Group delay in milliseconds where gain is above -60 dB; below, it is not drawn.
        for (std::size_t i = 0; i < points; ++i) {
            delay[i] = magnitude[i] >= 1e-3 ? delay[i] / sfreq * 1000.0 : std::numeric_limits<double>::quiet_NaN();
        }
        plot.set_response(std::move(magnitude), sfreq / 2.0);
        plot.set_group_delay(std::move(delay));
        // Cut to where the response exceeds 1e-3 of its peak
        double peak = 0.0;
        for (double value : impulse.view()) {
            peak = std::max(peak, std::abs(value));
        }
        std::size_t from = 0;
        std::size_t to = impulse.size() - 1;
        while (from < to && std::abs(impulse[from]) < 1e-3 * peak) {
            ++from;
        }
        while (to > from && std::abs(impulse[to]) < 1e-3 * peak) {
            --to;
        }
        std::vector<double> times;
        std::vector<double> values;
        for (std::size_t i = from; i <= to; ++i) {
            times.push_back(firstTime + static_cast<double>(i) / sfreq);
            values.push_back(impulse[i]);
        }
        plot.set_impulse_response(std::move(times), std::move(values));
        plot.set_cutoffs(std::move(cutoffs));
        plot.set_stop_edges(std::move(stops));
    }
    set_plot(std::move(plot));
}

//=============================================================================================================

void FilterResponseFigure::set_plot(FilterResponsePlot plot)
{
    m_plot = std::move(plot);
    changed();
}

//=============================================================================================================

void FilterResponseFigure::set_colors(Color foreground, Color cutoff)
{
    m_plot.set_colors(foreground, cutoff);
    changed();
}

//=============================================================================================================

DisplayList FilterResponseFigure::picture(double width, double height, const TextMetrics& metrics, const Font& font) const
{
    return m_plot.render(width, height, metrics, font);
}

//=============================================================================================================

Rect FilterResponseFigure::bounds() const
{
    return {0.0, 0.0, m_width, m_height};
}

//=============================================================================================================

void FilterResponseFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const
{
    m_plot.draw(canvas, metrics, font);
}

//=============================================================================================================

bool FilterResponseFigure::zoomable() const
{
    return false;
}

//=============================================================================================================

void FilterResponseFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}
