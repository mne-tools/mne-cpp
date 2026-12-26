//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     resolution_matrix.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Resolution-matrix analysis for linear inverse operators — point-spread and cross-talk functions.
 *
 * @ref mne::ResolutionMatrix computes
 * @f$ \mathbf{R} = \mathbf{K}\,\mathbf{L} @f$ from an inverse kernel
 * @c K and a leadfield @c L, then exposes the column-wise point-spread
 * functions (PSF), row-wise cross-talk functions (CTF), spatial-spread
 * and peak-localisation-error metrics that characterise the spatial
 * resolution of an inverse operator. The class follows the methodology
 * of Hauk et al. (NeuroImage 2011) — used in mne-python's
 * @c mne.minimum_norm.resolution_matrix module — so that resolution
 * diagnostics produced by mne-cpp are directly comparable to the
 * upstream Python results.
 */

#ifndef INV_RESOLUTION_MATRIX_H
#define INV_RESOLUTION_MATRIX_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inv_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class Forward;
class Info;
class InverseOperator;

//=============================================================================================================
/**
 * @brief Resolution matrix analysis for linear inverse operators.
 *
 * The resolution matrix R = K · L, where K is the inverse operator (kernel)
 * and L is the lead field (forward operator). Columns of R are point-spread
 * functions (PSFs) and rows are cross-talk functions (CTFs). Peak localisation error and spatial
 * dispersion evaluate one estimate against a known source (Molins et al. 2008, Lin et al. 2006, used for
 * the CMNE evaluation in Dinh et al. 2021).
 *
 * @snippet ex_inv_api/main.cpp inv_resolution_matrix_usage
 *
 * @snippet ex_inv_api/main.cpp mne_cortical_map_usage
 *
 * @snippet ex_inv_api/main.cpp resolution_metrics_usage
 */
class INVSHARED_EXPORT ResolutionMatrix
{
public:
    //=========================================================================================================
    /**
     * Compute the resolution matrix R = inverseKernel × leadField.
     *
     * @param[in] matInverseKernel   Inverse operator matrix (n_sources × n_channels).
     * @param[in] matLeadField       Forward operator / lead field (n_channels × n_sources).
     * @return                       Resolution matrix (n_sources × n_sources).
     */
    static Eigen::MatrixXd compute(const Eigen::MatrixXd& matInverseKernel,
                                   const Eigen::MatrixXd& matLeadField);

    //=========================================================================================================
    /**
     * Compute the resolution matrix M = K G of an inverse operator, as mne.minimum_norm.make_inverse_resolution_matrix.
     *
     * K is the inverse operator kernel; G holds the rows of the forward gain for the kernel's channels,
     * matched by name. A loose inverse kernel is in surface coordinates, so a Cartesian free forward is
     * rotated to match.
     *
     * @param[in] fwd    The forward solution containing the gain matrix.
     * @param[in] inv    The inverse operator (must have been prepared / have a kernel).
     * @param[in] info   The measurement info for channel selection.
     *
     * @return The resolution matrix (n_sources x n_sources); empty if the kernel or the forward is empty or
     *         a channel of the kernel is not in the forward.
     *
     * @since 2.2.0
     */
    static Eigen::MatrixXd compute(const Forward& fwd,
                                   const InverseOperator& inv,
                                   const Info& info);

    //=========================================================================================================
    /**
     * Extract the point-spread function (PSF) for a given source index.
     * The PSF is the column of the resolution matrix at the source index.
     *
     * @param[in] matResolution   Resolution matrix (n_sources × n_sources).
     * @param[in] iSourceIdx      Source index.
     * @return                    PSF vector (n_sources).
     */
    static Eigen::VectorXd getPsf(const Eigen::MatrixXd& matResolution,
                                  int iSourceIdx);

    //=========================================================================================================
    /**
     * Extract the cross-talk function (CTF) for a given source index.
     * The CTF is the row of the resolution matrix at the source index.
     *
     * @param[in] matResolution   Resolution matrix (n_sources × n_sources).
     * @param[in] iSourceIdx      Source index.
     * @return                    CTF vector (n_sources).
     */
    static Eigen::VectorXd getCtf(const Eigen::MatrixXd& matResolution,
                                  int iSourceIdx);

