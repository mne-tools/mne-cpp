//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     peak_finder.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Local-maxima peak detection in 1-D signals with prominence filtering.
 *
 * A peak is defined as a sample that is strictly larger than its two direct
 * neighbours. The basic detector locates every such sample in linear time;
 * three classical post-filters then prune the candidate list:
 *   * a minimum height (absolute amplitude floor),
 *   * a minimum inter-peak distance in samples (suppressing close-by peaks
 *     by retaining only the tallest within the exclusion window), and
 *   * a minimum topographic prominence — the height by which a peak rises
 *     above the higher of the two adjacent valleys, computed in the same
 *     way as @c scipy.signal.peak_prominences.
 *
 * The API mirrors @c scipy.signal.find_peaks closely so MEG/EEG analysis
 * pipelines that already rely on SciPy semantics (cHPI peak picking, ECG
 * R-wave detection, event onset extraction) port to mne-cpp without
 * behavioural drift.
 *
 * @snippet ex_dsp_analysis/main.cpp peak_finder_usage
 */

#ifndef PEAK_FINDER_H
#define PEAK_FINDER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dsp_global.h"
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <utility>
#include <limits>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Parameters for peak detection.
 *
 * @snippet ex_dsp_analysis/main.cpp peak_finder_usage
 */
struct DSPSHARED_EXPORT PeakFinderParams
{
    double dMinHeight = -std::numeric_limits<double>::infinity(); /**< Minimum peak height. */
    int iMinDistance = 1;                                         /**< Minimum distance between peaks (samples). */
    double dProminence = 0.0;                                     /**< Minimum peak prominence. */
};

//=============================================================================================================
/**
 * @brief Find peaks in a 1D signal.
 *
 * A peak is a sample that is strictly greater than both its neighbours.
 * Additional filtering by height, distance, and prominence can be applied.
 *
 * @param[in] data      Contiguous samples in time order.
 * @param[in] params    Peak detection parameters.
 *
 * @return (Sample, value) pairs in increasing order, indexed from zero within @p data.
 * @throws std::length_error if the sample count exceeds the range of int.
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::vector<std::pair<int, double>> peak_finder(VectorView<const double> data,
                                                                 const PeakFinderParams& params = PeakFinderParams());

//=============================================================================================================
/**
 * @brief Compute prominence of each peak.
 *
 * Prominence is the vertical distance from a peak to the highest valley
 * on either side before reaching a higher peak.
 *
 * @param[in] data          Contiguous samples in time order.
 * @param[in] peakIndices   Zero-based sample indices within @p data.
 *
 * @return Prominences in the input signal's units, in the order of @p peakIndices.
 * @throws std::out_of_range if any index is outside @p data.
 * @since 3.0.0
 */
DSPSHARED_EXPORT Vector<double> peak_prominences(VectorView<const double> data,
                                                 VectorView<const int> peakIndices);

/**
 * @brief Noise-tolerant extrema search of @c mne.preprocessing.peak_finder.
 *
 * A peak must rise at least @p thresh above the minimum to its left and fall at least @p thresh
 * before the next one counts; the end points are candidates too.
 *
 * @param[in] data      Contiguous samples in time order.
 * @param[in] thresh    Required rise/fall; NaN = (max - min) / 4.
 * @param[in] extrema   1 for maxima, -1 for minima.
 *
 * @return (Sample, value) pairs indexed from zero within @p data, or no peaks for an empty signal.
 * @throws std::length_error if the sample count exceeds the range of int.
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::vector<std::pair<int, double>> peak_finder_mne(VectorView<const double> data,
                                                                     double thresh = std::numeric_limits<double>::quiet_NaN(),
                                                                     int extrema = 1);

} // namespace mne

#endif // PEAK_FINDER_H
