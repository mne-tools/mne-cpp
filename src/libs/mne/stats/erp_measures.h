//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     erp_measures.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Peak, area and fractional latency measures of an evoked response, as mne.stats.erp.
 *
 * The measures of Luck's ERP book (Luck 2014, chapter 9) that MNE-Python 1.13 added to mne.stats.erp: the peak
 * amplitude and its latency (compute_peak), the area under the curve (compute_area), the latencies at which a
 * fraction of the peak is reached and left again (compute_frac_peak_latency) and the latency at which a fraction of
 * the area is reached (compute_frac_area_latency), per channel or of the channel average, in a time window.
 */

#ifndef STATS_ERP_MEASURES_H
#define STATS_ERP_MEASURES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "stats_global.h"

#include <mne/base/error.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Evoked;

//=============================================================================================================
/**
 * @brief Which deflection a peak measure looks for (mode of mne.stats.erp.compute_peak).
 *
 * @since 3.0.0
 */
enum class ErpPeakMode
{
    Absolute, /**< The largest absolute value ("abs"). */
    Negative, /**< The most negative value ("neg"). */
    Positive  /**< The most positive value ("pos"). */
};

//=============================================================================================================
/**
 * @brief What an area measure integrates (mode of mne.stats.erp.compute_area).
 *
 * @since 3.0.0
 */
enum class ErpAreaMode
{
    Absolute, /**< The absolute value of the signal ("abs"). */
    Negative, /**< Only the negative part of the signal; the area is negative ("neg"). */
    Positive, /**< Only the positive part of the signal ("pos"). */
    Integral  /**< The signal as it is, without rectification ("intg"). */
};

//=============================================================================================================
/**
 * @brief The window and channels an ERP measure is computed on (start, stop, picks and average of mne.stats.erp).
 *
 * @snippet ex_stats/main.cpp erp_measures_usage
 *
 * @since 3.0.0
 */
struct STATSSHARED_EXPORT ErpWindow
{
    std::optional<double> start; /**< Start of the window in s (times of the evoked response); none for its first sample. */
    std::optional<double> stop;  /**< End of the window in s, included; none for its last sample. */
    StringList picks;            /**< The channels, in this order; empty for all channels, bad ones included. */
    bool average = false;        /**< Measure the average over the channels instead, as one row named "Average". */
};

//=============================================================================================================
/**
 * @brief The peak of a channel (a row of the data frame of mne.stats.erp.compute_peak).
 *
 * @snippet ex_stats/main.cpp erp_measures_usage
 *
 * @since 3.0.0
 */
struct STATSSHARED_EXPORT ErpPeak
{
    std::string channel;    /**< The channel, or "Average". */
    double latency = 0.0;   /**< Time of the peak in s. */
    double amplitude = 0.0; /**< The signal at the peak, with its sign. */
};

//=============================================================================================================
/**
 * @brief The area of a channel (a row of the data frame of mne.stats.erp.compute_area).
 *
 * @snippet ex_stats/main.cpp erp_measures_usage
 *
 * @since 3.0.0
 */
struct STATSSHARED_EXPORT ErpArea
{
    std::string channel; /**< The channel, or "Average". */
    double area = 0.0;   /**< The trapezoidal integral over the window, in the unit of the data times s. */
};

//=============================================================================================================
/**
 * @brief The fractional peak latencies of a channel (a row of mne.stats.erp.compute_frac_peak_latency).
 *
 * @snippet ex_stats/main.cpp erp_measures_usage
 *
 * @since 3.0.0
 */
struct STATSSHARED_EXPORT ErpFractionalPeak
{
    std::string channel;    /**< The channel, or "Average". */
    double onset = 0.0;     /**< First sample of the deflection of the peak at or above the fraction of the peak, in s. */
    double offset = 0.0;    /**< First sample after the peak at or below the fraction, in s; NaN if there is none. */
    double amplitude = 0.0; /**< The signal at the peak, with its sign. */
};

//=============================================================================================================
/**
 * @brief The fractional area latency of a channel (a row of mne.stats.erp.compute_frac_area_latency).
 *
 * @snippet ex_stats/main.cpp erp_measures_usage
 *
 * @since 3.0.0
 */
struct STATSSHARED_EXPORT ErpFractionalArea
{
    std::string channel;  /**< The channel, or "Average". */
    double latency = 0.0; /**< First sample at which the running area reaches the fraction of the area, in s; NaN without area. */
    double area = 0.0;    /**< The area over the window, as compute_erp_area(). */
};

