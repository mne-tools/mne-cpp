//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     forward_solver.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     February 2017
 * @brief    Top-level driver that assembles the MEG/EEG lead-field matrix G from a source space, sensor array and volume-conductor model.
 *
 * ForwardSolver is the C++ analogue of the @c mne_forward_solution
 * command-line tool: given a ForwardSolverSettings (source-space file, BEM
 * or sphere model, raw/measurement file, coil-definition file,
 * coordinate transforms, accuracy level), it loads every piece of input
 * data, sets up the requested volume-conductor model (BEM via
 * ConductorModel or analytic sphere via EEGSphereModel), wraps the
 * resulting field/grad callbacks in a CTF/4D compensation layer when
 * needed, and runs the parallel dipole loop that fills G column by
 * column. The output @c Forward carries G plus all metadata
 * (source orientations, channel info, projection operators) that the
 * downstream inverse stage requires.
 *
 * @c updateHeadPos() supports head-motion-corrected averaging: it
 * re-evaluates only the MEG block of G after a new device-to-head
 * transform without re-touching the source space or BEM solution,
 * matching the behaviour of MNE-C @c mne_forward_solution -- update_head_pos.
 */

#ifndef FWD_FORWARD_SOLVER_H
#define FWD_FORWARD_SOLVER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_global.h>
#include "forward_solver_settings.h"
#include "sensor_coil_set.h"
#include <mne/fwd/bem/eeg_sphere_model_set.h>
#include <mne/fwd/bem/conductor_model.h>
#include <mne/core/transform.h>
#include <mne/io/fiff/fiff_types.h>
#include <mne/core/info_base.h>
#include <mne/core/compensation.h>
#include <mne/fwd/source_space/source_space.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <vector>
#include <memory>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class NamedMatrix;
}

namespace mne
{
class Forward;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Implements the forward-solution computation driver.
 *
 * ForwardSolver is the worker/factory that takes a ForwardSolverSettings,
 * initialises all required data structures (coil definitions, BEM or
 * sphere model, source spaces, compensation data, coordinate transforms)
 * and assembles the MEG/EEG lead-field matrix @c G one dipole column at
 * a time. The computed Forward is returned by
 * @ref calculateFwd; @ref updateHeadPos rebuilds only the MEG block
 * after a new device-to-head transform.
 *
 * @brief Top-level driver for MEG/EEG forward-solution computation.
 *
 * @snippet ex_fwd_api/main.cpp compute_fwd_usage
 */
class FWDSHARED_EXPORT ForwardSolver
{
public:
    //=========================================================================================================
    /**
     * Constructs a ForwardSolver and initialises all data structures needed for the
     * forward computation according to @a pSettings.
     *
     * @param[in] pSettings   Shared pointer to the forward computation settings.
     */
    explicit ForwardSolver(std::shared_ptr<ForwardSolverSettings> pSettings);

    //=========================================================================================================
    /**
     * Destructor.
     */
    virtual ~ForwardSolver();

    //=========================================================================================================
    /**
     * Perform the forward calculation.
     *
     * @return The computed forward solution, or nullptr on error.
     */
    std::unique_ptr<mne::Forward> calculateFwd();

    //=========================================================================================================
    /**
     * Update the head position with a new device-to-head transform and
     * recompute the MEG portion of the forward solution.
     *
     * @param[in] transDevHead   The updated device-to-head coordinate transform.
     * @param[in,out] fwd        The forward solution to update in place.
     * @return True on success, false on error.
     */
    bool updateHeadPos(const mne::Transform& transDevHead, mne::Forward& fwd);

private:
    //=========================================================================================================
    /**
     * Read source spaces, coordinate transforms, channel information, coil
     * definitions, compensation data, and BEM model.  Populates all
     * computation state members and the public fields of fwdSolution.
     */
    void initFwd();

    //=========================================================================================================
    /**
     * Populate metadata fields of a forward solution from the current
     * computation state (settings, source spaces, channel info, etc.).
     */
    void populateMetadata(mne::Forward& fwd);

    //=========================================================================================================
    // Computation state
    //=========================================================================================================

    std::vector<std::unique_ptr<mne::SourceSpace>> m_spaces; /**< Source spaces. */
    int m_iNSource = 0;                                      /**< Number of active source points. */
    std::unique_ptr<SensorCoilSet> m_templates;              /**< Template coil set. */
    std::unique_ptr<SensorCoilSet> m_megcoils;               /**< MEG coil set. */
    std::unique_ptr<SensorCoilSet> m_compcoils;              /**< Compensator coil set. */
    std::unique_ptr<SensorCoilSet> m_eegels;                 /**< EEG electrode set. */
    std::vector<mne::Compensation> m_comps;                  /**< CTF compensation matrices of the measurement info. */
    std::unique_ptr<EEGSphereModelSet> m_eegModels;          /**< EEG sphere model set. */
    std::unique_ptr<EEGSphereModel> m_eegModel;              /**< Active EEG sphere model. */
    std::unique_ptr<ConductorModel> m_bemModel;              /**< BEM model. */
    bool m_bInitialized = false;                             /**< Whether initFwd completed. */

    std::vector<mne::ChannelInfo> m_listMegChs;  /**< MEG channel information. */
    std::vector<mne::ChannelInfo> m_listEegChs;  /**< EEG channel information. */
    std::vector<mne::ChannelInfo> m_listCompChs; /**< Compensator channel list. */
    int m_iNChan = 0;                            /**< Number of channels. */

    mne::FIFFId m_mri_id;        /**< MRI file ID. */
    mne::InfoId m_meas_id;       /**< Measurement ID. */
    mne::Transform m_mri_head_t; /**< MRI-to-head transform. */
    mne::Transform m_meg_head_t; /**< MEG-to-head transform. */

    std::shared_ptr<mne::InfoBase> m_pInfoBase;         /**< Measurement info. */
    std::shared_ptr<ForwardSolverSettings> m_pSettings; /**< Forward computation settings. */

    mne::NamedMatrix m_meg_forward;      /**< MEG forward matrix. */
    mne::NamedMatrix m_meg_forward_grad; /**< MEG gradient forward matrix. */
    mne::NamedMatrix m_eeg_forward;      /**< EEG forward matrix. */
    mne::NamedMatrix m_eeg_forward_grad; /**< EEG gradient forward matrix. */

    std::filesystem::path m_qPath; /**< Coil definition file path. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

} // namespace mne

#endif // FWD_FORWARD_SOLVER_H
