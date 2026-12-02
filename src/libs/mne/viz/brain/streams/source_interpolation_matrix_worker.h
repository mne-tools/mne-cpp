//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_interpolation_matrix_worker.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Background worker that builds the sparse source-to-vertex interpolation matrix for one hemisphere.
 *
 * Encapsulates the heavy-weight @ref mne::viz::GeometryInfo::scdc "GeometryInfo::scdc" (geodesic
 * distance Dijkstra) and @ref mne::viz::MeshInterpolation::createInterpolationMat "MeshInterpolation::createInterpolationMat"
 * (distance-based sparse weight build) calls. It supports two
 * @ref mne::viz::SourceInterpolationMatrixWorker::VisualizationType "VisualizationType" modes: @c InterpolationBased uses the
 * smooth distance kernel, @c AnnotationBased uses a per-parcel
 * uniform colouring derived from the FreeSurfer annotation so the
 * cortex lights up parcel-by-parcel.
 *
 * When recomputation finishes the new matrix is emitted to the
 * data worker via a queued connection so no main-thread stall is
 * visible to the user.
 */

#ifndef VIZ_SOURCE_INTERPOLATION_MATRIX_WORKER_H
#define VIZ_SOURCE_INTERPOLATION_MATRIX_WORKER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include <mne/fs/label.h> // complete: the exported class's implicit destructor destroys the label vectors

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * SourceInterpolationMatrixWorker computes sparse source-to-vertex interpolation
 * matrices in a background thread.
 *
 * This worker encapsulates the expensive GeometryInfo::scdc() (geodesic distance
 * computation) and MeshInterpolation::createInterpolationMat() calls that were
 * previously performed either in STCLoadingWorker (at load time only) or not
 * recomputed at all when parameters changed at runtime.
 *
 * The worker for each hemisphere stores:
 *   - FreeSurferSurface vertex positions and neighbor topology
 *   - Source vertex indices (from the STC file)
 *   - Cancel distance and interpolation function
 *
 * When any parameter changes, computeInterpolationMatrix() can be called
 * (typically via a queued connection) to recompute the sparse interpolation
 * matrix on the worker thread. When done, the result is emitted via
 * newInterpolationMatrixAvailable().
 *
 * @brief Background worker for computing source interpolation matrices.
 */
class VIZSHARED_EXPORT SourceInterpolationMatrixWorker
{
public:
    //=========================================================================================================
    /**
     * Visualization type enum — selects which matrix the worker emits.
     */
    enum VisualizationType
    {
        InterpolationBased = 0, /**< Smooth distance-based interpolation (default). */
        AnnotationBased = 1     /**< Per-parcellation uniform coloring from annotation. */
    };

    //=========================================================================================================
    /**
     * Constructor.
     *
     */
    SourceInterpolationMatrixWorker();

    //=========================================================================================================
    /**
     * Set the interpolation function used for weight computation.
     *
     * Available functions: "linear", "gaussian", "square", "cubic" (default).
     *
     * @param[in] sInterpolationFunction    Function name.
     */
    void setInterpolationFunction(const std::string& sInterpolationFunction);

    //=========================================================================================================
    /**
     * Set the cancel distance used in SCDC distance calculations.
     * Distances larger than this are ignored (coefficients set to zero).
     *
     * @param[in] dCancelDist    Cancel distance in meters (default: 0.05).
     */
    void setCancelDistance(double dCancelDist);

