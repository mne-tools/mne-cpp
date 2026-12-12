//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brainsurface.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Renderable cortical / BEM mesh: CPU geometry, colour and annotation streams for the renderer.
 *
 * BrainSurface is the core 3-D primitive of mne_viz_qt. It owns the CPU
 * streams the renderer uploads: geometry (@ref mne::viz::VertexData,
 * position and normal), packed-ABGR colour, packed-ABGR annotation
 * colour and the triangle indices. Each stream has its own generation,
 * so a source-estimate frame re-uploads only the 4-byte colour stream.
 *
 * Per-vertex colour is computed once on the CPU from one of four
 * sources selected by @ref mne::viz::VisualizationMode &mdash; flat base colour,
 * FreeSurferAnnotation parcellation, scientific curvature shading (Lambertian
 * ambient + sulcal darkening), or a source-time-course value mapped
 * through the active colormap &mdash; then packed into the second
 * colour slot so a single fragment shader covers every mode by
 * blending the two colour streams.
 *
 * The class accepts geometry from a @ref mne::FreeSurferSurface, an
 * @ref mne::BEMSurface or raw Eigen matrices, and can carry a
 * @c BrainSurface::TissueType "TissueType" tag so the renderer knows whether the mesh is a
 * cortex, skin, skull or generic shell for alpha / lighting tuning.
 */

#ifndef VIZ_BRAINSURFACE_H
#define VIZ_BRAINSURFACE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include "../figures/style.h"
#include "rendertypes.h"
#include <mne/fs/freesurfer_surface.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fwd/bem/bem_surface_set.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// STRUCTS
//=============================================================================================================

namespace mne::viz
{

/**
 * @brief Geometry of one brain surface vertex: position and normal.
 *
 * @snippet ex_brain_scene/main.cpp brain_surface_usage
 */
struct VertexData
{
    Eigen::Vector3f pos = Eigen::Vector3f::Zero();  /**< Position. */
    Eigen::Vector3f norm = Eigen::Vector3f::Zero(); /**< Normal. */
};

//=============================================================================================================
/**
 * The geometry of a BrainSurface as it was loaded, before the display transforms of BrainSurface::applyTransform()
 * and BrainSurface::translateX(): an immutable copy that a loading thread reads while the drawing thread moves the
 * surface. Distances along the mesh, which the mapping of source estimates uses, are those of the loaded surface.
 *
 * @brief Loaded vertex positions and triangles of a brain surface.
 *
 * @since 3.0.0
 */
struct VIZSHARED_EXPORT SurfaceGeometry
{
    Eigen::MatrixX3f rr;   /**< Vertex positions in the frame of the loaded surface, in m. */
    Eigen::MatrixX3i tris; /**< Three vertex indices per triangle. */

    /**
     * @return The vertices that share a triangle edge with each vertex, in ascending order.
     *
     * @since 3.0.0
     */
    std::vector<Eigen::VectorXi> neighbors() const;
};

//=============================================================================================================
/**
 * BrainSurface manages the geometry and visual properties of a single brain mesh.
 *
 * @brief Renderable cortical surface mesh with per-vertex color, curvature data, and GPU buffer management.
 *
 * @snippet ex_brain_scene/main.cpp brain_surface_usage
 */
class VIZSHARED_EXPORT BrainSurface
{
public:
    //=========================================================================================================
    /**
     * Default Constructor
     */
    BrainSurface();

    //=========================================================================================================
    /**
     * Destructor
     */
    ~BrainSurface();

    enum TissueType
    {
        TissueUnknown = 0,
        TissueBrain = 1,
        TissueSkin = 2,       // Head/Scalp surface
        TissueOuterSkull = 3, // Outer skull bone
        TissueInnerSkull = 4  // Inner skull bone
    };

    //=========================================================================================================
    /**
     * Set the visibility of the surface.
     *
     * @param[in] visible    True if visible.
     */
    void setVisible(bool visible);

    //=========================================================================================================
    /**
     * Check if the surface is visible.
     *
     * @return True if visible.
     */
    bool isVisible() const
    {
        return m_visible;
    }

    //=========================================================================================================
    /**
     * Set the hemisphere index.
     *
     * @param[in] hemi       0 for Left, 1 for Right.
     */
    void setHemi(int hemi)
    {
        m_hemi = hemi;
    }

