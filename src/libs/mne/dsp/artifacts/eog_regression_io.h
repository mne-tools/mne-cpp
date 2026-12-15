//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     eog_regression_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    read_eog_regression() and write_eog_regression(): EOG regression models in MNE-Python's HDF5 format
 *           (TASK 29, T29.2).
 */

#ifndef DSP_EOG_REGRESSION_IO_H
#define DSP_EOG_REGRESSION_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp_global.h>
#include "eog_regression.h"

#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Reads the EOG regression MNE-Python saved (EOGRegression.save, read by mne.preprocessing.read_eog_regression):
 * coef_ with the data and artifact channels its picks, exclude and picks_artifact select from info_, which the
 * regression keeps as its info().
 *
 * @param[in] path   The .h5 file.
 *
 * @return The fitted regression; Format for a file that is not an EOG regression or whose picks do not match
 *         coef_.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<EOGRegression> read_eog_regression(const std::filesystem::path& path);

/**
 * Writes @p regression as MNE-Python's EOGRegression.save does, so that read_eog_regression reads it back and its
 * apply() subtracts the same: coef_, info_ (the regression's info()), the data and artifact channels by name as
 * picks and picks_artifact, exclude "bads" and proj True.
 *
 * @param[in] path         The file (.h5).
 * @param[in] regression   The fitted regression; its info() must be set (fit() and read_eog_regression() set it).
 *
 * @return Nothing, or InvalidArgument for a regression that is not fitted or has no info.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<void> write_eog_regression(const std::filesystem::path& path, const EOGRegression& regression);

} // namespace mne

#endif // DSP_EOG_REGRESSION_IO_H