    //=========================================================================================================
    /**
     * Set the surface and source geometry for the left hemisphere.
     *
     * @param[in] matVertices          Vertex positions (nVerts x 3).
     * @param[in] vecNeighborVertices  Per-vertex neighbor index lists.
     * @param[in] vecSourceVertices    Source vertex indices into the surface.
     */
    void setInterpolationInfoLeft(const Eigen::MatrixX3f& matVertices,
                                  const std::vector<Eigen::VectorXi>& vecNeighborVertices,
                                  const Eigen::VectorXi& vecSourceVertices);
    //=========================================================================================================
    /**
     * Set the surface and source geometry for the right hemisphere.
     *
     * @param[in] matVertices          Vertex positions (nVerts x 3).
     * @param[in] vecNeighborVertices  Per-vertex neighbor index lists.
     * @param[in] vecSourceVertices    Source vertex indices into the surface.
     */
    void setInterpolationInfoRight(const Eigen::MatrixX3f& matVertices,
                                   const std::vector<Eigen::VectorXi>& vecNeighborVertices,
                                   const Eigen::VectorXi& vecSourceVertices);
    //=========================================================================================================
    /**
     * Set the visualization type.
     * When set to AnnotationBased, the worker emits annotation matrices
     * instead of interpolation matrices.
     *
     * @param[in] iVisType    VisualizationType enum value.
     */
    void setVisualizationType(int iVisType);

    //=========================================================================================================
    /**
     * Set annotation info for the left hemisphere.
     * Required for AnnotationBased visualization.
     *
     * @param[in] vecLabelIds   Per-vertex label IDs for the surface.
     * @param[in] lLabels       List of FreeSurfer Labels.
     * @param[in] vecVertNo     Source-space vertex numbers.
     */
    void setAnnotationInfoLeft(const Eigen::VectorXi& vecLabelIds,
                               const std::vector<mne::Label>& lLabels,
                               const Eigen::VectorXi& vecVertNo);

    //=========================================================================================================
    /**
     * Set annotation info for the right hemisphere.
     *
     * @param[in] vecLabelIds   Per-vertex label IDs for the surface.
     * @param[in] lLabels       List of FreeSurfer Labels.
     * @param[in] vecVertNo     Source-space vertex numbers.
     */
    void setAnnotationInfoRight(const Eigen::VectorXi& vecLabelIds,
                                const std::vector<mne::Label>& lLabels,
                                const Eigen::VectorXi& vecVertNo);

public:
    //=========================================================================================================
    /**
     * Compute the interpolation matrices for both hemispheres.
     * This slot performs the heavy SCDC + interpolation matrix computation.
     * It should be called from a worker thread via a queued connection.
     */
    void computeInterpolationMatrix();

public:
    //=========================================================================================================
    /**
     * Set the callback for newInterpolationMatrixLeftAvailable. Called when a new left hemisphere interpolation matrix is available. It runs on the thread that produced the result.
     *
     * @param[in] callback   Receives (interpMat); empty to drop the results.
     */
    void setNewInterpolationMatrixLeftAvailableCallback(std::function<void(std::shared_ptr<Eigen::SparseMatrix<float>>)> callback);

    //=========================================================================================================
    /**
     * Set the callback for newInterpolationMatrixRightAvailable. Called when a new right hemisphere interpolation matrix is available. It runs on the thread that produced the result.
     *
     * @param[in] callback   Receives (interpMat); empty to drop the results.
     */
    void setNewInterpolationMatrixRightAvailableCallback(std::function<void(std::shared_ptr<Eigen::SparseMatrix<float>>)> callback);

private:
    //=========================================================================================================
    /**
     * Resolve the interpolation function pointer from the function name string.
     *
     * @param[in] name    Function name ("linear", "gaussian", "square", "cubic").
     * @return Function pointer for use with MeshInterpolation::createInterpolationMat().
     */
    static double (*resolveInterpolationFunction(const std::string& name))(double);

    //=========================================================================================================
    /**
     * Compute the interpolation matrix for one hemisphere.
     *
     * @param[in] matVertices          Vertex positions.
     * @param[in] vecNeighborVertices  Per-vertex neighbor index lists.
     * @param[in] vecSourceVertices    Source vertex indices.
     * @param[in] dCancelDist          Cancel distance.
     * @param[in] interpFunc           Interpolation kernel function.
     * @return Shared pointer to the computed sparse interpolation matrix.
     */
    static std::shared_ptr<Eigen::SparseMatrix<float>> computeHemi(
        const Eigen::MatrixX3f& matVertices,
        const std::vector<Eigen::VectorXi>& vecNeighborVertices,
        Eigen::VectorXi vecSourceVertices,
        double dCancelDist,
        double (*interpFunc)(double));