    //=========================================================================================================
    /**
     * Set the tissue type (Brain, Skin, Skull, etc.).
     *
     * @param[in] type       TissueType enum value.
     */
    void setTissueType(TissueType type)
    {
        m_tissueType = type;
    }

    //=========================================================================================================
    /**
     * Get the tissue type.
     *
     * @return TissueType enum value.
     */
    TissueType tissueType() const
    {
        return m_tissueType;
    }

    //=========================================================================================================
    /**
     * Get the hemisphere index.
     *
     * @return Hemisphere index (0=LH, 1=RH).
     */
    int hemi() const
    {
        return m_hemi;
    }

    //=========================================================================================================
    /**
     * Load geometry from a FreeSurfer surface.
     *
     * @param[in] surf       Input FreeSurfer surface.
     */
    void fromSurface(const mne::FreeSurferSurface& surf);

    //=========================================================================================================
    /**
     * Load geometry from a MNE BEM surface.
     *
     * @param[in] surf       Input BEM surface.
     * @param[in] color      Base color for the surface.
     * @param[in] minVertices Splits the triangles in four until there are as many vertices, the vertices of @p surf
     *                        first, e.g. for a field to be smooth on a coarse helmet or scalp (since 3.0.0).
     */
    void fromBemSurface(const mne::BEMSurface& surf, const Color& color = Color::white(), int minVertices = 0);

    //=========================================================================================================
    /**
     * Create surface from raw vertex and triangle data. Vertex normals are the sums of the adjacent face normals.
     *
     * @param[in] vertices   Nx3 matrix of vertex positions.
     * @param[in] triangles  Mx3 matrix of triangle indices.
     * @param[in] color      FreeSurferSurface color.
     */
    void createFromData(const Eigen::MatrixX3f& vertices, const Eigen::MatrixX3i& triangles, const Color& color);

    //=========================================================================================================
    /**
     * Create surface from raw vertex, normal and triangle data.
     *
     * @param[in] vertices   Nx3 matrix of vertex positions.
     * @param[in] normals    Nx3 matrix of vertex normals.
     * @param[in] triangles  Mx3 matrix of triangle indices.
     * @param[in] color      FreeSurferSurface color.
     */
    void createFromData(const Eigen::MatrixX3f& vertices, const Eigen::MatrixX3f& normals, const Eigen::MatrixX3i& triangles, const Color& color);

    //=========================================================================================================
    /**
     * Sets the FreeSurfer curvature of the vertices, e.g. of a surface made with createFromData(): the cortex is then
     * shaded in the curvature greys (gyri light, sulci dark) under its source estimate colours, as after
     * fromSurface().
     *
     * @param[in] curvature  One value per vertex; any other size clears the curvature.
     *
     * @since 3.0.0
     */
    void setCurvature(const Eigen::VectorXf& curvature);

    //=========================================================================================================
    /**
     * Load annotation data from file.
     *
     * @param[in] path       Path to the .annot file.
     * @return True if successful.
     */
    bool loadAnnotation(const std::filesystem::path& path);

    //=========================================================================================================
    /**
     * Add annotation data directly.
     *
     * @param[in] annotation Input annotation data.
     */
    void addAnnotation(const mne::FreeSurferAnnotation& annotation);

    //=========================================================================================================
    /**
     * Give each run of vertices its own label key, so one element of a batched mesh (e.g. one
     * digitizer sphere) can be highlighted on its own.
     *
     * @param[in] verticesPerElement Number of consecutive vertices per element.
     */
    void labelElements(int verticesPerElement);

    //=========================================================================================================
    /**
     * Set the visualization mode (FreeSurferSurface, FreeSurferAnnotation, Scientific).
     *
     * @param[in] mode       VisualizationMode enum.
     */
    void setVisualizationMode(VisualizationMode mode);

    //=========================================================================================================
    /**
     * Apply source estimate colors to vertices.
     *
     * @param[in] colors     Vector of packed ABGR colors, one per vertex.
     */
    void applySourceEstimateColors(const std::vector<uint32_t>& colors);

    /**
     * Clear source estimate overlay colors and restore curvature-based coloring.
     */
    void clearSourceEstimateColors();

