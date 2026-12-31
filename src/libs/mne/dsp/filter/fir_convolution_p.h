//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fir_convolution_p.h
 * @brief    Shared finite impulse response convolution for offline filtering.
 */

#pragma once

#include <Eigen/Core>

#include <span>

namespace mne::detail
{
/** Apply a kernel with limited odd reflection, returning the input length starting at the requested delay. */
Eigen::MatrixXd convolve_fir(const Eigen::MatrixXd& data, std::span<const double> taps, Eigen::Index edge, Eigen::Index delay);
} // namespace mne::detail
