//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     surface_or_volume.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     January 2017
 * @brief    Discriminated geometry container that can represent either a triangulated surface or a discrete/volume source space.
 *
 * @ref mne::SurfaceOrVolume is the direct port of the
 * @c mneSurfaceOrVolumeRec / @c mneSourceSpaceRec structure of MNE-C and
 * is the common base used by @ref mne::SourceSpace and @ref mne::BEMSurface.
 * It carries the union of fields used by both flavours - vertices,
 * triangles, normals, voxel size and lattice geometry - so a single
 * loader can return either kind without templated machinery.
 */

#ifndef FWD_SURFACE_OR_VOLUME_H
#define FWD_SURFACE_OR_VOLUME_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_global.h>
#include <mne/mri/mgh_reader.h>
#include <mne/mri/mri_volume.h>
#include "mesh_triangle.h"
#include <mne/fwd/source_space/nearest_source.h>
#include <mne/fwd/source_space/source_patch.h>
#include <mne/io/fiff/fiff_sparse_matrix.h>
#include <mne/core/transform.h>
#include <mne/io/fiff/fiff_stream.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <memory>
#include <optional>
#include <vector>

inline constexpr auto FIFF_MNE_SOURCE_SPACE_NNEIGHBORS = 3594; /* Number of neighbors for each source space point (used for volume source spaces) */
inline constexpr auto FIFF_MNE_SOURCE_SPACE_NEIGHBORS = 3595;  /* Neighbors for each source space point (used for volume source spaces) */

#define FIFFV_MNE_COORD_SURFACE_RAS FIFFV_COORD_MRI /* The surface RAS coordinates */

inline constexpr auto TRIANGLE_FILE_MAGIC_NUMBER = (0xfffffe);
inline constexpr auto NEW_QUAD_FILE_MAGIC_NUMBER = (0xfffffd);
inline constexpr auto QUAD_FILE_MAGIC_NUMBER = (0xffffff);

inline constexpr auto TAG_OLD_SURF_GEOM = 20;

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class DigitizerData;
class FiffStream;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// SOURCE-SPACE TYPE CONSTANTS
//=============================================================================================================

/**
 * @name Source-space types
 * Discriminators for the @c type field in SurfaceOrVolume / SourceSpace.
 * @{
 */
inline constexpr auto MNE_SOURCE_SPACE_UNKNOWN = -1; /**< Type not yet determined. */
inline constexpr auto MNE_SOURCE_SPACE_SURFACE = 1;  /**< FreeSurferSurface-based source space. */
inline constexpr auto MNE_SOURCE_SPACE_VOLUME = 2;   /**< Volumetric (3-D grid) source space. */
inline constexpr auto MNE_SOURCE_SPACE_DISCRETE = 3; /**< Discrete point set. */
/** @} */

//=============================================================================================================
// mne FORWARD DECLARATIONS
//=============================================================================================================

class SourceSpace;
class MeshSurface;

//=============================================================================================================
/**
 * @brief Defines a source space or a surface.
 *
 * Holds vertex positions, normals, triangulation, patch statistics,
 * neighborhood connectivity, and optional volume-grid metadata for
 * MEG/EEG source-space analysis.
 */
class FWDSHARED_EXPORT SurfaceOrVolume
{
public:
    /*
     * Eigen convenience types – row-major so that row(i).data() gives
     * a contiguous 3-element pointer, matching the old float** / int** layout.
     */
    typedef Eigen::Matrix<float, Eigen::Dynamic, 3, Eigen::RowMajor> PointsT;  /**< Type abbreviation for np x 3 point data. */
    typedef Eigen::Matrix<float, Eigen::Dynamic, 3, Eigen::RowMajor> NormalsT; /**< Type abbreviation for np x 3 normal data. */
    typedef Eigen::Matrix<int, Eigen::Dynamic, 3, Eigen::RowMajor> TrianglesT; /**< Type abbreviation for ntri x 3 triangle indices. */

    //=========================================================================================================
    /**
     * @brief Constructs the MNE Surface or Volume.
     */
    SurfaceOrVolume();

    //=========================================================================================================
    /**
     * @brief Destroys the MNE Surface or Volume description.
     */
    virtual ~SurfaceOrVolume();

    SurfaceOrVolume(const SurfaceOrVolume&) = default;
    SurfaceOrVolume& operator=(const SurfaceOrVolume&) = default;
    SurfaceOrVolume(SurfaceOrVolume&&) noexcept = default;
    SurfaceOrVolume& operator=(SurfaceOrVolume&&) noexcept = default;

