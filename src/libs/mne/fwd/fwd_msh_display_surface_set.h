//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fwd_msh_display_surface_set.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     April 2017
 * @brief    Set of @ref mne::FwdMshDisplaySurface objects sharing a camera, lights and selection.
 *
 * @ref mne::FwdMshDisplaySurfaceSet aggregates one or more renderable
 * surfaces with the @ref mne::FwdMshEyes camera, the
 * @ref mne::FwdMshLightSet lighting rig and the @ref mne::FwdMshPicked vertex
 * selection so the legacy viewer state can be saved and restored as a
 * single object.
 */

#ifndef FWD_MSH_DISPLAY_SURFACE_SET_H
#define FWD_MSH_DISPLAY_SURFACE_SET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string>
#include <memory>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// mne FORWARD DECLARATIONS
//=============================================================================================================

class FwdMshDisplaySurface;
class FwdMshLightSet;
class FwdSurfacePatch;

//=============================================================================================================
/**
 * Replaces  *mshDisplaySurfaceSet, mshDisplaySurfaceSetRec struct (analyze_types.c). Note that another implementation can be found in movie_types.h
 *
 * @brief The MNE Msh Display FreeSurferSurface Set class holds information about a set of surfaces to be rendered.
 *
 * @snippet ex_mne_api/main.cpp mne_surface_usage
 */
class FWDSHARED_EXPORT FwdMshDisplaySurfaceSet
{
public:
    //=========================================================================================================
    /**
     * Constructs the FwdMshDisplaySurfaceSet.
     *
     * @param[in] nsurf  Number of surface slots to allocate (all initially inactive and drawable).
     */
    FwdMshDisplaySurfaceSet(int nsurf = 0);

    //=========================================================================================================
    /**
     * Destroys the FwdMshDisplaySurfaceSet.
     */
    ~FwdMshDisplaySurfaceSet();

    /**
     * Load left and right hemisphere FreeSurfer surfaces (with curvature) from
     * the subjects directory, configuring eye positions and lighting.
     *
     * @param[in] subject_id    Subject name.
     * @param[in] surf          Surface type name (e.g. "inflated", "white").
     * @param[in] subjects_dir  Path to the FreeSurfer subjects directory.
     *
     * @return A new display surface set, or NULL on failure. Caller takes ownership.
     */
    static std::unique_ptr<FwdMshDisplaySurfaceSet> load(const std::string& subject_id, const std::string& surf, const std::filesystem::path& subjects_dir);

    /**
     * Read a BEM surface from a FIFF file, optionally validate that it is
     * topologically closed (via solid-angle check), and add it to this set.
     *
     * @param[in] filepath    Path to the BEM FIFF file.
     * @param[in] kind        BEM surface kind constant.
     * @param[in] bemname     Display name for the surface.
     * @param[in] full_geom   If non-zero, compute full geometry information.
     * @param[in] check       If non-zero, verify the surface is closed.
     *
     * @return OK on success, FAIL on error.
     */
    int add_bem_surface(const std::filesystem::path& filepath,
                        int kind,
                        const std::string& bemname,
                        int full_geom,
                        int check);

    /**
     * Add a new surface to the set, or replace an existing surface with the
     * same ID if @p replace is true.
     *
     * @param[in] newSurf    The surface to add or use as replacement.
     * @param[in] replace    If true, replace an existing surface with matching ID.
     * @param[in] isDrawable   Whether the surface should be marked as drawable.
     */
    void add_replace_surface(std::unique_ptr<FwdMshDisplaySurface> newSurf,
                             bool replace,
                             bool isDrawable);

    /**
     * Assign hemisphere-appropriate eye positions and up-vectors to each
     * surface (left eye for left hemisphere, right eye for right).
     */
    void apply_left_right_eyes();

    /**
     * Apply the left-eye position and up-vector uniformly to all surfaces
     * regardless of hemisphere.
     */
    void apply_left_eyes();

    /**
     * Initialize the custom light set (if needed) and apply it as the
     * active lighting configuration.
     */
    void setup_current_lights();

    /**
     * Create a default set of 8 directional lights if custom lights have
     * not been initialized yet.
     */
    static void initialize_custom_lights();

    /**
     * Deep-copy a light set including all individual light entries.
     *
     * @param[in] s   The light set to duplicate.
     *
     * @return A new deep copy. Caller takes ownership.
     */
    static std::unique_ptr<FwdMshLightSet> dup_light_set(const FwdMshLightSet& s);

    /**
     * Replace the current active lighting with a deep copy of the provided
     * light set.
     *
     * @param[in] set   The light set to apply.
     */
    void setup_lights(const FwdMshLightSet& set);

public:
    std::string subj;                                         /**< The name of the subject. */
    std::string morph_subj;                                   /**< The subject we are morphing to. */
    std::vector<std::unique_ptr<FwdMshDisplaySurface>> surfs; /**< Array of display surfaces (owned). */
    std::vector<std::unique_ptr<FwdSurfacePatch>> patches;    /**< Optional flat patches for display (owned). */
    std::vector<float> patch_rot;                             /**< Rotation angles for the (flat) patches. */
    int nsurf;                                                /**< Number of surfaces. */
    bool use_patches;                                         /**< Whether to use patches for display. */
    Eigen::VectorXi active;                                   /**< Boolean array indicating which surfaces are currently active. */
    Eigen::VectorXi drawable;                                 /**< Boolean array indicating which surfaces could be drawn. */
    std::unique_ptr<FwdMshLightSet> lights;                   /**< Current active lighting configuration. */
    float rot[3];                                             /**< Rotation angles of the MRI (in radians). */
    float move[3];                                            /**< Translation offset for the origin. */
    float fov;                                                /**< Field of view (extent of the surface). */
    float fov_scale;                                          /**< Scale factor for extra space around FOV. */
    float eye[3];                                             /**< Eye position for viewing (used in composite views). */
    float up[3];                                              /**< Up vector for viewing. */
    float bg_color[3];                                        /**< Background color (RGB). */
    float text_color[3];                                      /**< Text color (RGB). */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne

#endif // FWD_MSH_DISPLAY_SURFACE_SET_H
