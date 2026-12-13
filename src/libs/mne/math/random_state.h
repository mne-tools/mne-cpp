//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     random_state.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The random numbers of numpy.random.RandomState, so a seeded MNE-Python computation can be reproduced.
 *
 * MNE-Python seeds its randomised algorithms (ICA, infomax, permutation tests) with an integer random_state, which
 * numpy turns into a legacy Mersenne Twister (MT19937 seeded by init_genrand). RandomState draws the same numbers:
 * random_sample() is numpy's 53-bit double of two 32-bit outputs, standard_normal() its polar Box-Muller method that
 * keeps the second deviate for the next call, uniform() and normal() scale them as numpy does.
 */

#ifndef MATH_RANDOM_STATE_H
#define MATH_RANDOM_STATE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "math_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <random>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The random number generator of numpy.random.RandomState(seed) (legacy MT19937).
 *
 * @since 3.0.0
 */
class MATHSHARED_EXPORT RandomState
{
public:
    //=========================================================================================================
    /**
     * Seeds the generator as numpy.random.RandomState(seed).
     *
     * @param[in] seed   The integer seed.
     */
    explicit RandomState(std::uint32_t seed);

    /** @return The next double in [0, 1), as RandomState.random_sample(). */
    double random_sample();

    /** @return The next standard normal deviate, as RandomState.standard_normal() (polar method, cached pair). */
    double standard_normal();

    //=========================================================================================================
    /**
     * @param[in] low    Lower bound.
     * @param[in] high   Upper bound.
     * @param[in] size   How many.
     *
     * @return size doubles uniform in [low, high), as RandomState.uniform(low, high, size).
     */
    Eigen::VectorXd uniform(double low, double high, Eigen::Index size);

    //=========================================================================================================
    /**
     * @param[in] rows   Rows.
     * @param[in] cols   Columns.
     *
     * @return A rows x cols matrix of standard normal deviates filled row by row, as RandomState.normal(size=(rows,
     *         cols)).
     */
    Eigen::MatrixXd normal(Eigen::Index rows, Eigen::Index cols);

    //=========================================================================================================
    /**
     * @param[in] n   The number of indices.
     *
     * @return The permutation of 0..n-1 of mne.utils.random_permutation: the indices that sort n uniform draws.
     */
    std::vector<Eigen::Index> random_permutation(Eigen::Index n);

private:
    std::mt19937 m_engine;   /**< MT19937 seeded by init_genrand, as numpy's legacy seeding. */
    bool m_hasGauss = false; /**< Whether the second deviate of the last polar pair is kept. */
    double m_gauss = 0.0;    /**< The kept deviate. */
};

} // namespace mne

#endif // MATH_RANDOM_STATE_H