    /**
     * Compute the solid angle subtended by a triangle as seen from a given point
     * using van Oosterom's formula (scalar triple product of the edge vectors).
     *
     * @param[in] from      The observation point (3-element float array).
     * @param[in] tri       The triangle whose solid angle is computed.
     *
     * @return The solid angle in steradians.
     */
    static double solid_angle(const Eigen::Vector3f& from, /* From this point... */
                              const mne::MeshTriangle& tri);

    /**
     * Set all vertex curvature values to 1.0 (uniform curvature),
     * if not already present.
     */
    void add_uniform_curv();

    /**
     * Populate the Triangle structures for both the full and in-use
     * triangulations by computing edge vectors, normals, and areas.
     * Accumulates the total surface area into tot_area.
     */
    void add_triangle_data();


    /**
     * Compute the center of mass (mean position) of a set of points.
     *
     * @param[in]  rr   Array of 3D point coordinates.
     * @param[in]  np   Number of points.
     * @param[out] cm   Receives the center of mass (3-element float array).
     */
    static void compute_cm(const PointsT& rr, int np, float (&cm)[3]);

    /**
     * Compute and store the center of mass of a surface's vertices.
     */
    void compute_surface_cm();

    /**
     * Compute the Euclidean distances from each vertex to its topological
     * neighbors and store them in the vert_dist array.
     */
    void calculate_vertex_distances();

    /**
     * Compute vertex normals by area-weighted accumulation of triangle
     * normals, then normalize to unit length. Also calls add_triangle_data()
     * and compute_surface_cm().
     *
     * @return OK on success, FAIL on error.
     */
    int add_vertex_normals();

    /**
     * Build complete geometry information for a source space: triangle data,
     * vertex normals, neighbor-triangle lists, neighbor-vertex lists, vertex
     * distances, and center of mass. Optionally checks for topological
     * defects (excessive number of neighbors).
     *
     * @param[in]      do_normals               If non-zero, compute vertex normals.
     * @param[in]      check_too_many_neighbors If non-zero, fail on excessive neighbor count.
     *
     * @return OK on success, FAIL on error.
     */
    int add_geometry_info(bool do_normals, bool check_too_many_neighbors);

    /**
     * Convenience overload that adds geometry information with border detection
     * disabled and excess-neighbor checking enabled.
     *
     * @param[in]      do_normals   If non-zero, compute vertex normals.
     *
     * @return OK on success, FAIL on error.
     */
    int add_geometry_info(bool do_normals);

    /**
     * Add geometry information with excess-neighbor checking disabled
     * (warns instead of failing when a vertex has too many neighbors).
     *
     * @param[in]      do_normals   If non-zero, compute vertex normals.
     *
     * @return OK on success, FAIL on error.
     */
    int add_geometry_info2(bool do_normals);


    /**
     * Extract the nearest in-use vertex indices from the nearest vector.
     * Equivalent to the old SourceSpaceHemisphere::nearest (VectorXi).
     *
     * @return VectorXi where element i = nearest[i].nearest.
     */
    Eigen::VectorXi nearestVertIdx() const;

    /**
     * Extract the nearest distances from the nearest vector as doubles.
     * Equivalent to the old SourceSpaceHemisphere::nearest_dist (VectorXd).
     *
     * @return VectorXd where element i = (double)nearest[i].dist.
     */
    Eigen::VectorXd nearestDistVec() const;

    /**
     * Populate the nearest vector from separate index and distance arrays.
     * Sets vert = i, patch = nullptr for each entry.
     *
     * @param[in] nearestIdx   Nearest in-use vertex index for each vertex.
     * @param[in] nearestDist  Distance to nearest in-use vertex for each vertex.
     */
    void setNearestData(const Eigen::VectorXi& nearestIdx, const Eigen::VectorXd& nearestDist);


public:
    int type;            /**< Is this a volume or a surface. */
    std::string subject; /**< Name (id) of the subject. */
    int id;              /**< FreeSurferSurface id. */
    int coord_frame;     /**< Which coordinate system the data are in now. */
    /*
     * These relate to the FreeSurfer way
     */
    std::optional<MRIVolume> vol_geom;    /**< Geometry of the MRI volume the surface was made from (sizes and centre in mm), from the file footer. */
    std::vector<MGHReader::Tag> mgh_tags; /**< Tags listed in the file footer, in file order. */
    /*
     * These are meaningful for both surfaces and volumes
     */
    int np;      /**< Number of vertices. */
    PointsT rr;  /**< The vertex locations (np x 3, row-major). */
    NormalsT nn; /**< FreeSurferSurface normals at these points (np x 3, row-major). */
    float cm[3]; /**< Center of mass of the vertex cloud. */

