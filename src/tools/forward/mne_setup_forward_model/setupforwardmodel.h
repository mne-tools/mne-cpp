//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     setupforwardmodel.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     2006
 * @brief    SetupForwardModel class declaration.
 *
 *           Ported from the original MNE shell script mne_setup_forward_model
 *           by Matti Hamalainen (SVN $Id: mne_setup_forward_model 3282).
 *
 *           Sets up the BEM for forward modeling by:
 *             1. Creating a BEM geometry FIFF file from triangulated surfaces
 *             2. Exporting ASCII .pnt and FreeSurfer .surf files
 *             3. Computing the BEM solution matrix (optional)
 *
 *           Cross-referenced with MNE-Python's mne.make_bem_model() and
 *           mne.make_bem_solution().
 */

#ifndef SETUPFORWARDMODEL_H
#define SETUPFORWARDMODEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_bem_surface.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>

//=============================================================================================================
// DEFINE NAMESPACE MNESETUPFORWARDMODEL
//=============================================================================================================

namespace MNESETUPFORWARDMODEL
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class MNESetupForwardModelSettings;

//=============================================================================================================
/**
 * Sets up the BEM for forward modeling.
 *
 * This class implements the full workflow of the original mne_setup_forward_model
 * shell script:
 *   1. Locate BEM surface files (inner_skull, outer_skull, outer_skin)
 *   2. Read surfaces and create a BEM geometry FIFF file (mne_surf2bem equivalent)
 *   3. Export .pnt (ASCII vertex) and .surf (FreeSurfer binary) files
 *      (mne_list_bem equivalent)
 *   4. Compute the BEM solution matrix (mne_prepare_bem_model equivalent)
 *
 * @brief Sets up BEM for forward modeling.
 */
class SetupForwardModel
{
public:
    //=========================================================================================================
    /**
     * Constructs the SetupForwardModel processor.
     *
     * @param[in] settings  The parsed command-line settings.
     */
    SetupForwardModel(const MNESetupForwardModelSettings& settings);

    //=========================================================================================================
    /**
     * Runs the BEM setup process.
     *
     * @return 0 on success, 1 on failure.
     */
    int run();

private:
    //=========================================================================================================
    /**
     * Locates a BEM surface file in the bem directory.
     *
     * Tries two naming conventions:
     *   1. <bem_dir>/<name>.<ext>
     *   2. <bem_dir>/<subject>-<name>.<ext>
     *
     * @param[in] bemDir   The BEM directory path.
     * @param[in] name     FreeSurferSurface name (e.g., "inner_skull").
     * @param[in] ext      File extension ("tri" or "surf").
     * @param[out] path    The found file path.
     *
     * @return true if the file was found.
     */
    bool locateSurface(const std::string& bemDir, const std::string& name,
                       const std::string& ext, std::string& path) const;

    //=========================================================================================================
    /**
     * Reads an ASCII triangle file and populates an FwdBemSurface.
     *
     * @param[in] fileName  Path to the .tri file.
     * @param[in] id        BEM surface ID to assign.
     * @param[in] sigma     Conductivity [S/m].
     * @param[in] shift     Vertex shift along normals [mm].
     * @param[out] surf     The populated BEM surface.
     *
     * @return true on success.
     */
    bool readAsciiTriFile(const std::string& fileName, int id, float sigma,
                          float shift, mne::FwdBemSurface& surf) const;

    //=========================================================================================================
    /**
     * Reads a FreeSurfer binary surface file and populates an FwdBemSurface.
     *
     * @param[in] fileName  Path to the .surf file.
     * @param[in] id        BEM surface ID to assign.
     * @param[in] sigma     Conductivity [S/m].
     * @param[in] shift     Vertex shift along normals [mm].
     * @param[out] surf     The populated BEM surface.
     *
     * @return true on success.
     */
    bool readFreeSurferSurf(const std::string& fileName, int id, float sigma,
                            float shift, mne::FwdBemSurface& surf) const;

    //=========================================================================================================
    /**
     * Shifts surface vertices outward along their normals.
     *
     * @param[in,out] surf   The surface to modify.
     * @param[in]     shift  Shift distance in meters.
     */
    void shiftVertices(mne::FwdBemSurface& surf, float shift) const;

    //=========================================================================================================
    /**
     * Exports a BEM surface as an ASCII .pnt file (mne_list_bem equivalent).
     *
     * Format: one vertex per line as "x y z" in millimeters.
     *
     * @param[in] surf      The BEM surface to export.
     * @param[in] fileName  Output .pnt file path.
     *
     * @return true on success.
     */
    bool exportPntFile(const mne::FwdBemSurface& surf,
                       const std::string& fileName) const;

    //=========================================================================================================
    /**
     * Exports a BEM surface as a FreeSurfer binary .surf file
     * (mne_list_bem --surf equivalent).
     *
     * @param[in] surf      The BEM surface to export.
     * @param[in] fileName  Output .surf file path.
     *
     * @return true on success.
     */
    bool exportSurfFile(const mne::FwdBemSurface& surf,
                        const std::string& fileName) const;

    //=========================================================================================================
    /**
     * Computes and saves the BEM solution matrix
     * (mne_prepare_bem_model equivalent).
     *
     * Uses the FwdBemModel to load the BEM geometry, compute the linear
     * collocation solution, and writes the result as a -sol.fif file.
     *
     * @param[in] bemFile   Path to the BEM geometry FIFF file.
     * @param[in] solFile   Path for the output BEM solution file.
     *
     * @return true on success.
     */
    bool prepareBemSolution(const std::string& bemFile,
                            const std::string& solFile) const;

    //=========================================================================================================

    const MNESetupForwardModelSettings& m_settings; /**< Command-line settings. */
};

} // namespace MNESETUPFORWARDMODEL

#endif // SETUPFORWARDMODEL_H
