//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     setupmri.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     2006
 * @brief    SetupMri class declaration.
 *           Ported from the original MNE C tools mne_setup_mri (shell script) and
 *           mne_make_cor_set (C program) by Matti Hamalainen.
 *           Cross-referenced with MNE-Python (which never ported this tool, as
 *           modern MNE-Python reads .mgz files directly via nibabel).
 */

#ifndef SETUPMRI_H
#define SETUPMRI_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/mri/mri_volume.h>

#include <mne/core/transform.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>

//=============================================================================================================
// DEFINE NAMESPACE MNESETUPMRI
//=============================================================================================================

namespace MNESETUPMRI
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class MNESetupMriSettings;

//=============================================================================================================
/**
 * Sets up FreeSurfer MRI data for use with MNE software.
 *
 * This class implements the functionality of the original MNE C tools:
 * - mne_setup_mri: Creates the Neuromag directory structure
 * - mne_make_cor_set: Converts COR slices or .mgz files to COR.fif
 *
 * The actual I/O operations (MGH/MGZ reading, COR reading, COR.fif writing)
 * are delegated to the mne_mri library classes:
 *   - mne::MGHReader  — reads .mgz/.mgh files
 *   - mne::FreeSurferCORReader  — reads COR-NNN slice files
 *   - mne::CORFIFFWriter — writes COR.fif FIFF files
 *
 * @brief Sets up MRI data for MNE use.
 */
class SetupMri
{
public:
    //=========================================================================================================
    /**
     * Constructs the SetupMri processor.
     *
     * @param[in] settings  The parsed command-line settings.
     */
    SetupMri(const MNESetupMriSettings& settings);

    //=========================================================================================================
    /**
     * Runs the MRI setup process.
     *
     * @return 0 on success, 1 on failure.
     */
    int run();

private:
    //=========================================================================================================
    /**
     * Process a single MRI set (e.g., "T1" or "brain").
     *
     * @param[in] mriName  Name of the MRI set.
     *
     * @return true on success.
     */
    bool processMriSet(const std::string& mriName);

    //=========================================================================================================

    const MNESetupMriSettings& m_settings; /**< Command-line settings. */
};

} // namespace MNESETUPMRI

#endif // SETUPMRI_H
