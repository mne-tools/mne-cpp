//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2015-2026 MNE-CPP Authors
 *
 * @file     bem_surface.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Jana Kiesel <jana.kiesel@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           sheinke <simon.j.w.heinke@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     June 2015
 * @brief    Single closed BEM surface (triangulation, normals, conductivity).
 *
 * @ref mne::BEMSurface stores one of the head-model boundary
 * surfaces of an @ref mne::BEMSurfaceSet "BEMSurfaceSet": vertices, oriented triangles, vertex
 * normals, surface id (inner skull / outer skull / scalp), coordinate
 * frame and conductivity. FIFF tags: @c FIFFB_BEM_SURF,
 * @c FIFF_BEM_SURF_ID, @c FIFF_BEM_SURF_NTRI, @c FIFF_BEM_SURF_TRIANGLES,
 * @c FIFF_BEM_SURF_NODES, @c FIFF_BEM_SURF_NORMALS.
 */

#ifndef FWD_BEM_SURFACE_H
#define FWD_BEM_SURFACE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_global.h>
#include <mne/fwd/surface/mesh_surface.h>
#include <mne/io/fiff/fiff_types.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

//=============================================================================================================
/**
 * BEM surface geometry information.
 *
 * Inherits core geometry (vertices, normals, triangles, neighbors)
 * from MeshSurface/SurfaceOrVolume. Adds BEM-specific computed
 * triangle metadata (centers, normals, areas) and I/O.
 *
 * @brief BEM surface provides geometry information
 *
 * @snippet ex_bem_source_spaces/main.cpp mne_bem_usage
 */
class FWDSHARED_EXPORT BEMSurface : public MeshSurface
{
public:
    //=========================================================================================================
    /**
     * Constructors the bem surface.
     */
    BEMSurface();

    //=========================================================================================================
    /**
     * Copy constructor.
     *
     * @param[in] p_MNEBemSurface    BEM surface which should be copied.
     */
    BEMSurface(const BEMSurface& p_MNEBemSurface);

    //=========================================================================================================
    /**
     * Copy assignment. Every member has value semantics, so the
     * compiler-generated member-wise assignment is correct. It is declared
     * explicitly because declaring a copy constructor and/or a destructor
     * deprecates the implicitly generated one.
     *
     * @param[in] other   Object to assign from.
     *
     * @return reference to this object.
     */
    BEMSurface& operator=(const BEMSurface& other) = default;

    //=========================================================================================================
    /**
     * Destroys the BEM surface.
     */
    ~BEMSurface();

    //=========================================================================================================
    /**
     * Initializes the BEM surface.
     */
    void clear();

    //=========================================================================================================
    /**
     * Definition of the   mne_add_triangle_data function in mne_add_geometry_info.c
     *
     * Completes triangulation info
     *
     * @return true if succeeded, false otherwise.
     */
    bool addTriangleData();

    //=========================================================================================================
    /**
     * Add vertex normals and neighbourhood information
     *
     * @return true if succeeded, false otherwise.
     */
    bool add_geometry_info();

    //=========================================================================================================
    /**
     * Definition of the addVertexNormals function in mne_add_geometry_info.c
     *
     * Completes triangulation info
     *
     * @return true if succeeded, false otherwise.
     */
    bool addVertexNormals();

    //=========================================================================================================
    /**
     * Map bem id integers to human-readable names
     *
     * @param[in] id  The bem id integer.
     *
     * @return Human readable form of the bem id.
     */
    static std::string id_name(int id);

    //=========================================================================================================
    /**
     * Decimate the outer skin surface to the target vertex counts
     * using iterative edge collapse simplification.
     *
     * @param[in] outerSkin       The outer skin BEM surface to decimate.
     * @param[in] targetVertices  List of target vertex counts (default: {2562, 10242, 40962}).
     *
     * @return A list of decimated BEM surfaces, one per target resolution.
     *
     * @since 2.2.0
     */
    static std::vector<BEMSurface> makeScalpSurfaces(
        const BEMSurface& outerSkin,
        const std::vector<int>& targetVertices = {2562, 10242, 40962});

public:
    Eigen::MatrixX3d tri_cent; /**< Triangle centers. */
    Eigen::MatrixX3d tri_nn;   /**< Triangle normals. */
    Eigen::VectorXd tri_area;  /**< Triangle areas. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE

#endif // MNE_BEMSURFACE_H
