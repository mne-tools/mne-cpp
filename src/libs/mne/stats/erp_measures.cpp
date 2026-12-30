//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     erp_measures.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the ERP peak, area and fractional latency measures.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "erp_measures.h"

#include <mne/base/log.h>
#include <mne/core/evoked.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;
using Eigen::VectorXd;

namespace
{

constexpr double NOT_A_NUMBER = std::numeric_limits<double>::quiet_NaN();

//=============================================================================================================
/**
 * The picked rows of an evoked response restricted to a window, with the times of the window.
 */
struct WindowedData
{
    MatrixXd full;       /**< The picked channels (or their average) over all samples. */
    MatrixXd window;     /**< The same over the samples of the window. */
    VectorXd times;      /**< The times of the samples of the window in s. */
    Index first = 0;     /**< The first sample of the window. */
    StringList channels; /**< The names of the rows. */
};

//=============================================================================================================

Expected<WindowedData> windowed(const Evoked& evoked, const ErpWindow& window, const char* what)
{
    const Index nTimes = evoked.data.cols();
    const double sfreq = evoked.info.sfreq;
    if (nTimes == 0 || !(sfreq > 0.0)) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("{}: the evoked response has no data", what)));
    }
    // evoked.times of MNE-Python: the sample numbers from first over the sampling frequency, in double precision
    VectorXd times(nTimes);
    for (Index i = 0; i < nTimes; ++i) {
        times(i) = static_cast<double>(evoked.first + i) / sfreq;
    }
    // mne.utils._time_mask(times, start, stop, sfreq): the bounds rounded to samples and widened by half a sample
    double tmin = window.start.value_or(times(0));
    double tmax = window.stop.value_or(times(nTimes - 1));
    if (!std::isfinite(tmin)) {
        tmin = times(0);
    }
    if (!std::isfinite(tmax)) {
        tmax = times(nTimes - 1);
    }
    // Like Python's round, break half-sample ties towards the even sample.
    tmin = std::nearbyint(tmin * sfreq) / sfreq - 0.5 / sfreq;
    tmax = std::nearbyint(tmax * sfreq) / sfreq + 0.5 / sfreq;
    if (tmin > tmax) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("{}: the start of the window is after its stop", what)));
    }
    Index first = -1;
    Index last = -1;
    for (Index i = 0; i < nTimes; ++i) {
        if (times(i) >= tmin && times(i) <= tmax) {
            first = first < 0 ? i : first;
            last = i;
        }
    }
    if (first < 0) {
        return std::unexpected(Error(ErrorCode::InvalidArgument,
                                     std::format("{}: no samples in the window (the evoked response spans {} to {} s)", what, times(0), times(nTimes - 1))));
    }

    WindowedData out;
    std::vector<Index> rows;
    if (window.picks.empty()) {
        for (Index r = 0; r < evoked.data.rows(); ++r) {
            rows.push_back(r);
        }
    } else {
        for (const std::string& name : window.picks) {
            const auto found = std::ranges::find(evoked.info.ch_names, name);
            if (found == evoked.info.ch_names.end()) {
                return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("{}: no channel {} in the evoked response", what, name)));
            }
            rows.push_back(static_cast<Index>(std::distance(evoked.info.ch_names.begin(), found)));
        }
    }
    if (rows.empty()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("{}: the evoked response has no channels", what)));
    }
    out.full.resize(static_cast<Index>(rows.size()), nTimes);
    for (std::size_t k = 0; k < rows.size(); ++k) {
        out.full.row(static_cast<Index>(k)) = evoked.data.row(rows[k]);
        out.channels.push_back(rows[k] < static_cast<Index>(evoked.info.ch_names.size()) ? evoked.info.ch_names[static_cast<std::size_t>(rows[k])] : std::string());
    }
    if (window.average) {
        out.full = out.full.colwise().mean().eval();
        out.channels = {"Average"};
    }
    out.first = first;
    out.window = out.full.middleCols(first, last - first + 1);
    out.times = times.segment(first, last - first + 1);
    return out;
}