    //=========================================================================================================
    /**
     * Compute annotation operator for one hemisphere.
     * Builds a sparse matrix where each label's vertices share the average
     * of sources falling within that label.
     *
     * @param[in] lLabels       FreeSurfer labels.
     * @param[in] mapLabelIdSrc Map from source vertex number to label ID.
     * @param[in] vertNos       List of source vertex numbers.
     * @param[in] nVertices     Number of surface vertices (rows of the result).
     * @return FreeSurferAnnotation matrix (nVertices x nSources).
     */
    static std::shared_ptr<Eigen::SparseMatrix<float>> computeAnnotationOperator(
        const std::vector<mne::Label>& lLabels,
        const std::map<std::int32_t, std::int32_t>& mapLabelIdSrc,
        const std::vector<int>& vertNos,
        int nVertices);

    mutable std::mutex m_mutex; /**< Protects all data members. */

    // LH geometry
    Eigen::MatrixX3f m_matVerticesLh;              /**< LH vertex positions. */
    std::vector<Eigen::VectorXi> m_vecNeighborsLh; /**< LH per-vertex neighbors. */
    Eigen::VectorXi m_vecSourceVerticesLh;         /**< LH source vertex indices. */
    bool m_hasLh = false;                          /**< Whether LH data has been set. */

    // RH geometry
    Eigen::MatrixX3f m_matVerticesRh;              /**< RH vertex positions. */
    std::vector<Eigen::VectorXi> m_vecNeighborsRh; /**< RH per-vertex neighbors. */
    Eigen::VectorXi m_vecSourceVerticesRh;         /**< RH source vertex indices. */
    bool m_hasRh = false;                          /**< Whether RH data has been set. */

    // Interpolation parameters
    double m_dCancelDist = 0.05;                    /**< Cancel distance in meters. */
    std::string m_sInterpolationFunction = "cubic"; /**< Active interpolation function name. */

    // Visualization type
    int m_iVisualizationType = InterpolationBased; /**< Current visualization type. */

    // LH annotation data
    std::vector<mne::Label> m_lLabelsLh;                        /**< LH FreeSurfer labels. */
    std::map<std::int32_t, std::int32_t> m_mapLabelIdSourcesLh; /**< LH source vertex → label ID map. */
    std::vector<int> m_vertNosLh;                               /**< LH source vertex numbers. */
    int m_nAnnotationVerticesLh = 0;                            /**< LH surface vertex count (size of the label-id vector). */
    bool m_bAnnotationLhInit = false;                           /**< Whether LH annotation data is set. */

    // RH annotation data
    std::vector<mne::Label> m_lLabelsRh;                        /**< RH FreeSurfer labels. */
    std::map<std::int32_t, std::int32_t> m_mapLabelIdSourcesRh; /**< RH source vertex → label ID map. */
    std::vector<int> m_vertNosRh;                               /**< RH source vertex numbers. */
    int m_nAnnotationVerticesRh = 0;                            /**< RH surface vertex count (size of the label-id vector). */
    bool m_bAnnotationRhInit = false;                           /**< Whether RH annotation data is set. */

    std::function<void(std::shared_ptr<Eigen::SparseMatrix<float>>)> m_newInterpolationMatrixLeftAvailableCallback;  /**< Receives newInterpolationMatrixLeftAvailable. */
    std::function<void(std::shared_ptr<Eigen::SparseMatrix<float>>)> m_newInterpolationMatrixRightAvailableCallback; /**< Receives newInterpolationMatrixRightAvailable. */
};

} // namespace mne::viz

#endif // VIZ_SOURCE_INTERPOLATION_MATRIX_WORKER_H
