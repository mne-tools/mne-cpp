//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stats_types.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    The tail direction shared by the tests of mne_stats.
 *
 * Centralising the @ref mne::TestTail (left / right / both) enum in a header
 * with no Eigen dependency lets @c t_test and @c f_test take the same
 * tail argument as the cluster permutation entry points in
 * @c cluster_permutation_test without dragging the rest of mne_stats
 * into client translation units.
 */

#ifndef STATS_TYPES_H
#define STATS_TYPES_H

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Tail type for statistical tests.
 *
 * @brief Direction of the alternative hypothesis for a t- or F-test (left, right, or two-sided).
 */
enum class TestTail
{
    Left,  /**< Left-tailed test. */
    Right, /**< Right-tailed test. */
    Both   /**< Two-tailed test. */
};

} // namespace mne

#endif // STATS_TYPES_H