    //=========================================================================================================
    /**
     * Extract PSFs for multiple source indices.
     *
     * @param[in] matResolution   Resolution matrix.
     * @param[in] vecSourceIdx    Source indices.
     * @return                    One column per requested index, in order. Out-of-range indices give zero columns.
     */
    static Eigen::MatrixXd getPsfs(const Eigen::MatrixXd& matResolution,
                                   const Eigen::VectorXi& vecSourceIdx);

    //=========================================================================================================
    /**
     * Extract CTFs for multiple source indices.
     *
     * @param[in] matResolution   Resolution matrix.
     * @param[in] vecSourceIdx    Source indices.
     * @return                    One row per requested index, in order. Out-of-range indices give zero rows.
     */
    static Eigen::MatrixXd getCtfs(const Eigen::MatrixXd& matResolution,
                                   const Eigen::VectorXi& vecSourceIdx);

    //=========================================================================================================
    /**
     * Compute spatial spread (peak-width) metric for each source.
     *
     * The spatial deviation "sd_ext" of mne.minimum_norm.resolution_metrics: the root-mean-square
     * distance from the true source, weighted by the squared PSF magnitude. For a free-orientation
     * estimate of fixed sources, each consecutive triple of rows is one source vector. Transpose
     * a square matrix for the CTF metric. Distances use the units of @p matPositions (MNE reports cm).
     *
     * @param[in] matResolution   Resolution matrix (N × N or 3N × N).
     * @param[in] matPositions    Source positions (N × 3) in source order.
     * @return                    Spread per source (zero for a null PSF), or an empty vector for mismatched shapes.
     */
    static Eigen::VectorXd spatialSpread(const Eigen::MatrixXd& matResolution,
                                         const Eigen::MatrixX3d& matPositions);

    //=========================================================================================================
    /**
     * Compute peak localisation error for each source.
     *
     * Distance from the true source to the largest PSF magnitude ("peak_err" of
     * mne.minimum_norm.resolution_metrics). For a free-orientation estimate of fixed sources,
     * each consecutive triple of rows is one source vector. Transpose a square matrix for CTFs.
     *
     * @param[in] matResolution   Resolution matrix (N × N or 3N × N).
     * @param[in] matPositions    Source positions (N × 3) in source order.
     * @return                    Distance per source in position units, or an empty vector for mismatched shapes.
     */
    static Eigen::VectorXd peakLocalisationError(const Eigen::MatrixXd& matResolution,
                                                 const Eigen::MatrixX3d& matPositions);

    //=========================================================================================================
    /**
     * Peak localisation error of one estimate: the Euclidean distance between the true and the estimated peak.
     *
     * @param[in] truePos        True source position (3D).
     * @param[in] estimatedPos   Estimated source position (3D).
     *
     * @return Distance (same unit as input, typically mm).
     *
     * @since 2.2.0
     */
    static double peakLocalisationError(const Eigen::Vector3d& truePos,
                                        const Eigen::Vector3d& estimatedPos);

    //=========================================================================================================
    /**
     * Spatial dispersion of one estimate: the amplitude-weighted mean distance from the peak,
     * SD = sum_k |a_k| * d(k, peak) / sum_k |a_k|.
     *
     * @param[in] sourceAmplitudes   Source amplitudes (n_sources).
     * @param[in] sourcePositions    Source positions (n_sources x 3).
     * @param[in] peakIndex          Index of the peak source.
     *
     * @return Spatial dispersion in position units, or zero for empty or all-zero amplitudes.
     *
     * @since 2.2.0
     */
    static double spatialDispersion(const Eigen::VectorXd& sourceAmplitudes,
                                    const Eigen::MatrixXd& sourcePositions,
                                    int peakIndex);

    //=========================================================================================================
    /**
     * Find the index of the source with maximum absolute amplitude.
     *
     * @param[in] sourceAmplitudes   Source amplitudes (n_sources).
     *
     * @return Index of the peak source.
     *
     * @since 2.2.0
     */
    static int findPeakIndex(const Eigen::VectorXd& sourceAmplitudes);
};

} // namespace mne

#endif // INV_RESOLUTION_MATRIX_H
