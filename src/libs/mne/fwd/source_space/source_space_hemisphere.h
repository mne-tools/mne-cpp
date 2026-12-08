//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     source_space_hemisphere.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     August 2012
 * @brief    Per-hemisphere cortical surface bundle with decimation, patch info and rendering buffers.
 *
 * @ref mne::SourceSpaceHemisphere is the visualisation-friendly counterpart
 * of @ref mne::SourceSpace "SourceSpace": in addition to vertices, triangles and the MNE
 * decimation it carries pre-computed vertex normals, triangle centroids,
 * tri-areas, the patch information used by surface-oriented inverse
 * solvers and a colour table sourced from a FreeSurfer annotation. It is
 * the unit DISP3D draws from and that morphing (@ref mne::MorphMap),
 * labelling and cluster operations operate on.
 */

#ifndef FWD_SOURCE_SPACE_HEMISPHERE_H
#define FWD_SOURCE_SPACE_HEMISPHERE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_global.h>
#include "source_space.h"
#include <mne/fwd/forward_cluster_info.h>
#include <mne/base/error.h>
#include <mne/io/fiff/fiff_types.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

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
// FORWARD DECLARATIONS
//=============================================================================================================

//=============================================================================================================
/**
 * Hemisphere source space geometry information
 *
 * @brief Hemisphere provides geometry information
 *
 * @snippet ex_bem_source_spaces/main.cpp mne_source_spaces_usage
 */
class FWDSHARED_EXPORT SourceSpaceHemisphere : public SourceSpace
{
public:
    //=========================================================================================================
    /**
     * Constructors the hemisphere source space.
     */
    SourceSpaceHemisphere();

    //=========================================================================================================
    /**
     * Copy constructor.
     *
     * @param[in] p_MNEHemisphere    Hemisphere source space which should be copied.
     */
    SourceSpaceHemisphere(const SourceSpaceHemisphere& p_MNEHemisphere);

    //=========================================================================================================
    /**
     * A hemisphere of the fields of a plain source space (points, normals, triangles, the sources in use), e.g. one
     * ForwardSolver read; the patch, triangle and cluster information stays empty until it is computed. With it a
     * computed forward solution holds hemispheres like one read from a file, so it can be clustered.
     *
     * @param[in] space   The source space.
     *
     * @since 3.0.0
     */
    explicit SourceSpaceHemisphere(const SourceSpace& space);

    //=========================================================================================================
    /**
     * Move constructor: takes over the fields the copy constructor copies.
     *
     * @param[in] other   Hemisphere to move from; left valid but unspecified.
     *
     * @since 3.0.0
     */
    SourceSpaceHemisphere(SourceSpaceHemisphere&& other) noexcept;

    //=========================================================================================================
    /**
     * Destroys the hemisphere source space.
     */
    ~SourceSpaceHemisphere() override;

    //=========================================================================================================
    /**
     * Creates a deep copy of this hemisphere, preserving the SourceSpaceHemisphere type.
     *
     * @return a shared_ptr<SourceSpace> pointing to a cloned SourceSpaceHemisphere.
     */
    std::shared_ptr<SourceSpace> clone() const override;

    //=========================================================================================================
    /**
     * Add vertex normals and neighbourhood information to this hemisphere.
     *
     * @return true if succeeded, false otherwise.
     */
    bool add_geometry_info();

    //=========================================================================================================
    /**
     * Complete triangulation information (triangle centers, normals, areas)
     * for both the main and use triangulations.
     *
     * @return true if succeeded, false otherwise.
     */
    bool complete_source_space_info();

    //=========================================================================================================
    /**
     * Compute patch statistics from the nearest-vertex data. Fills
     * pinfo (per-patch vertex lists) and patch_inds (patch index per vertex).
     *
     * @return true if patch info was computed, false if nearest data is empty.
     */
    bool compute_patch_info();

    //=========================================================================================================
    /**
     * Initializes the hemisphere source space.
     */
    void clear();

    //=========================================================================================================
    /**
     * is hemisphere clustered?
     *
     * @return true if hemisphere is clustered, false otherwise.
     */
    inline bool isClustered() const;

