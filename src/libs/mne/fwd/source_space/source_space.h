//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     source_space.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     January 2017
 * @brief    Single-hemisphere source space (cortical surface or volume grid) loaded from FIFF.
 *
 * @ref mne::SourceSpace replaces the @c mneSourceSpace typedef of
 * @c mne_types.h and is the C++ representation of one decimated source
 * space stored under the @c FIFFB_MNE_SOURCE_SPACE block in a forward /
 * inverse FIFF file. It holds the dense surface (vertices, triangles,
 * normals, neighbouring relations) plus the subset selected by the MNE
 * decimation (@c inuse / @c nuse / @c vertno) used to index the leadfield
 * columns of @ref mne::Forward. The structure is consumed by
 * @ref mne::SourceSpaces (left+right pair), @ref mne::SourceSpaceHemisphere, the BEM
 * tools and every clustering or morphing step in the inverse pipeline.
 */

#ifndef FWD_SOURCE_SPACE_H
#define FWD_SOURCE_SPACE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_global.h>
#include <mne/fwd/surface/surface_or_volume.h>
#include <mne/io/fiff/fiff_stream.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <optional>
#include <ostream>
#include <string>
#include <vector>
#include <memory>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class SourceSpaceHemisphere;

//=============================================================================================================
/**
 * Enumerates the kind of a source space, as src['type'] in MNE-Python; a source estimate carries the kind of
 * the source space it lives on.
 *
 * @since 2.0.0
 */
enum class SourceSpaceType
{
    Unknown = 0,
    Surface,
    Volume,
    Mixed,
    Discrete
};

//=============================================================================================================
/**
 * Implements the MNE Source Space (Replaces typedef mneSurfaceOrVolume mneSourceSpace; struct of MNE-C mne_types.h).
 *
 * @brief This defines a source space
 *
 * @snippet ex_bem_source_spaces/main.cpp mne_source_space_load_surface
 *
 * @snippet ex_bem_source_spaces/main.cpp mne_source_space_filter
 */
class FWDSHARED_EXPORT SourceSpace : public SurfaceOrVolume
{
public:
    //=========================================================================================================
    /**
     * Constructs the MNE Source Space
     *
     * @param[in] vertexCount  Number of vertices; positions, normals and in-use flags are zero-initialized to this size.
     */
    SourceSpace(int vertexCount = 0);

    //=========================================================================================================
    /**
     * Destroys the MNE Source Space
     */
    ~SourceSpace() override;

    //=========================================================================================================
    /**
     * Creates a deep copy of this source space, preserving the actual derived type.
     *
     * @return a shared_ptr to the cloned source space.
     */
    virtual std::shared_ptr<SourceSpace> clone() const;

    //=========================================================================================================
    /**
     * Enable all source points and restore the full vertex list in mesh order.
     * Expanding a decimated selection invalidates its nearest map and patch statistics.
     */
    void enable_all_sources();

    //=========================================================================================================
    /**
     * Determine whether this source space is on the left hemisphere
     * based on the average x-coordinate of all vertices.
     *
     * @return true if left hemisphere, false otherwise.
     */
    bool is_left_hemi() const;

    //=========================================================================================================
    /**
     * Returns the hemisphere id (FIFFV_MNE_SURF_LEFT_HEMI or FIFFV_MNE_SURF_RIGHT_HEMI)
     * for this source space, based on the average x-coordinate of all vertices.
     *
     * @return the deduced hemisphere id.
     */
    int find_source_space_hemi() const;

    //=========================================================================================================
    /**
     * Update the active vertex (inuse) vector and recompute vertno.
     *
     * @param[in] new_inuse   New in-use vector (size np).
     */
    void update_inuse(Eigen::VectorXi new_inuse);

    //=========================================================================================================
    /**
     * Transform this source space into another coordinate frame.
     *
     * @param[in] t   The coordinate transformation to apply.
     * @return OK on success, FAIL on error.
     */
    int transform_source_space(const mne::Transform& t);

    //=========================================================================================================
    /**
     * Compute patch areas (m²), average normals and angular deviations (radians) in active source order.
     * The nearest-source map stays in dense vertex order. Vertices whose source was filtered out have no patch.
     *
     * @return OK on success, FAIL on error.
     */
    int add_patch_stats();

    //=========================================================================================================
    /**
     * Rearrange source space after filtering: recount nuse, rebuild vertno,
     * and recompute patch statistics if nearest info is available.
     */
    void rearrange_source_space();

    //=========================================================================================================
    /**
     * Create a new source space with np vertices and all associated data
     * initialized to defaults.
     *
     * @param[in] vertexCount   Number of vertices.
     * @return Unique pointer to the newly allocated source space.
     */
    static std::unique_ptr<SourceSpace> create_source_space(int vertexCount);

    //=========================================================================================================
    /**
     * Load a FreeSurfer surface from disk, adding full geometry information.
     *
     * @param[in] surf_file   Path to the FreeSurfer surface file.
     * @param[in] curv_file   Path to the curvature file (may be empty).
     * @return Unique pointer to the loaded source space, or nullptr on error.
     */
    static std::unique_ptr<SourceSpace> load_surface(const std::filesystem::path& surf_file,
                                                     const std::filesystem::path& curv_file);

