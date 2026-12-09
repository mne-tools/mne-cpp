//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     forward_solver_settings.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February 2017
 * @brief    ForwardSolverSettings implementation — default initialisation and @c checkIntegrity validation of the @c mne_forward_solution parameter set consumed by ForwardSolver.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "forward_solver_settings.h"
#include <mne/base/placement_issue.h>
#include <mne/base/log.h>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// DEFINES
//=============================================================================================================

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/**
 * Constructs a ForwardSolverSettings object with default member values.
 */
ForwardSolverSettings::ForwardSolverSettings()
{
    initMembers();
}

//=============================================================================================================

/**
 * Destroys the ForwardSolverSettings object.
 */
ForwardSolverSettings::~ForwardSolverSettings()
{
    //ToDo Garbage collection
}

//=============================================================================================================

/**
 * Validate that all required settings have been specified.
 *
 * Checks for source space name, MRI-to-head transform, measurement file,
 * solution output name, and that at least MEG or EEG is selected.
 */
bool ForwardSolverSettings::checkIntegrity() const
{
    if (srcname.empty()) {
        mne::Log::critical("Source space name is missing. Use the --src option to specify it.");
        return false;
    }
    if (!mri_head_ident) {
        if (mriname.empty() && transname.empty()) {
            mne::Log::critical("{} MRI <-> head coordinate transformation is missing. Use the --mri or --trans option to specify it.", mne::placement_issue_tag(mne::PlacementIssue::MissingTransform));
            return false;
        }
    }
    if (measname.empty()) {
        mne::Log::critical("Source of coil and electrode locations is missing. Use the --meas option to specify it.");
        return false;
    }
    if (solname.empty()) {
        mne::Log::critical("Solution name is missing. Use the --fwd option to specify it.");
        return false;
    }
    if (!(include_meg || include_eeg)) {
        mne::Log::critical("Employ the --meg and --eeg options to select MEG and/or EEG");
        return false;
    }
    return true;
}

//=============================================================================================================

/**
 * Initialize all data members to their default values.
 */
void ForwardSolverSettings::initMembers()
{
    // Init origin
    r0 << 0.0f, 0.0f, 0.04f;

    mri_head_ident = false;
    filter_spaces = true;
    accurate = false;
    fixed_ori = false;
    include_meg = false;
    include_eeg = false;
    compute_grad = false;
    mindist = 0.0f;
    coord_frame = FIFFV_COORD_HEAD;
    do_all = false;
    nlabel = 0;

    eeg_sphere_rad = 0.09f;
    scale_eeg_pos = false;
    use_equiv_eeg = true;
    use_threads = true;

    pInfo = nullptr;
    meg_head_t = mne::Transform();
}
