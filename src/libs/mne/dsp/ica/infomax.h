//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     infomax.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The (extended) infomax ICA of MNE-Python, mne.preprocessing.infomax.
 *
 * Infomax (Bell and Sejnowski 1995) adapts the unmixing matrix by the natural gradient of the information the
 * sources carry, block by block over a random permutation of the samples, with the learning rate annealed when the
 * direction of the update turns; the extended version (Lee, Girolami and Sejnowski 1999) switches each source
 * between a sub- and a super-Gaussian model by its kurtosis. infomax() follows MNE-Python's implementation (after
 * EEGLAB's runica) step by step, with the random numbers of numpy.random.RandomState, so a seeded run gives
 * MNE-Python's unmixing matrix.
 */

#ifndef DSP_INFOMAX_H
#define DSP_INFOMAX_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/error.h>
#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The parameters of mne.preprocessing.infomax, with its defaults.
 *
 * @since 3.0.0
 */
struct DSPSHARED_EXPORT InfomaxParameters
{
    double l_rate = 0.0;            /**< Initial learning rate; 0 for 0.01 / log(n_features^2). Set a positive rate for one feature. */
    int block = 0;                  /**< Block size; 0 for floor(sqrt(n_samples / 3)). */
    double w_change = 1e-12;        /**< Stop when the squared change of the weights falls below. */
    double anneal_deg = 60.0;       /**< Anneal when the update turns by more than this angle in degrees. */
    double anneal_step = 0.9;       /**< Factor of the learning rate when annealing. */
    bool extended = true;           /**< Extended infomax (sub- and super-Gaussian sources). */
    int n_subgauss = 1;             /**< Extended: sources assumed sub-Gaussian at the start. */
    int kurt_size = 6000;           /**< Extended: samples of the kurtosis estimate. */
    int ext_blocks = 1;             /**< Extended: blocks between kurtosis estimates. */
    int max_iter = 200;             /**< Maximum number of passes over the data. */
    std::uint32_t random_state = 0; /**< Seed of numpy.random.RandomState for the permutations. */
    double blowup = 1e4;            /**< A change of the weights above this lowers the learning rate. */
    double blowup_fac = 0.5;        /**< Factor of the learning rate after a blow-up. */
    int n_small_angle = 20;         /**< Stop after this many passes without annealing; negative for never. */
    bool use_bias = true;           /**< Adapt a bias term. */
};

//=============================================================================================================
/**
 * Runs infomax ICA as mne.preprocessing.infomax(data, ..., return_n_iter=True).
 *
 * @param[in]  data         The (whitened) data, one row per sample and one column per feature.
 * @param[in]  parameters   The parameters.
 * @param[out] n_iter       If given, the passes made.
 *
 * @return The unmixing matrix (n_features x n_features), or an error when the learning rate fell below 1e-10 after
 *         repeated blow-ups of the weights.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<Eigen::MatrixXd> infomax(const Eigen::MatrixXd& data, const InfomaxParameters& parameters = {}, int* n_iter = nullptr);

} // namespace mne

#endif // DSP_INFOMAX_H