    //=========================================================================================================
    /**
     * @return Geometry stream (@ref mne::viz::VertexData per vertex).
     */
    GPUStream geometryStream() const;

    /**
     * @return Colour stream (packed ABGR per vertex; alpha carries the curvature grey on cortex).
     */
    GPUStream colorStream() const;

    /**
     * @return Annotation colour stream (packed ABGR per vertex, 0 where unlabelled).
     */
    GPUStream annotationStream() const;

    /**
     * @return Triangle index stream (three uint32 per triangle).
     */
    GPUStream indexStream() const;

    /**
     * @return Identity of this surface in the renderer's GPU cache.
     */
    const RenderKey& renderKey() const
    {
        return m_renderKey;
    }

    uint32_t indexCount() const
    {
        return m_indexCount;
    }
    uint32_t vertexCount() const
    {
        return static_cast<uint32_t>(m_vertexData.size());
    }

    //=========================================================================================================
    /**
     * Get a copy of the current vertex positions.
     *
     * @return Nx3 matrix of the current (possibly transformed) vertex positions.
     */
    Eigen::MatrixX3f vertexPositions() const;

    //=========================================================================================================
    /**
     * Get a copy of the current vertex normals.
     *
     * @return Nx3 matrix of the current vertex normals.
     */
    Eigen::MatrixX3f vertexNormals() const;

    //=========================================================================================================
    /**
     * Get the triangle index buffer.
     *
     * @return Copy of the index data, three vertex indices per triangle.
     */
    std::vector<uint32_t> triangleIndices() const;

    //=========================================================================================================
    /**
     * Copies the geometry as it was loaded, before any display transform, for a thread that must not read this
     * surface while it moves.
     *
     * @return The loaded vertex positions and triangles.
     *
     * @since 3.0.0
     */
    std::shared_ptr<const SurfaceGeometry> loadedGeometry() const;

    /**
     * @return Current vertex geometry, valid while this surface lives.
     */
    const std::vector<VertexData>& vertexDataRef() const
    {
        return m_vertexData;
    }

    /**
     * @return Per-vertex packed ABGR colours, valid while this surface lives.
     */
    const std::vector<uint32_t>& colorsRef() const
    {
        return m_colors;
    }

    /**
     * @return Per-vertex packed ABGR annotation colours, valid while this surface lives.
     */
    const std::vector<uint32_t>& annotationColorsRef() const
    {
        return m_annotationColors;
    }

    //=========================================================================================================
    /**
     * Get minimum X coordinate.
     *
     * @return Minimum X value.
     */
    float minX() const;

    //=========================================================================================================
    /**
     * Get maximum X coordinate.
     *
     * @return Maximum X value.
     */
    float maxX() const;

    //=========================================================================================================
    /**
     * Get bounding box of the surface.
     * 
     * @param[out] min       Minimum coordinates.
     * @param[out] max       Maximum coordinates.
     */
    void boundingBox(Eigen::Vector3f& min, Eigen::Vector3f& max) const;

    //=========================================================================================================
    /**
     * Test ray intersection with this surface.
     * 
     * @param[in] rayOrigin  Ray origin in world/local space (object is assumed at 0,0,0 usually unless transformed externally).
     *                       Note: The BrainSurface vertices are typically already transformed (e.g. by View3D model matrix logic? 
     *                       No, BrainView applies matrix in shader. The vertices here are raw. 
     *                       So ray must be transformed to local space OR vertices transformed to world.
     * @param[in] rayDir     Ray direction (normalized).
     * @param[out] dist      Distance to intersection.
     * @param[in, out] vertexIdx Index of the vertex closest to the intersection.
     * @return True if intersected.
     */
    bool intersects(const Eigen::Vector3f& rayOrigin, const Eigen::Vector3f& rayDir, float& dist, int& vertexIdx) const;

    //=========================================================================================================
    /**
     * Get the annotation label name for a given vertex.
     * 
     * @param[in] vertexIdx  Index of the vertex.
     * @return Label name.
     */
    std::string getAnnotationLabel(int vertexIdx) const;
    int getAnnotationLabelId(int vertexIdx) const;

    //=========================================================================================================
    /**
     * Set the selected region for highlighting.
     * 
     * @param[in] regionId   The ID of the region to highlight.
     */
    void setSelectedRegion(int regionId);
    /**
     * Translate all vertices along the X axis.
     *
     * @param[in] offset     Amount to translate.
     */
    void translateX(float offset);

