//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     trap_music.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Truncated RAP-MUSIC (TRAP-MUSIC) source-localisation algorithm — sub-space truncation per iteration for robust correlated-source resolution.
 *
 * @ref mne::TRAPMUSIC implements the TRAP-MUSIC algorithm of
 * Mäkelä et al., NeuroImage 197, 616-626 (2019). It extends classic
 * RAP-MUSIC by truncating the signal subspace by one dimension after
 * each found source, which removes the rank-collapse failure mode that
 * RAP-MUSIC exhibits when sources are strongly correlated. The class
 * scans the leadfield for the grid point with the largest subspace
 * correlation, projects it out, truncates the subspace and repeats
 * until the requested source count is reached or the correlation drops
 * below the user threshold. Returns the found dipoles as an @ref mne::Dipole
 * (position, orientation and correlation per dipole) and keeps their grid
 * indices and correlations.
 */

#ifndef INV_TRAP_MUSIC_H
#define INV_TRAP_MUSIC_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../inv_global.h"
#include <mne/inv/dipole_fit/dipole.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
//=============================================================================================================
/**
 * @brief TRAP-MUSIC (Truncated RAP-MUSIC) source localization.
 *
 * Extends RAP-MUSIC by adding a truncation step to the signal subspace
 * at each iteration, improving robustness to correlated sources.
 * Uses SVD of the measurement data to estimate the signal subspace,
 * then iteratively scans the lead field for the best-matching dipole,
 * projects it out, and truncates the subspace dimension.
 *
 * Reference: Makela et al., NeuroImage 197, 616-626, 2019.
 *
 * @snippet ex_inv_beamformer/main.cpp inv_trap_music_usage
 */
class INVSHARED_EXPORT TRAPMUSIC
{
public:
    //=========================================================================================================
    /**
     * @brief Construct TRAP-MUSIC scanner.
     *
     * @param[in] iMaxSources   Maximum number of sources to find (default 5).
     * @param[in] dThreshold    Correlation threshold to stop scanning (default 0.85).
     */
    explicit TRAPMUSIC(int iMaxSources = 5, double dThreshold = 0.85);

    //=========================================================================================================
    /**
     * @brief Compute TRAP-MUSIC source localization, as mne.beamformer.trap_music.
     *
     * The found dipoles are returned as a dipole set, one ECD per source in the order found: @c rd is the
     * grid position, @c Q the unit orientation (TRAP-MUSIC estimates no amplitude) and @c good the subspace
     * correlation (0..1). The grid indices and the correlations in double precision are kept in
     * sourceIndices and correlations.
     *
     * @param[in] matLeadField  Lead field matrix (n_channels × n_sources*n_orient).
     * @param[in] matData       Measurement data (n_channels × n_times).
     * @param[in] matSourcePos  Source positions (n_sources × 3).
     * @param[in] iNOrient      Number of orientations per source (1=fixed, 3=free; default 3).
     *
     * @return The found dipoles.
     */
    Dipole compute(const Eigen::MatrixXd& matLeadField,
                   const Eigen::MatrixXd& matData,
                   const Eigen::MatrixXd& matSourcePos,
                   int iNOrient = 3);

    //=========================================================================================================
    /**
     * @brief Compute the MUSIC-type subspace correlation for all source locations.
     *
     * @param[in] matLeadField      Lead field matrix (n_channels × n_sources*n_orient).
     * @param[in] matSignalSubspace Signal subspace (n_channels × n_signal_dims).
     * @param[in] iNOrient          Number of orientations per source (1 or 3).
     *
     * @return Correlation vector (n_sources).
     */
    static Eigen::VectorXd scanCorrelations(const Eigen::MatrixXd& matLeadField,
                                            const Eigen::MatrixXd& matSignalSubspace,
                                            int iNOrient);

    //=========================================================================================================
    // Results, set by compute()

    std::vector<int> sourceIndices;   /**< Lead field grid index of each found dipole, in the order found. */
    std::vector<double> correlations; /**< Subspace correlation (0..1) of each found dipole. */

private:
    int m_iMaxSources;
    double m_dThreshold;
};

} // namespace mne

#endif // INV_TRAP_MUSIC_H
