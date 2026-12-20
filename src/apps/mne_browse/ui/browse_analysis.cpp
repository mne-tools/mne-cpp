//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_analysis.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrowseAnalysis definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "browse_analysis.h"
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>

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

/** @return The type of a channel as the analysis names it: "mag", "grad", "eeg"; empty for others. */
std::string analysis_type(const ChannelInfo& channel)
{
    if (channel.kind == FIFFV_MEG_CH) {
        return channel.unit == FIFF_UNIT_T_M ? "grad" : "mag";
    }
    return channel.kind == FIFFV_EEG_CH ? "eeg" : std::string();
}

/** @return The name, unit and factor to it of a type. */
struct TypeUnit
{
    const char* name;
    const char* unit;
    double factor;
};

TypeUnit type_unit(const std::string& type)
{
    if (type == "grad") {
        return {"Gradiometers", "fT/cm", 1e13};
    }
    if (type == "mag") {
        return {"Magnetometers", "fT", 1e15};
    }
    return {"EEG", "\xC2\xB5V", 1e6};
}

/** @return The position of a sensor on the map, as _auto_topomap_coords with to_sphere: azimuthal, at its polar angle from the vertical scaled by its distance over pi / 2. */
Point map_position(const Vector3d& position, const Vector3d& origin)
{
    return topomap_position(position - origin, Point{origin.x(), origin.y()});
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

BrowseTopomapSensors mne::browse_topomap_sensors(const Info& info, const std::string& type)
{
    BrowseTopomapSensors result;
    result.type = type;
    float radius = 0.0f;
    const Vector3f fitted = SensorFieldMapper::fitSphereOrigin(info, &radius);
    Vector3d origin = fitted.cast<double>();
    if (type != "eeg") {
        // _adjust_meg_sphere: the centre moved to device x/y, z = 0, as MEG positions are in device coordinates
        float centre[3] = {fitted.x(), fitted.y(), fitted.z()};
        Transform::apply_trans(centre, info.dev_head_t.inverted(), true);
        origin = Vector3d(centre[0], centre[1], 0.0);
    }
    result.center = Point{origin.x(), origin.y()};
    result.radius = radius;
    const auto good = [&info](int row) {
        return !std::ranges::contains(info.bads, info.ch_names[static_cast<std::size_t>(row)]);
    };
    if (type == "grad") {
        // Pairs whose names differ only in the last character, as _pair_grad_sensors
        std::map<std::string, std::vector<int>> pairs;
        std::vector<std::string> order;
        for (int row = 0; row < info.nchan; ++row) {
            const ChannelInfo& channel = info.chs[static_cast<std::size_t>(row)];
            if (analysis_type(channel) == "grad" && good(row)) {
                const std::string stem = channel.ch_name.substr(0, channel.ch_name.size() - 1);
                if (!pairs.contains(stem)) {
                    order.push_back(stem);
                }
                pairs[stem].push_back(row);
            }
        }
        for (const std::string& stem : order) {
            const std::vector<int>& rows = pairs[stem];
            if (rows.size() != 2) {
                continue;
            }
            const ChannelInfo& first = info.chs[static_cast<std::size_t>(rows[0])];
            SensorLayout::Sensor sensor;
            sensor.name = first.ch_name;
            sensor.position = map_position(first.chpos.r0.cast<double>(), origin);
            sensor.kind = first.kind;
            sensor.unit = first.unit;
            result.sensors.push_back(std::move(sensor));
            result.rows.push_back(rows);
        }
        return result;
    }
    for (int row = 0; row < info.nchan; ++row) {
        const ChannelInfo& channel = info.chs[static_cast<std::size_t>(row)];
        if (analysis_type(channel) != type || !good(row) || channel.chpos.r0.norm() <= 0.0f) {
            continue;
        }
        SensorLayout::Sensor sensor;
        sensor.name = channel.ch_name;
        sensor.position = map_position(channel.chpos.r0.cast<double>(), origin);
        sensor.kind = channel.kind;
        sensor.unit = channel.unit;
        result.sensors.push_back(std::move(sensor));
        result.rows.push_back({row});
    }
    return result;
}

//=============================================================================================================

std::vector<double> mne::browse_topomap_values(const BrowseTopomapSensors& sensors, const VectorXd& data)
{
    const double factor = type_unit(sensors.type).factor;
    std::vector<double> values;
    values.reserve(sensors.rows.size());
    for (const std::vector<int>& rows : sensors.rows) {
        if (rows.size() == 2) {
            const double a = data(rows[0]);
            const double b = data(rows[1]);
            values.push_back(std::sqrt((a * a + b * b) / 2.0) * factor);
        } else {
            values.push_back(data(rows.front()) * factor);
        }
    }
    return values;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BrowseAnalysis::BrowseAnalysis(BrowseSession& session)
: m_session(session)
, m_theme(Theme::light())
, m_spectrum(std::make_unique<ChartFigure>())
, m_topomap(std::make_unique<TopoMapFigure>())
{
    m_spectrum->set_painter([this](Canvas& canvas, const TextMetrics& metrics, const Font& font) { draw_spectrum(canvas, metrics, font); });
    m_spectrumView = std::make_unique<FigureView>(*m_spectrum, m_theme);
    TopoInterpolatorOptions options;
    options.extrapolation = TopoExtrapolation::Local; // extrapolate="local" of MNE-Python for MEG; "head" is its EEG default
    m_topomap->set_options(options);
    m_topomap->set_resolution(96);
    m_topomapView = std::make_unique<FigureView>(*m_topomap, m_theme);
}

//=============================================================================================================

void BrowseAnalysis::set_theme(const Theme& theme)
{
    m_theme = theme;
    m_spectrumView->set_theme(theme);
    m_topomapView->set_theme(theme);
    m_topomap->set_background(theme.surface);
    m_spectrum->refresh();
}

//=============================================================================================================

void BrowseAnalysis::set_text_metrics(const TextMetrics* metrics)
{
    m_spectrumView->set_text_metrics(metrics);
    m_topomapView->set_text_metrics(metrics);
}

//=============================================================================================================

std::string BrowseAnalysis::show_spectrum(int first, int last, const std::string& type)
{
    if (!m_session.is_open()) {
        return "No recording";
    }
    const int from = std::max(first, m_session.first_sample());
    const int to = last;
    if (to - from + 1 < 16) {
        return "The span is too short for a spectrum: at least 16 samples";
    }
    const Info& info = m_session.info();
    std::vector<int> rows;
    for (int row = 0; row < info.nchan; ++row) {
        if (analysis_type(info.chs[static_cast<std::size_t>(row)]) == type && !std::ranges::contains(info.bads, info.ch_names[static_cast<std::size_t>(row)])) {
            rows.push_back(row);
        }
    }
    if (rows.empty()) {
        return std::format("No good {} channels", type_unit(type).name);
    }
    const MatrixXd segment = m_session.segment(from, to);
    MatrixXd picked(static_cast<Index>(rows.size()), segment.cols());
    m_psdChannels.clear();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        picked.row(static_cast<Index>(i)) = segment.row(rows[i]);
        m_psdChannels.push_back(info.ch_names[static_cast<std::size_t>(rows[i])]);
    }
    // Raw.compute_psd(method="welch"): n_fft = min(2048, n), no overlap, Hamming, the mean of each segment removed
    const int nfft = std::min<int>(2048, static_cast<int>(picked.cols()));
    const Spectrum spectrum = Spectrum::welch(picked, m_session.sfreq(), nfft, 0.0, Spectrum::Hamming, RowVectorXi(), true);
    m_psd = spectrum.matPsd;
    m_frequencies = spectrum.vecFreqs;
    m_spectrumType = type;
    const double t0 = (from - m_session.first_sample()) / m_session.sfreq();
    const double t1 = (to - m_session.first_sample()) / m_session.sfreq();
    m_spectrumTitle = std::format("{} \xC2\xB7 {:.2f}\xE2\x80\x93{:.2f} s", type_unit(type).name, t0, t1);
    m_spectrum->refresh();
    return {};
}

//=============================================================================================================

std::string BrowseAnalysis::show_topomap(int first, int last, const std::string& type)
{
    if (!m_session.is_open()) {
        return "No recording";
    }
    BrowseTopomapSensors sensors = browse_topomap_sensors(m_session.info(), type);
    if (sensors.sensors.size() < 3) {
        return std::format("No {} with positions for a topography", type_unit(type).name);
    }
    const MatrixXd segment = m_session.segment(first, last);
    if (segment.cols() == 0) {
        return "No samples there";
    }
    const VectorXd mean = segment.rowwise().mean();
    m_topomapValues = browse_topomap_values(sensors, mean);
    m_topomapSensors = sensors;
    const TypeUnit unit = type_unit(type);
    const double t0 = (first - m_session.first_sample()) / m_session.sfreq();
    const double t1 = (last - m_session.first_sample()) / m_session.sfreq();
    m_topomapTitle = first == last ? std::format("{} at {:.3f} s", unit.name, t0) : std::format("{}, mean {:.2f}\xE2\x80\x93{:.2f} s", unit.name, t0, t1);
    m_topomap->set_sensors(std::move(sensors.sensors));
    m_topomap->set_head(sensors.center, sensors.radius);
    m_topomap->set_values(m_topomapValues);
    // Gradiometer pairs as RMS: a norm from 0, in Reds as MNE-Python; others signed in RdBu_r
    m_topomap->set_norm(type == "grad");
    m_topomap->set_colormap(type == "grad" ? "Reds" : "RdBu_r");
    m_topomap->set_colorbar_label(unit.unit);
    m_topomap->set_title(m_topomapTitle);
    m_topomap->set_background(m_theme.surface);
    return {};
}

//=============================================================================================================

void BrowseAnalysis::draw_spectrum(Canvas& canvas, const TextMetrics& metrics, const Font& font) const
{
    if (m_psd.size() == 0 || m_frequencies.size() == 0) {
        return;
    }
    const TypeUnit unit = type_unit(m_spectrumType);
    LineChart chart;
    chart.set_title(m_spectrumTitle);
    chart.set_x_label("Frequency (Hz)");
    chart.set_y_label(std::format("{}\xC2\xB2/Hz (dB)", unit.unit));
    std::vector<double> x(static_cast<std::size_t>(m_frequencies.size()));
    for (Index k = 0; k < m_frequencies.size(); ++k) {
        x[static_cast<std::size_t>(k)] = m_frequencies(k);
    }
    // The mean power of the channels and the range of the middle 90 % of them, as MNE-Python's plot with
    // average=True summarises many channels; every channel drawn would hide the shape of the spectrum
    const auto decibel = [](double power) {
        return 10.0 * std::log10(std::max(power, std::numeric_limits<double>::min()));
    };
    std::vector<double> mean(x.size());
    std::vector<double> low(x.size());
    std::vector<double> high(x.size());
    std::vector<double> column(static_cast<std::size_t>(m_psd.rows()));
    for (std::size_t k = 0; k < x.size(); ++k) {
        for (Index row = 0; row < m_psd.rows(); ++row) {
            column[static_cast<std::size_t>(row)] = m_psd(row, static_cast<Index>(k)) * unit.factor * unit.factor;
        }
        mean[k] = decibel(std::accumulate(column.begin(), column.end(), 0.0) / static_cast<double>(column.size()));
        std::ranges::sort(column);
        const auto at = [&column](double q) {
            return column[static_cast<std::size_t>(std::lround(q * static_cast<double>(column.size() - 1)))];
        };
        low[k] = decibel(at(0.05));
        high[k] = decibel(at(0.95));
    }
    const Color band = with_alpha(m_theme.accent_foreground, 150);
    chart.add_series(x, high, "95th percentile", band, LineStyle::Dash);
    chart.add_series(x, mean, std::format("mean of {} channels", m_psd.rows()), m_theme.accent_foreground);
    chart.add_series(x, low, "5th percentile", band, LineStyle::Dash);
    chart.draw(canvas, metrics, font);
}