//=============================================================================================================
/**
 * The peak amplitude and latency of an evoked response per channel, as mne.stats.erp.compute_peak(evoked, start,
 * stop, picks, mode, average, strict): the first sample of the window with the largest absolute, negative or
 * positive value.
 *
 * @param[in] evoked   The evoked response.
 * @param[in] window   The window, channels and whether to average them.
 * @param[in] mode     Which deflection is the peak.
 * @param[in] strict   Refuse a negative (positive) peak when no channel has a negative (positive) value in the window.
 *
 * @return The peak per channel, or why there is none (unknown channel, empty window, no value of the polarity).
 *
 * @since 3.0.0
 */
STATSSHARED_EXPORT Expected<std::vector<ErpPeak>> compute_erp_peak(const Evoked& evoked,
                                                                   const ErpWindow& window = {},
                                                                   ErpPeakMode mode = ErpPeakMode::Absolute,
                                                                   bool strict = true);

//=============================================================================================================
/**
 * The area under the curve of an evoked response per channel, as mne.stats.erp.compute_area(evoked, start, stop,
 * picks, mode, average): the trapezoidal integral over the samples of the window of the rectified, clipped or
 * unchanged signal.
 *
 * @param[in] evoked   The evoked response.
 * @param[in] window   The window, channels and whether to average them.
 * @param[in] mode     What is integrated.
 *
 * @return The area per channel, or why there is none (unknown channel, empty window).
 *
 * @since 3.0.0
 */
STATSSHARED_EXPORT Expected<std::vector<ErpArea>> compute_erp_area(const Evoked& evoked,
                                                                   const ErpWindow& window = {},
                                                                   ErpAreaMode mode = ErpAreaMode::Absolute);

//=============================================================================================================
/**
 * The latencies at which an evoked response reaches and leaves a fraction of its peak, as
 * mne.stats.erp.compute_frac_peak_latency(evoked, frac, start, stop, picks, mode, average, strict). The peak is that
 * of compute_erp_peak(); the onset is the first sample of the run of samples at or above @p fraction times the peak
 * that holds the peak (searching back from the peak, as Luck 2014 defines it), the offset the first sample after the
 * peak at or below it (NaN if the signal stays above it to the end of the window, with a warning).
 *
 * MNE-Python 1.13.2 takes the first sample of the whole window at or above the fraction as the onset, which is an
 * earlier deflection when the signal crosses the fraction, falls below it and rises again to the peak; MNE-CPP
 * reports the onset of the deflection of the peak.
 *
 * @param[in] evoked     The evoked response.
 * @param[in] fraction   The fraction of the peak.
 * @param[in] window     The window, channels and whether to average them.
 * @param[in] mode       Which deflection is the peak.
 * @param[in] strict     As compute_erp_peak().
 *
 * @return The latencies per channel, or why there are none.
 *
 * @since 3.0.0
 */
STATSSHARED_EXPORT Expected<std::vector<ErpFractionalPeak>> compute_erp_fractional_peak_latency(const Evoked& evoked,
                                                                                                double fraction = 0.5,
                                                                                                const ErpWindow& window = {},
                                                                                                ErpPeakMode mode = ErpPeakMode::Absolute,
                                                                                                bool strict = true);

//=============================================================================================================
/**
 * The latency at which an evoked response reaches a fraction of its area, as
 * mne.stats.erp.compute_frac_area_latency(evoked, frac, start, stop, picks, mode, average): the first sample at which
 * the running trapezoidal area divided by the area of the window is at least @p fraction (NaN for a channel without
 * area, with a warning).
 *
 * @param[in] evoked     The evoked response.
 * @param[in] fraction   The fraction of the area.
 * @param[in] window     The window, channels and whether to average them.
 * @param[in] mode       What is integrated.
 *
 * @return The latency and area per channel, or why there are none.
 *
 * @since 3.0.0
 */
STATSSHARED_EXPORT Expected<std::vector<ErpFractionalArea>> compute_erp_fractional_area_latency(const Evoked& evoked,
                                                                                                double fraction = 0.5,
                                                                                                const ErpWindow& window = {},
                                                                                                ErpAreaMode mode = ErpAreaMode::Absolute);

} // namespace mne

#endif // STATS_ERP_MEASURES_H
