//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     backend_bench_none.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    No Qt vs SDL3 benchmark: its scenes come from MNE Analyze, which this build does not have.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "backend_bench.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>

//=============================================================================================================

int run_backend_bench(int /*argc*/, char* /*argv*/[])
{
    std::printf("SKIP the benchmark: this build has no MNE Analyze (mne_analyze_app), whose scenes it draws\n");
    return 0;
}
