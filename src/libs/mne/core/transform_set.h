//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     transform_set.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     April 2017
 * @brief    The MNE-C transform chain from MEG head coordinates to MNI and FreeSurfer Talairach coordinates.
 *
 * C++ peer of the MNE-C @c coordTransSet that @c mne_analyze uses to report a picked
 * location in head, MRI, MNI and Talairach coordinates and that @c mne_collect_transforms
 * gathers into one file; @ref mne::TransformSet::headToMni matches
 * @c mne.head_to_mni.
 */

#ifndef CORE_TRANSFORM_SET_H
#define CORE_TRANSFORM_SET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include <mne/base/string_utils.h>
#include "transform.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The chain of transforms from MEG head coordinates to MNI and FreeSurfer Talairach coordinates.
 *
 * Head -> surface RAS (the FreeSurfer MRI frame) comes from the coregistration, surface RAS -> scanner
 * RAS from the centre (c_ras) of the subject's MRI, scanner RAS -> MNI Talairach from
 * @c mri/transforms/talairach.xfm, and MNI -> FreeSurfer Talairach from the fixed Brett
 * approximations MNE-C uses (one matrix above and one below the AC-PC plane). Empty
 * transforms mark links that are not known.
 *
 * @snippet ex_fiff_api/main.cpp fiff_coord_trans_set_usage
 */
class CORESHARED_EXPORT TransformSet
{
public:
    //=========================================================================================================
    /**
     * Sets the RAS -> MNI transform and the two MNI -> FreeSurfer Talairach transforms (MNE-C
     * mne_mri_add_talairach_transforms).
     *
     * @param[in] rasMni     The scanner RAS -> MNI Talairach transform, as read_mni_transform() reads it from a
     *                       @c talairach.xfm file.
     *
     * @return False, and the set unchanged, if @p rasMni is empty.
     */
    bool addTalairach(const Transform& rasMni);

    //=========================================================================================================
    /**
     * Takes a transform that is a link of the chain, inverted if it goes the other way, in place of the one in
     * the set (MNE-C mne_collect_transforms).
     *
     * @param[in] t   The transform.
     *
     * @return The number of links it was taken for: 1, or 0 if it is no link of the chain.
     *
     * @since 3.0.0
     */
    int add(const Transform& t);

    //=========================================================================================================
    /**
     * @return Every non-empty transform of the chain, head -> MRI first.
     *
     * @since 3.0.0
     */
    std::vector<Transform> links() const;

    //=========================================================================================================
    /**
     * Maps MEG head coordinates to MNI Talairach coordinates, as @c mne.head_to_mni does.
     *
     * @param[in] rr     Points in head coordinates (metres), one per row.
     *
     * @return The points in MNI Talairach coordinates (metres), or an empty matrix if a link of the chain is missing.
     */
    Eigen::MatrixX3f headToMni(const Eigen::MatrixX3f& rr) const;

    //=========================================================================================================
    /**
     * Maps MNI Talairach coordinates to FreeSurfer Talairach coordinates, using the transform
     * for points above or below the AC-PC plane (MNI z > 0 or not).
     *
     * @param[in] rr     Points in MNI Talairach coordinates (metres), one per row.
     *
     * @return The points in FreeSurfer Talairach coordinates (metres), or an empty matrix if the transforms are missing.
     */
    Eigen::MatrixX3f mniToTalairach(const Eigen::MatrixX3f& rr) const;

    Transform head_surf_RAS_t;   /**< Transform from MEG head coordinates to surface RAS. */
    Transform surf_RAS_RAS_t;    /**< Transform from surface RAS to RAS (nonzero origin) coordinates. */
    Transform RAS_MNI_tal_t;     /**< Transform from RAS (nonzero origin) to MNI Talairach coordinates. */
    Transform MNI_tal_tal_gtz_t; /**< Transform MNI Talairach to FreeSurfer Talairach coordinates (z > 0). */
    Transform MNI_tal_tal_ltz_t; /**< Transform MNI Talairach to FreeSurfer Talairach coordinates (z < 0). */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_fiff

#endif // CORE_TRANSFORM_SET_H
