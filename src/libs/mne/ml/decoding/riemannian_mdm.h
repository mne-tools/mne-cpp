//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     riemannian_mdm.h
 * @author   MNE-CPP Authors <info@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Minimum distance to Riemannian mean classification of covariance matrices.
 */

#ifndef ML_DECODING_RIEMANNIAN_MDM_H
#define ML_DECODING_RIEMANNIAN_MDM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/ml/ml_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <map>
#include <span>
#include <vector>

namespace mne
{

//=============================================================================================================
/**
 * @brief Minimum distance to Riemannian mean (MDM) classifier under the affine-invariant metric.
 *
 * Each trial is a finite symmetric positive-definite covariance matrix in the same channel order and units.
 * All matrices are contiguous and row-major, with channels × channels entries as specified at fit time.
 * Rank-deficient data must be projected to a common full-rank subspace or regularised before use. No diagonal
 * loading is applied. The distance is the Euclidean norm of the logarithms of the generalised eigenvalues of
 * the trial and class mean (Barachant et al., 2012, doi:10.1109/TBME.2011.2172210).
 *
 * Prediction never learns. To compare against a frozen calibration, copy the fitted classifier and call
 * updateSupervised() only on the copy, after scoring each trial and receiving its independent ground truth.
 * Invalid inputs throw std::invalid_argument, use before fit throws std::logic_error and numerical failure
 * throws std::runtime_error. A rejected fit or update leaves the previous model intact.
 *
 * @snippet ex_decoding/main.cpp riemannian_mdm
 * @since 3.0.0
 */
class MLSHARED_EXPORT RiemannianMDM
{
public:
    /**
     * Replace the model with each class's equally weighted Fréchet mean (minimum sum of squared distances).
     *
     * @param[in] covariances  Consecutive row-major SPD matrices, one per calibration trial.
     * @param[in] channels     Number of channels (positive) in every matrix.
     * @param[in] labels       One integer per trial, with at least two distinct labels.
     * @since 3.0.0
     */
    void fit(std::span<const double> covariances, std::size_t channels, std::span<const int> labels);

    /**
     * @param[in] covariance  Trial covariance in the calibration channel space.
     * @return Distance to each fitted mean, keyed by the original class label.
     * @since 3.0.0
     */
    [[nodiscard]] std::map<int, double> distances(std::span<const double> covariance) const;

    /**
     * @param[in] covariance  Trial covariance in the calibration channel space.
     * @return Nearest class label; exact ties favour the smallest label.
     * @since 3.0.0
     */
    [[nodiscard]] int predict(std::span<const double> covariance) const;

    /**
     * Move only the labelled mean along its affine-invariant geodesic towards the trial.
     *
     * @param[in] covariance  Trial covariance in the calibration channel space.
     * @param[in] trueLabel   Independently observed label, already present during calibration.
     * @param[in] step        Fraction of geodesic distance in [0, 1]; zero freezes, one replaces the mean.
     * @since 3.0.0
     */
    void updateSupervised(std::span<const double> covariance, int trueLabel, double step);

    /**
     * @param[in] label  A fitted class label.
     * @return Row-major prototype, valid until the next fit or update of that label.
     * @since 3.0.0
     */
    [[nodiscard]] std::span<const double> classMean(int label) const;

private:
    std::size_t m_nChannels = 0;
    std::map<int, std::vector<double>> m_mapMeans;
};

} // namespace mne

#endif // ML_DECODING_RIEMANNIAN_MDM_H
