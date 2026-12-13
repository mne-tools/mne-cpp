//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     powell_rap_music.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July 2013
 * @brief    Powell-accelerated RAP-MUSIC variant — replaces the exhaustive pair scan with a Powell line-search refinement.
 *
 * @ref mne::PowellRAPMUSIC derives from @ref mne::RAPMUSIC and
 * overrides the pair-scanning step with a Powell direction-set
 * optimiser, drastically reducing the number of leadfield evaluations
 * per iteration on dense grids. All other behaviour — signal-subspace
 * estimation, recursive projection, stopping criterion, output
 * assembly — is inherited from the base class so results stay
 * comparable to the exhaustive scanner.
 */

#ifndef INV_POWELL_RAP_MUSIC_H
#define INV_POWELL_RAP_MUSIC_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../inv_global.h"
#include "rap_music.h"
#include "music_dipole.h"
#include <mne/core/evoked.h>
#include <mne/fwd/forward.h>
#include <mne/inv/source_estimate.h>
#include <time.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SVD>
#include <Eigen/LU>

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
/**
 * @brief Powell-accelerated RAP MUSIC variant using gradient-free optimization for refined dipole fitting
 *
 * The dipole-pair scan of RAPMUSIC with Powell's coordinate search over the pairs instead of every pair (PWL-RAP-MUSIC,
 * as the clustered real-time examples use it): far fewer pairs are evaluated, and the search may stop at a local
 * optimum. Like RAPMUSIC it has no counterpart in MNE-Python; MNE-Python's RAP-MUSIC is fit_music_dipoles().
 *
 * @snippet ex_inv_beamformer/main.cpp inv_rap_music_usage
 */
class INVSHARED_EXPORT PowellRAPMUSIC : public RAPMUSIC
{
public:
    //=========================================================================================================
    /**
     * Default constructor creates an empty POWELL RAP MUSIC algorithm which still needs to be initialized.
     */
    PowellRAPMUSIC();

    //=========================================================================================================
    /**
     * Constructor which initializes the POWELL RAP MUSIC algorithm with the given model.
     *
     * @param[in] p_pFwd          The model which contains the gain matrix and its corresponding grid matrix.
     * @param[in] p_bSparsed     True when sparse matrices should be used.
     * @param[in] p_iN           The number (default 2) of uncorrelated sources, which should be found. Starting with.
     *                           the strongest.
     * @param[in] p_dThr         The correlation threshold (default 0.5) at which the search for sources stops.
     */
    PowellRAPMUSIC(mne::Forward& p_pFwd, bool p_bSparsed, int p_iN = 2, double p_dThr = 0.5);

    virtual ~PowellRAPMUSIC();

    //=========================================================================================================
    /**
     *
     * Note: Since they are virtual they have to be implemented to be called. Even so the base class RAP MUSIC
     *       implementation is called.
     *
     * @param[in] p_fiffEvoked Evoked data to localize.
     * @param[in] pick_normal Keep only the component normal to the cortex.
     *
     * @return
     */
    virtual SourceEstimate calculateInverse(const mne::Evoked& p_fiffEvoked, bool pick_normal = false);

    //=========================================================================================================
    /**
     *
     * Note: Since they are virtual they have to be implemented to be called. Even so the base class RAP MUSIC
     *       implementation is called.
     *
     * @param[in] data Measurement data (channels x samples).
     * @param[in] tmin Time of the first sample in seconds.
     * @param[in] tstep Time between samples in seconds.
     * @param[in] pick_normal Keep only the component normal to the cortex.
     *
     * @return
     */
    virtual SourceEstimate calculateInverse(const Eigen::MatrixXd& data, float tmin, float tstep, bool pick_normal = false) const;

    virtual SourceEstimate calculateInverse(const Eigen::MatrixXd& p_matMeasurement, std::vector<MUSICDipolePair<double>>& p_RapDipoles) const;

    static int PowellOffset(int p_iRow, int p_iNumPoints);

    static void PowellIdxVec(int p_iRow, int p_iNumPoints, Eigen::VectorXi& p_pVecElements);

    virtual const char* getName() const;
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} //NAMESPACE

#endif // INV_POWELL_RAP_MUSIC_H
