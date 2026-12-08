//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     geometryinfo.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     May 2017
 * @brief    Surface-constrained geodesic distance and sensor-to-mesh projection helpers.
 *
 * GeometryInfo provides the geometric kernels that drive every
 * smooth source / sensor overlay in mne_viz_qt. @ref mne::viz::GeometryInfo::scdc "scdc" runs a
 * multi-source Dijkstra on the surface adjacency graph to compute
 * geodesic (surface-constrained) distances from a set of seed
 * vertices to all vertices on the mesh; the result is used by
 * @ref mne::viz::MeshInterpolation to build a sparse weight matrix that propagates
 * source / sensor values across the cortex without crossing sulci.
 *
 * @ref mne::viz::GeometryInfo::scdcInterpolationMat "scdcInterpolationMat" fuses the Dijkstra pass and the
 * weight-matrix construction so the dense distance table is never
 * materialised &mdash; essential for high-resolution ico-5 source spaces
 * where the dense table would exceed several gigabytes.
 *
 * @ref mne::viz::GeometryInfo::projectSensors "projectSensors" performs Euclidean nearest-vertex projection
 * for MEG / EEG sensors onto the head or helmet mesh; @ref
 * mne::viz::GeometryInfo::filterBadChannels "filterBadChannels" prunes columns of the distance table for
 * channels marked bad in the @ref mne::Info.
 */

#ifndef VIZ_GEOMETRYINFO_H
#define VIZ_GEOMETRYINFO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include <mne/base/error.h>
#include <mne/core/evoked.h>
#include <mne/core/transform.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Sparse>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <memory>
#include <atomic>
#include <functional>
#include <limits>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE
//=============================================================================================================

namespace mne::viz
{

#define FLOAT_INFINITY std::numeric_limits<float>::infinity()

//=============================================================================================================
/**
 * This class allows sensor-to-mesh mapping and calculation of surface constrained distances.
 *
 * @brief This class holds static methods for sensor-to-mesh mapping and surface constrained distance calculation on a mesh
 *
 * @snippet ex_brain_scene/main.cpp geometry_info_usage
 */

class VIZSHARED_EXPORT GeometryInfo
{
public:
    GeometryInfo() = delete;

    //=========================================================================================================
    /**
     * @brief scdc   Calculates surface constrained distances on a mesh.
     *
     * @param[in] matVertices            Vertex positions (nVertices x 3).
     * @param[in] vecNeighborVertices    Adjacency list for each vertex.
     * @param[in, out] vecVertSubset     Source vertex indices; if empty it is filled with all vertex indices.
     * @param[in] dCancelDist            Maximum geodesic distance to explore, in vertex coordinate units.
     * @return Distance table (nVertices x nSubset); entries beyond dCancelDist stay infinite.
     */
    static std::shared_ptr<Eigen::MatrixXd> scdc(const Eigen::MatrixX3f& matVertices,
                                                 const std::vector<Eigen::VectorXi>& vecNeighborVertices,
                                                 Eigen::VectorXi& vecVertSubset,
                                                 double dCancelDist = FLOAT_INFINITY);

    //=========================================================================================================
    /**
     * @brief scdcInterpolationMat   Computes geodesic distances (SCDC) and builds the sparse interpolation
     *        matrix in a single pass, without allocating a dense nVertices x nSources distance table.
     *        Produces identical results to scdc() + MeshInterpolation::createInterpolationMat() but uses
     *        dramatically less memory (sparse representation only stores entries within cancelDist).
     *
     * @param[in] matVertices              Vertex positions (nVertices x 3).
     * @param[in] vecNeighborVertices      Adjacency list for each vertex.
     * @param[in] vecVertSubset            Source vertex indices.
     * @param[in] interpolationFunction    Weight function (e.g. MeshInterpolation::cubic).
     * @param[in] dCancelDist             Maximum geodesic distance for interpolation.
     * @param[in] progressCallback         Optional callback reporting Dijkstra progress (current, total).
     * @param[in] cancelledFlag            Optional pointer to an atomic bool; when set to true the computation aborts early.
     * @return Sparse interpolation matrix (nVertices x nSources), or empty matrix if cancelled.
     */
    static std::shared_ptr<Eigen::SparseMatrix<float>> scdcInterpolationMat(
        const Eigen::MatrixX3f& matVertices,
        const std::vector<Eigen::VectorXi>& vecNeighborVertices,
        const Eigen::VectorXi& vecVertSubset,
        double (*interpolationFunction)(double),
        double dCancelDist,
        std::function<void(int, int)> progressCallback = nullptr,
        const std::atomic<bool>* cancelledFlag = nullptr);

    //=========================================================================================================
    /**
     * @brief projectSensors   Calculates the nearest neighbor vertex to each sensor.
     *
     * @param[in] matVertices          Vertex positions (nVertices x 3).
     * @param[in] matSensorPositions   Sensor positions (nSensors x 3) in the same coordinate frame.
     * @return Index of the nearest mesh vertex for each sensor.
     */
    static Eigen::VectorXi projectSensors(const Eigen::MatrixX3f& matVertices,
                                          const Eigen::MatrixX3f& matSensorPositions);

    //=========================================================================================================
    /**
     * The positions of channels in MRI coordinates, where the head and brain surfaces of the subject are: the
     * coil centres of MEG channels (device coordinates) through info.dev_head_t and @p headMri, EEG electrodes
     * (head coordinates) through @p headMri.
     *
     * @param[in] info       Measurement info of the channels.
     * @param[in] channels   Indices of the channels in info.chs.
     * @param[in] headMri    The head to MRI transform (an MRI to head transform is inverted).
     *
     * @return One row per channel, in m; ErrorCode::InvalidArgument for a channel index out of range, a channel that
     *         is neither MEG nor EEG, a transform that is not between head and MRI, or MEG channels without a device
     *         to head transform.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static mne::Expected<Eigen::MatrixX3f> channelPositionsInMri(const mne::Info& info, const std::vector<int>& channels, const mne::Transform& headMri);

    //=========================================================================================================
    /**
     * @brief filterBadChannels   Filters bad channels from distance table.
     *
     * @param[in, out] matDistanceTable   Distance table whose bad-channel columns are set to infinity.
     * @param[in] fiffInfo                Measurement info providing channel list and bad channel names.
     * @param[in] iSensorType             FIFF channel kind selecting the sensors that form the table columns.
     * @return Column indices of the bad channels that were found.
     */
    static Eigen::VectorXi filterBadChannels(const std::shared_ptr<Eigen::MatrixXd>& matDistanceTable,
                                             const mne::Info& fiffInfo,
                                             std::int32_t iSensorType);

protected:
    static inline double squared(double dBase);

    static Eigen::VectorXi nearestNeighbor(const Eigen::MatrixX3f& matVertices,
                                           const Eigen::MatrixX3f& matSensorPositions,
                                           std::int32_t iBegin,
                                           std::int32_t iEnd);

    static void iterativeDijkstra(const std::shared_ptr<Eigen::MatrixXd>& matOutputDistMatrix,
                                  const Eigen::MatrixX3f& matVertices,
                                  const std::vector<Eigen::VectorXi>& vecNeighborVertices,
                                  const Eigen::VectorXi& vecVertSubset,
                                  std::int32_t iBegin,
                                  std::int32_t iEnd,
                                  double dCancelDistance);
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

double GeometryInfo::squared(double dBase)
{
    return dBase * dBase;
}

} // namespace mne::viz

#endif // VIZ_GEOMETRYINFO_H