    //=========================================================================================================
    /**
     * The vertex that stands for a source on the surface of the hemisphere: the centroid of its cluster for a
     * clustered source space, whose vertno holds label ids, else the source's own vertex vertno(source).
     *
     * @param[in] source   Index of the source in this hemisphere, 0 to vertno.size() - 1.
     *
     * @return The vertex, a row of rr; ErrorCode::InvalidArgument if the source does not exist, the cluster
     *         information does not cover the sources or the vertex is not on the surface.
     *
     * @since 3.0.0
     */
    [[nodiscard]] mne::Expected<int> sourceVertex(Eigen::Index source) const;

    //=========================================================================================================
    /**
     * The vertices of each source of the hemisphere: those of its cluster for a clustered source space, else the
     * source's own vertex.
     *
     * @return One list of vertices (rows of rr) per source, in the order of vertno; ErrorCode::InvalidArgument for
     *         a cluster without vertices, cluster information that does not cover the sources or a vertex that is
     *         not on the surface.
     *
     * @since 3.0.0
     */
    [[nodiscard]] mne::Expected<std::vector<Eigen::VectorXi>> sourceVertices() const;

    //=========================================================================================================
    /**
     * mne_transform_source_space_to
     *
     * ### MNE toolbox root function ###
     *
     * Definition of the mne_transform_source_space_to for a single hemisphere function
     * Transform source space data to the desired coordinate system.
     *
     * @param[in] dest       The id of the destination coordinate system (FIFFV_COORD_...).
     * @param[in] p_Trans    The coordinate transformation structure to use.
     *
     * @return true if succeeded, false otherwise.
     */
    bool transform_hemisphere_to(mne::fiff_int_t dest, const mne::Transform& p_Trans);

    //=========================================================================================================
    /**
     * mne_python _write_one_source_space
     *
     * ### MNE toolbox root function ###
     *
     * Write the hemisphere to a FIF stream
     *
     * @param[in] stream  The stream to write to.
     */
    void writeToStream(mne::FIFFStream& stream) const;

    //=========================================================================================================
    /**
     * Copy assignment operator.
     *
     * @param[in] other    The SourceSpaceHemisphere to assign from.
     *
     * @return Reference to this object.
     */
    SourceSpaceHemisphere& operator=(const SourceSpaceHemisphere& other);

    //=========================================================================================================
    /**
     * Move assignment: takes over the fields the copy assignment copies.
     *
     * @param[in] other   Hemisphere to move from; left valid but unspecified.
     *
     * @return Reference to this object.
     *
     * @since 3.0.0
     */
    SourceSpaceHemisphere& operator=(SourceSpaceHemisphere&& other) noexcept;

    //ToDo write(IODevice &)

    /**
     * Overloaded == operator to compare an object to this instance.
     *
     * @param[in] a    The object which should be compared to.
     * @param[in] b Right-hand hemisphere.
     *
     * @return true if equal, false otherwise.
     */
    friend bool operator==(const SourceSpaceHemisphere& a, const SourceSpaceHemisphere& b);

public:
    // --- Fields inherited from SurfaceOrVolume via SourceSpace ---
    // type, id, np, ntri, coord_frame, rr, nn, nuse, inuse, vertno,
    // nuse_tri, dist_limit, dist, nearest, neighbor_tri, neighbor_vert
    // are all available through the base class.
    // Use nearestVertIdx() / nearestDistVec() accessors for VectorXi/VectorXd views.

    // --- Shadowing fields (different type from base — TODO: unify in Phase 2) ---
    // tris / use_tris removed: now use inherited itris / use_itris (TrianglesT, row-major)
    // nearest / nearest_dist removed: now use inherited vector<NearestSource> nearest
    //   + nearestVertIdx() / nearestDistVec() accessors
    // dist removed: now use inherited FIFFSparseMatrix dist + toEigenSparse() / fromEigenSparse()
    std::vector<Eigen::VectorXi> pinfo; /**< Patch information (using option -cps during mne_setup_source_space). */
    Eigen::VectorXi patch_inds;         /**< List of neighboring vertices in the high resolution triangulation. */

