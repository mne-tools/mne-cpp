//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stats.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_stats, statistics, in a single include.
 *
 * mne_stats tests and corrects, as mne.stats does: t and F tests, cluster permutation tests on adjacency, multiple
 * comparison correction and covariance estimators.
 */

#ifndef STATS_STATS_H
#define STATS_STATS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "adjacency.h"
#include "cluster_permutation_test.h"
#include "covariance_estimation.h"
#include "covariance_estimator.h"
#include "erp_measures.h"
#include "f_test.h"
#include "multiple_comparison_correction.h"
#include "stats_global.h"
#include "stats_types.h"
#include "t_test.h"

#endif // STATS_STATS_H