//=============================================================================================================
/**
 * The window transformed so that the peak is its largest value (mne.stats.erp._compute_peak), and the peak sample of
 * every row.
 */
struct PeakSearch
{
    WindowedData data;
    MatrixXd transformed;
    std::vector<Index> peak;
};

//=============================================================================================================

Expected<PeakSearch> find_peaks(const Evoked& evoked, const ErpWindow& window, ErpPeakMode mode, bool strict, const char* what)
{
    Expected<WindowedData> data = windowed(evoked, window, what);
    if (!data) {
        return std::unexpected(data.error());
    }
    PeakSearch search;
    search.data = std::move(*data);
    const MatrixXd& masked = search.data.window;
    switch (mode) {
        case ErpPeakMode::Absolute:
            search.transformed = masked.cwiseAbs();
            break;
        case ErpPeakMode::Negative:
            if (strict && !(masked.array() < 0.0).any()) {
                return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("{}: no negative values in the window, there is no negative peak", what)));
            }
            search.transformed = -masked;
            break;
        case ErpPeakMode::Positive:
            if (strict && !(masked.array() > 0.0).any()) {
                return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("{}: no positive values in the window, there is no positive peak", what)));
            }
            search.transformed = masked;
            break;
    }
    // np.argmax: the first sample of the largest value
    for (Index r = 0; r < search.transformed.rows(); ++r) {
        Index best = 0;
        for (Index c = 1; c < search.transformed.cols(); ++c) {
            if (search.transformed(r, c) > search.transformed(r, best)) {
                best = c;
            }
        }
        search.peak.push_back(best);
    }
    return search;
}

//=============================================================================================================

MatrixXd area_signal(const MatrixXd& window, ErpAreaMode mode)
{
    switch (mode) {
        case ErpAreaMode::Absolute:
            return window.cwiseAbs();
        case ErpAreaMode::Negative:
            return window.cwiseMin(0.0);
        case ErpAreaMode::Positive:
            return window.cwiseMax(0.0);
        case ErpAreaMode::Integral:
            break;
    }
    return window;
}

//=============================================================================================================
/**
 * scipy.integrate.cumulative_trapezoid(y, x, initial=0) of one row.
 */
VectorXd running_area(const Eigen::Ref<const Eigen::RowVectorXd>& y, const VectorXd& x)
{
    VectorXd running = VectorXd::Zero(y.size());
    for (Index i = 1; i < y.size(); ++i) {
        running(i) = running(i - 1) + 0.5 * (x(i) - x(i - 1)) * (y(i) + y(i - 1));
    }
    return running;
}

//=============================================================================================================