    // --- SourceSpaceHemisphere-specific fields ---
    Eigen::MatrixX3d tri_cent;     /**< Triangle centers. */
    Eigen::MatrixX3d tri_nn;       /**< Triangle normals. */
    Eigen::VectorXd tri_area;      /**< Triangle areas. */
    Eigen::MatrixX3d use_tri_cent; /**< Triangle centers of used triangles. */
    Eigen::MatrixX3d use_tri_nn;   /**< Triangle normals of used triangles. */
    Eigen::VectorXd use_tri_area;  /**< Triangle areas of used triangles. */

    ForwardClusterInfo cluster_info; /**< Holds the cluster information. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

inline bool SourceSpaceHemisphere::isClustered() const
{
    return !cluster_info.empty();
}

//=============================================================================================================

inline bool operator==(const SourceSpaceHemisphere& a, const SourceSpaceHemisphere& b)
{
    if (a.pinfo.size() == b.pinfo.size()) {
        for (int i = 0; i < std::ssize(a.pinfo); ++i) {
            if (!a.pinfo.at(i).isApprox(b.pinfo.at(i))) {
                return false;
            }
        }
    } else {
        return false;
    }

    return (a.type == b.type && a.id == b.id && a.np == b.np && a.ntri == b.ntri && a.coord_frame == b.coord_frame && a.rr.isApprox(b.rr, 0.0001f) && a.nn.isApprox(b.nn, 0.0001f) && a.itris.isApprox(b.itris) && a.nuse == b.nuse && a.inuse.isApprox(b.inuse) && a.vertno.isApprox(b.vertno) && a.nuse_tri == b.nuse_tri && a.use_itris.isApprox(b.use_itris) && a.nearestVertIdx().isApprox(b.nearestVertIdx()) && a.nearestDistVec().isApprox(b.nearestDistVec(), 0.0001) && a.patch_inds.isApprox(b.patch_inds) &&
            //a.dist_limit == b.dist_limit && //TODO: We still not sure if dist_limit can also be a matrix. This needs to be debugged
            [&a, &b]() {
                const auto& sa = a.dist.eigen();
                const auto& sb = b.dist.eigen();
                if (sa.rows() != sb.rows() || sa.cols() != sb.cols())
                    return false;
                if (sa.nonZeros() == 0 && sb.nonZeros() == 0)
                    return true;
                // Sparse, not dense: a full source space has np x np distances, which would not fit in memory
                return sa.isApprox(sb, 0.0001f);
            }() &&
            a.tri_cent.isApprox(b.tri_cent, 0.0001) && a.tri_nn.isApprox(b.tri_nn, 0.0001) && a.tri_area.isApprox(b.tri_area, 0.0001) && a.use_tri_cent.isApprox(b.use_tri_cent, 0.0001) && a.use_tri_nn.isApprox(b.use_tri_nn, 0.0001) && a.use_tri_area.isApprox(b.use_tri_area, 0.0001) && [&a, &b]() {
                if (a.neighbor_tri.size() != b.neighbor_tri.size())
                    return false;
                for (size_t i = 0; i < a.neighbor_tri.size(); ++i) {
                    if (a.neighbor_tri[i].size() != b.neighbor_tri[i].size())
                        return false;
                    if (a.neighbor_tri[i].size() > 0 && !(a.neighbor_tri[i].array() == b.neighbor_tri[i].array()).all())
                        return false;
                }
                return true;
            }() &&
            [&a, &b]() {
                if (a.neighbor_vert.size() != b.neighbor_vert.size())
                    return false;
                for (size_t i = 0; i < a.neighbor_vert.size(); ++i) {
                    if (a.neighbor_vert[i].size() != b.neighbor_vert[i].size())
                        return false;
                    if (a.neighbor_vert[i].size() > 0 && !(a.neighbor_vert[i].array() == b.neighbor_vert[i].array()).all())
                        return false;
                }
                return true;
            }() &&
            a.cluster_info == b.cluster_info);
}
} // NAMESPACE

#endif // FWD_SOURCE_SPACE_HEMISPHERE_H
