//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     math.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Exercise the installed math component without backend headers or package discovery.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/math/math.h>

#ifdef EIGEN_WORLD_VERSION
#error The installed math API included Eigen
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdlib>

int main()
{
    // The columns (3, 4, 0) and (0, 0, 2) are orthogonal. Each inverse row is its column divided by its squared norm.
    const double data[]{3, 4, 0, 0, 0, 2};
    const auto inverse = mne::Linalg::pinv(mne::MatrixView<const double>(data, 3, 2));
    if (inverse.extent(0) != 2 || inverse.extent(1) != 3) {
        return EXIT_FAILURE;
    }
    const double expected[]{0.12, 0, 0.16, 0, 0, 0.5};
    for (std::size_t i = 0; i < inverse.size(); ++i) {
        if (!(std::abs(inverse.data_handle()[i] - expected[i]) < 1e-12)) {
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}
