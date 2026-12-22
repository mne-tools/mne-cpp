//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     math.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_math, linear algebra, numerics and geometry, in a single include.
 *
 * mne_math holds the numerical building blocks the other libraries share: linear algebra and numerics on Eigen types,
 * k-means, the simplex optimizer, sphere fitting, thin-plate warping, multitaper spectra and MATLAB and matrix files.
 */

#ifndef MATH_MATH_H
#define MATH_MATH_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "kmeans.h"
#include "linalg.h"
#include "mat_file.h"
#include "math_global.h"
#include "matrix.h"
#include "matrix_io.h"
#include "matrix_view.h"
#include "mne_math.h"
#include "multitaper.h"
#include "numerics.h"
#include "random_state.h"
#include "simplex_algorithm.h"
#include "sparse_matrix.h"
#include "sphere.h"
#include "tiled_product.h"
#include "warp.h"

#endif // MATH_MATH_H
