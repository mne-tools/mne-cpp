//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fir_convolution_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Shared finite impulse response convolution for offline filtering.
 */

#pragma once

#include <mne/math/math_global.h>

#include <cstddef>

#include <span>

namespace mne::detail
{
/** Filter each row into a separate view of equal shape, with limited odd reflection at the edges. */
void convolve_fir(MatrixView<const double> data, MatrixView<double> out, std::span<const double> taps,
                  std::ptrdiff_t edge, std::ptrdiff_t delay);
} // namespace mne::detail