    /**
     * Return a read-only map to the k-th vertex position (3 contiguous floats).
     *
     * @param[in] k  Vertex index (0 to np - 1).
     * @return Read-only view of row k of rr, in m.
     */
    Eigen::Map<const Eigen::Vector3f> point(int k) const
    {
        return Eigen::Map<const Eigen::Vector3f>(rr.row(k).data());
    }
    /**
     * Return a mutable map to the k-th vertex position.
     *
     * @param[in] k  Vertex index (0 to np - 1).
     * @return Writable view of row k of rr, in m.
     */
    Eigen::Map<Eigen::Vector3f> point(int k)
    {
        return Eigen::Map<Eigen::Vector3f>(rr.row(k).data());
    }
    /**
     * Return a read-only map to the k-th vertex normal (3 contiguous floats).
     *
     * @param[in] k  Vertex index (0 to np - 1).
     * @return Read-only view of row k of nn (unit normal).
     */
    Eigen::Map<const Eigen::Vector3f> normal(int k) const
    {
        return Eigen::Map<const Eigen::Vector3f>(nn.row(k).data());
    }

    Eigen::VectorXi inuse;  /**< Boolean array indicating whether each vertex is in use in the source space (np elements). */
    Eigen::VectorXi vertno; /**< Vertex numbers of the used vertices in the full source space (nuse elements). */
    int nuse;               /**< Number of vertices in use. */

    std::vector<Eigen::VectorXi> neighbor_vert; /**< Vertices neighboring each vertex (np entries, variable length). */
    Eigen::VectorXi nneighbor_vert;             /**< Number of vertices neighboring each vertex (np elements). */
    std::vector<Eigen::VectorXf> vert_dist;     /**< Euclidean distances between neighboring vertices (np entries, variable length). */
    /*
     * These are for surfaces only
     */
    float sigma; /**< Conductivity of a BEM compartment (-1 if not set). */

    int ntri;                       /**< Number of triangles in the surface. */
    std::vector<MeshTriangle> tris; /**< The full triangulation data (ntri elements). */
    TrianglesT itris;               /**< Triangle vertex indices (ntri x 3, row-major). */
    float tot_area;                 /**< Total area of the surface, computed from the triangles (m^2). */

    int nuse_tri;                       /**< Number of triangles in the in-use triangulation. */
    std::vector<MeshTriangle> use_tris; /**< Triangulation data for the in-use vertices. */
    TrianglesT use_itris;               /**< Vertex indices for the in-use triangulation (row-major). */

    std::vector<Eigen::VectorXi> neighbor_tri; /**< Neighboring triangles for each vertex (np entries, variable length). */
    Eigen::VectorXi nneighbor_tri;             /**< Number of neighboring triangles for each vertex (np elements). */

    std::vector<NearestSource> nearest;              /**< Nearest in-use vertex info for each vertex (np elements). */
    std::vector<std::optional<SourcePatch>> patches; /**< Patch information for each in-use vertex (nuse elements). */

    mne::FiffSparseMatrix dist; /**< Distances between (used) vertices along the surface. */
    float dist_limit;           /**< Distance limit: values above this were not computed. Negative means only used vertices were considered. */

    Eigen::VectorXf curv; /**< The FreeSurfer curvature values (np elements). */
    Eigen::VectorXf val;  /**< Auxiliary values associated with the vertices (np elements). */
    /*
     * These are for volumes only
     */
    std::optional<mne::Transform> voxel_surf_RAS_t;     /**< Transform from voxel coordinates to surface RAS (MRI) coordinates. */
    int vol_dims[3];                                    /**< Dimensions of the volume grid (width x height x depth). Present only for complete rectangular grids including unused vertices. */
    float voxel_size[3];                                /**< Voxel size in meters, derived from the voxel transform. */
    std::optional<mne::FiffSparseMatrix> interpolator;  /**< Sparse matrix to interpolate from source space into an MRI volume. */
    std::string MRI_volume;                             /**< Path to the MRI volume file the interpolator is based on. */
    std::optional<mne::Transform> MRI_voxel_surf_RAS_t; /**< Voxel-to-surface-RAS transform for the associated MRI volume. */
    std::optional<mne::Transform> MRI_surf_RAS_RAS_t;   /**< Transform from surface RAS to scanner RAS in the associated MRI volume. */
    int MRI_vol_dims[3];                                /**< Dimensions of the associated MRI volume (width x height x depth). */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne

#endif // FWD_SURFACE_OR_VOLUME_H