    //=========================================================================================================
    /**
     * Load a FreeSurfer surface from disk, optionally adding geometry information.
     *
     * @param[in] surf_file                 Path to the FreeSurfer surface file.
     * @param[in] curv_file                 Path to the curvature file (may be empty).
     * @param[in] add_geometry              Whether to compute full geometry info.
     * @param[in] check_too_many_neighbors  Whether to error on excess neighbors.
     * @return Unique pointer to the loaded source space, or nullptr on error.
     */
    static std::unique_ptr<SourceSpace> load_surface_geom(const std::filesystem::path& surf_file,
                                                          const std::filesystem::path& curv_file,
                                                          bool add_geometry,
                                                          bool check_too_many_neighbors);

    //=========================================================================================================
    /**
     * Create a volumetric source space by laying out a 3D grid of points
     * within the bounding box of a surface, filtering out points that lie
     * outside the surface or closer than @p mindist to the surface, and
     * establishing 26-neighbor connectivity.
     *
     * @param[in] surf      The bounding surface (e.g. inner skull).
     * @param[in] grid      Grid spacing in meters.
     * @param[in] exclude   Exclusion radius from the center of mass (m).
     * @param[in] mindist   Minimum distance from the surface (m).
     *
     * @return A new volumetric source space, or nullptr on failure.
     */
    static std::unique_ptr<SourceSpace> make_volume_source_space(const MeshSurface& surf,
                                                                 float grid,
                                                                 float exclude,
                                                                 float mindist);

    //=========================================================================================================
    // Source-space filtering, I/O, and label helpers (moved from SurfaceOrVolume)
    //=========================================================================================================

    /**
     * Filter active vertices against an MRI surface, updating the selection and patch membership in place.
     * Positions stay in their original frame. Head-coordinate spaces require an MRI-to-head transform.
     *
     * @param[in]     bounding    Closed bounding surface in MRI coordinates.
     * @param[in]     limit       Minimum distance inside the surface, in metres.
     * @param[in]     mri_head_t  MRI-to-head transform, unused for MRI-coordinate spaces.
     * @param[in,out] spaces      Source spaces whose active vertices and patches are updated.
     * @param[out]    filtered    Optional stream for omitted MRI positions in millimetres.
     * @return OK on success, FAIL for incompatible frames, missing transforms or invalid patch information.
     */
    static int filter_source_spaces(const MeshSurface& bounding,
                                    float limit,
                                    const mne::Transform& mri_head_t,
                                    std::vector<std::unique_ptr<SourceSpace>>& spaces,
                                    std::ostream* filtered);

    static int filter_source_spaces(float limit,
                                    const std::filesystem::path& bemfile,
                                    const mne::Transform& mri_head_t,
                                    std::vector<std::unique_ptr<SourceSpace>>& spaces,
                                    std::ostream* filtered,
                                    bool use_threads);

    static int read_source_spaces(const std::filesystem::path& name,
                                  std::vector<std::unique_ptr<SourceSpace>>& spaces);

    static int transform_source_spaces_to(int targetFrame,
                                          const mne::Transform& t,
                                          std::vector<std::unique_ptr<SourceSpace>>& spaces);

    static int restrict_sources_to_labels(std::vector<std::unique_ptr<SourceSpace>>& spaces,
                                          const std::vector<std::filesystem::path>& labels,
                                          int nlabel);

    //=========================================================================================================
    /**
     * Reads the vertex numbers of a FreeSurfer label file (MNE-C @c read_label).
     *
     * @param[in] label   The label file.
     *
     * @return The vertex numbers, or no value if the file cannot be read.
     */
    static std::optional<Eigen::VectorXi> read_label(const std::filesystem::path& label);

    //=========================================================================================================
    /**
     * Write this source space to a FIFF stream.
     *
     * @param[in] stream         The FIFF output stream.
     * @param[in] selected_only  If true, write only the vertices that are in use.
     *
     * @return FIFF_OK on success, FIFF_FAIL on error.
     */
    int writeToStream(mne::FIFFStream& stream, bool selected_only) const;

    //=========================================================================================================
    /**
     * Downsample a hemisphere source space to an icosahedral subdivision
     * of the given grade.
     *
     * For each vertex of the icosahedron at the requested grade, the
     * nearest vertex in the hemisphere is found and marked as in-use.
     *
     * @param[in] hemi      The hemisphere to downsample.
     * @param[in] icoGrade  Icosahedral subdivision grade (0-7).
     *
     * @return A new SourceSpaceHemisphere with the downsampled vertex selection.
     *
     * @since 2.2.0
     */
    static SourceSpaceHemisphere icoDownsample(const SourceSpaceHemisphere& hemi, int icoGrade);

    //=========================================================================================================
    /**
     * Vertices of a subject's surfaces nearest to an icosahedron of the given grade (mne.grade_to_vertices),
     * found on @c surf/lh.sphere.reg and @c surf/rh.sphere.reg.
     *
     * @param[in] subjectsDir   The FreeSurfer subjects directory.
     * @param[in] subjectName   The subject.
     * @param[in] grade         Icosahedral subdivision grade.
     *
     * @return Sorted vertex numbers for lh and rh, or an empty list if a sphere cannot be read or the grade
     *         maps two icosahedron vertices onto the same surface vertex.
     */
    static std::vector<std::vector<mne::VertexIndex>> gradeToVertices(const std::filesystem::path& subjectsDir, const std::string& subjectName, int grade);

private:
    /**
     * Write volume source space information (neighbors, voxel transforms, interpolator) to a FIFF stream.
     *
     * @param[in] stream         The FIFF output stream.
     * @param[in] selected_only  If true, write only selected (in-use) vertices.
     *
     * @return OK on success, FAIL on error.
     */
    int writeVolumeInfo(mne::FIFFStream& stream, bool selected_only) const;
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne

#endif // FWD_SOURCE_SPACE_H