    //=========================================================================================================
    /**
     * Apply a generic 4x4 transformation matrix to all vertices and normals.
     *
     * @param[in] m          Transformation matrix.
     */
    void transform(const Eigen::Matrix4f& m);

    //=========================================================================================================
    /**
     * Apply a transformation to the surface starting from the original data.
     * Note: This prevents transformation accumulation.
     *
     * @param[in] m          Transformation matrix.
     */
    void applyTransform(const Eigen::Matrix4f& m);

    //=========================================================================================================
    /**
     * Compute neighbor vertices from triangle connectivity.
     * Required for surface-constrained distance calculations.
     *
     * @return Vector of neighbor indices for each vertex.
     */
    std::vector<Eigen::VectorXi> computeNeighbors() const;

    //=========================================================================================================
    /**
     * Get vertex positions as Eigen matrix.
     *
     * @return Nx3 matrix of vertex positions.
     */
    Eigen::MatrixX3f verticesAsMatrix() const;

    //=========================================================================================================
    /**
     * Set/Get whether to use the default surface color.
     *
     * @param[in] useDefault   True to use the surface's default color as base, false for white.
     */
    void setUseDefaultColor(bool useDefault);

    //=========================================================================================================
    /**
     * Set the colour of a surface without curvature (BEM, sensors, digitizers, source spaces).
     *
     * @param[in] color   New colour; its alpha is the opacity of the holographic shader.
     */
    void setColor(const Color& color);

    void setSelected(bool selected);
    bool isSelected() const
    {
        return m_selected;
    }
    int selectedRegionId() const
    {
        return m_selectedRegionId;
    }
    int selectedVertexStart() const
    {
        return m_selectedVertexStart;
    }

    /**
     * Highlight a contiguous range of vertices (e.g. a single sphere in a batched mesh).
     * Pass start=-1 to clear the vertex range highlight.
     *
     * @param[in] start  First vertex index to highlight (-1 to clear).
     * @param[in] count  Number of vertices to highlight.
     */
    void setSelectedVertexRange(int start, int count);

    /**
     * @return Annotation-stream value of the highlighted vertices (selected region or vertex
     *         range), or nothing when no part of the surface is highlighted.
     */
    std::optional<uint32_t> selectedLabel() const;

private:
    void updateVertexColors();
    void setGeometry(std::vector<VertexData> vertices, std::vector<uint32_t> indices, const Color& color);
    void markGeometryDirty();

    std::vector<VertexData> m_vertexData;
    std::vector<VertexData> m_originalVertexData;
    std::vector<uint32_t> m_colors;
    std::vector<uint32_t> m_annotationColors;
    std::vector<int> m_vertexLabelIds;
    std::vector<uint32_t> m_indexData;
    uint32_t m_indexCount = 0;

    RenderKey m_renderKey;
    std::uint64_t m_geometryGeneration = 0;
    std::uint64_t m_colorGeneration = 0;
    std::uint64_t m_annotationGeneration = 0;
    std::uint64_t m_indexGeneration = 0;

    Color m_defaultColor = Color::white();
    Color m_baseColor = Color::white();

    mne::FreeSurferAnnotation m_annotation;
    bool m_hasAnnotation = false;
    VisualizationMode m_visMode = ModeSurface;
    std::vector<float> m_curvature;
    std::vector<uint32_t> m_stcColors;

    bool m_visible = true;
    bool m_selected = false;
    int m_selectedRegionId = -1;
    int m_selectedVertexStart = -1;
    int m_selectedVertexCount = 0;
    int m_hemi = -1; // 0=lh, 1=rh
    TissueType m_tissueType = TissueUnknown;

    mutable Eigen::Vector3f m_aabbMin = Eigen::Vector3f::Zero();
    mutable Eigen::Vector3f m_aabbMax = Eigen::Vector3f::Zero();
    mutable bool m_bAABBDirty = true;

    // Bounding volume hierarchy over the triangles, built on the first pick after a geometry change
    struct Bvh;
    const Bvh& bvh() const;
    mutable std::shared_ptr<const Bvh> m_bvh;
};

} // namespace mne::viz

#endif // VIZ_BRAINSURFACE_H