std::string joined(const StringList& names)
{
    std::string out;
    for (const std::string& name : names) {
        out += (out.empty() ? "" : ", ") + name;
    }
    return out;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<std::vector<ErpPeak>> mne::compute_erp_peak(const Evoked& evoked, const ErpWindow& window, ErpPeakMode mode, bool strict)
{
    Expected<PeakSearch> search = find_peaks(evoked, window, mode, strict, "compute_erp_peak");
    if (!search) {
        return std::unexpected(search.error());
    }
    std::vector<ErpPeak> peaks;
    for (Index r = 0; r < search->data.full.rows(); ++r) {
        const std::size_t row = static_cast<std::size_t>(r);
        ErpPeak peak;
        peak.channel = search->data.channels[row];
        peak.latency = search->data.times(search->peak[row]);
        peak.amplitude = search->data.full(r, search->data.first + search->peak[row]);
        peaks.push_back(std::move(peak));
    }
    return peaks;
}

//=============================================================================================================

Expected<std::vector<ErpArea>> mne::compute_erp_area(const Evoked& evoked, const ErpWindow& window, ErpAreaMode mode)
{
    Expected<WindowedData> data = windowed(evoked, window, "compute_erp_area");
    if (!data) {
        return std::unexpected(data.error());
    }
    const MatrixXd signal = area_signal(data->window, mode);
    std::vector<ErpArea> areas;
    for (Index r = 0; r < signal.rows(); ++r) {
        ErpArea area;
        area.channel = data->channels[static_cast<std::size_t>(r)];
        const VectorXd running = running_area(signal.row(r), data->times);
        area.area = running(running.size() - 1);
        areas.push_back(std::move(area));
    }
    return areas;
}

//=============================================================================================================

Expected<std::vector<ErpFractionalPeak>> mne::compute_erp_fractional_peak_latency(const Evoked& evoked,
                                                                                  double fraction,
                                                                                  const ErpWindow& window,
                                                                                  ErpPeakMode mode,
                                                                                  bool strict)
{
    Expected<PeakSearch> search = find_peaks(evoked, window, mode, strict, "compute_erp_fractional_peak_latency");
    if (!search) {
        return std::unexpected(search.error());
    }
    const MatrixXd& transformed = search->transformed;
    const VectorXd& times = search->data.times;
    std::vector<ErpFractionalPeak> latencies;
    StringList open;
    for (Index r = 0; r < transformed.rows(); ++r) {
        const std::size_t row = static_cast<std::size_t>(r);
        const Index peak = search->peak[row];
        const double threshold = fraction * transformed(r, peak);
        ErpFractionalPeak latency;
        latency.channel = search->data.channels[row];
        latency.amplitude = search->data.full(r, search->data.first + peak);
        // Back from the peak while the signal is at or above the threshold
        Index onset = peak;
        while (onset > 0 && transformed(r, onset - 1) >= threshold) {
            --onset;
        }
        latency.onset = times(onset);
        latency.offset = NOT_A_NUMBER;
        for (Index c = peak; c < transformed.cols(); ++c) {
            if (transformed(r, c) <= threshold) {
                latency.offset = times(c);
                break;
            }
        }
        if (std::isnan(latency.offset)) {
            open.push_back(latency.channel);
        }
        latencies.push_back(std::move(latency));
    }
    if (!open.empty()) {
        Log::warning("compute_erp_fractional_peak_latency: the signal never fell back below the fractional threshold before the end of the window for "
                     "{} channel(s) ({}); the offset is NaN for these channels",
                     open.size(),
                     joined(open));
    }
    return latencies;
}

//=============================================================================================================

Expected<std::vector<ErpFractionalArea>> mne::compute_erp_fractional_area_latency(const Evoked& evoked,
                                                                                  double fraction,
                                                                                  const ErpWindow& window,
                                                                                  ErpAreaMode mode)
{
    Expected<WindowedData> data = windowed(evoked, window, "compute_erp_fractional_area_latency");
    if (!data) {
        return std::unexpected(data.error());
    }
    const MatrixXd signal = area_signal(data->window, mode);
    std::vector<ErpFractionalArea> latencies;
    StringList empty;
    for (Index r = 0; r < signal.rows(); ++r) {
        ErpFractionalArea latency;
        latency.channel = data->channels[static_cast<std::size_t>(r)];
        const VectorXd running = running_area(signal.row(r), data->times);
        latency.area = running(running.size() - 1);
        latency.latency = NOT_A_NUMBER;
        if (latency.area == 0.0) {
            empty.push_back(latency.channel);
        } else {
            for (Index c = 0; c < running.size(); ++c) {
                if (running(c) / latency.area >= fraction) {
                    latency.latency = data->times(c);
                    break;
                }
            }
        }
        latencies.push_back(std::move(latency));
    }
    if (!empty.empty()) {
        Log::warning("compute_erp_fractional_area_latency: no area was accumulated for {} channel(s) ({}); the latency is NaN for these channels",
                     empty.size(),
                     joined(empty));
    }
    return latencies;
}
