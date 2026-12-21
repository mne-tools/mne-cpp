//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_writer_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private: what the raw-data writers of mne_io share (calibrations, physical values, number formats).
 */

#ifndef IO_RAW_WRITER_P_H
#define IO_RAW_WRITER_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/info.h>
#include "raw_writer.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

/**
 * @param[in] info   The measurement info of a stream.
 *
 * @return cal * range of every channel: the factor from stored values to SI units.
 */
std::vector<double> stored_calibrations(const Info& info);

/**
 * Calls @p f(s, c, value) for every element of @p block, frame by frame, with the value in SI units: stored
 * values multiplied by @p cals, physical values as they are.
 *
 * @param[in] block   The samples.
 * @param[in] cals    cal * range per channel (stored_calibrations()).
 * @param[in] f       Called with the sample, the channel and the value in SI units.
 */
template<typename F>
void for_each_physical(const RawBlockView& block, std::span<const double> cals, F&& f)
{
    const bool stored = block.units() == RawBlockUnits::Stored;
    block.visit([&](const auto& values) {
        for (Eigen::Index s = 0; s < values.cols(); ++s) {
            for (Eigen::Index c = 0; c < values.rows(); ++c) {
                double value = static_cast<double>(values(c, s));
                if (stored) {
                    value *= cals[static_cast<std::size_t>(c)];
                }
                f(s, c, value);
            }
        }
    });
}

/**
 * @param[in] info          The measurement info; meas_date is the time of sample 0.
 * @param[in] firstSample   The first sample of the file (RawWriterOptions::firstSample).
 *
 * @return The UTC time of the first sample of the file, for formats that start at their first sample (BrainVision,
 *         EDF, SNIRF); none if meas_date is unknown.
 */
std::optional<std::chrono::sys_time<std::chrono::microseconds>> file_start(const Info& info, std::int64_t firstSample);

/**
 * @param[in] value   A finite number.
 *
 * @return Its shortest round-trip digits in positional notation, as numpy.format_float_positional(value,
 *         trim="-") prints them (0.1, 1e-07 as 0.0000001, 2.0 as 2).
 */
std::string format_positional(double value);

/**
 * @param[in] unit   A FIFF unit.
 *
 * @return Its symbol as mne.channels.channels._unit2human names it (V, T, T/m, M, C, S, s, px), "n/a" for others.
 */
std::string unit_symbol(std::int32_t unit);

} // namespace mne::detail

#endif // IO_RAW_WRITER_P_H
