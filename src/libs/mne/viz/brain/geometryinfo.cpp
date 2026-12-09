//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     geometryinfo.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     May 2017
 * @brief    Multi-source Dijkstra (SCDC), sensor-to-mesh projection and sparse-matrix fusion implementations.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "geometryinfo.h"
#include <mne/base/placement_issue.h>

#include <mne/base/log.h>
#include <mne/base/thread_pool.h>
#include <mne/core/info.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <queue>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace Eigen;
using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::shared_ptr<MatrixXd> GeometryInfo::scdc(const MatrixX3f& matVertices,
                                             const std::vector<VectorXi>& vecNeighborVertices,
                                             VectorXi& vecVertSubset,
                                             double dCancelDist)
{
    // create matrix and check for empty subset:
    std::int32_t iCols = static_cast<std::int32_t>(vecVertSubset.size());
    if (vecVertSubset.size() == 0) {
        mne::Log::warning("SCDC received empty subset, calculating full distance table, make sure you have enough memory !");
        vecVertSubset = VectorXi::LinSpaced(matVertices.rows(), 0, static_cast<int>(matVertices.rows()) - 1);
        iCols = static_cast<std::int32_t>(matVertices.rows());
    }

    std::shared_ptr<MatrixXd> returnMat = std::make_shared<MatrixXd>(matVertices.rows(), iCols);

    // distribute calculation on cores
    int iCores = static_cast<int>(std::thread::hardware_concurrency());
    if (iCores <= 0) {
        iCores = 2;
    }
#ifdef __EMSCRIPTEN__
    // Cap parallel threads to avoid exhausting the Emscripten pthread pool.
    iCores = std::min(iCores, 2);
#endif

    std::int32_t iSubArraySize = static_cast<int>(static_cast<double>(vecVertSubset.size()) / static_cast<double>(iCores));
    ThreadPool::global().parallel_for(0, static_cast<std::size_t>(iCores), [&](std::size_t i) {
        const std::int32_t iBegin = static_cast<std::int32_t>(i) * iSubArraySize;
        const std::int32_t iEnd = (static_cast<int>(i) == iCores - 1) ? static_cast<std::int32_t>(vecVertSubset.size())
                                                                      : iBegin + iSubArraySize;
        iterativeDijkstra(returnMat, matVertices, vecNeighborVertices, vecVertSubset, iBegin, iEnd, dCancelDist);
    });

    return returnMat;
}

//=============================================================================================================

std::shared_ptr<SparseMatrix<float>> GeometryInfo::scdcInterpolationMat(
    const MatrixX3f& matVertices,
    const std::vector<VectorXi>& vecNeighborVertices,
    const VectorXi& vecVertSubset,
    double (*interpolationFunction)(double),
    double dCancelDist,
    std::function<void(int, int)> progressCallback,
    const std::atomic<bool>* cancelledFlag)
{
    const std::int32_t nVerts = static_cast<std::int32_t>(matVertices.rows());
    const std::int32_t nSources = static_cast<std::int32_t>(vecVertSubset.size());
    // Only vertices with both a position and a neighbour list take part; source vertices outside the mesh (e.g. the
    // label ids a clustered source space stores as its vertno) get an empty column instead of indexing out of bounds
    const std::int32_t nMeshVerts = std::min(nVerts, static_cast<std::int32_t>(vecNeighborVertices.size()));
    const auto isMeshVertex = [nMeshVerts](std::int32_t v) {
        return v >= 0 && v < nMeshVerts;
    };

    // Build a set of source vertex indices for O(1) lookup
    // (vertices that ARE source vertices get weight=1 on themselves)
    std::unordered_map<std::int32_t, std::int32_t> vertexToSourceIdx;
    std::int32_t nOutside = 0;
    for (std::int32_t s = 0; s < nSources; ++s) {
        if (isMeshVertex(vecVertSubset[s])) {
            vertexToSourceIdx.insert_or_assign(vecVertSubset[s], s);
        } else {
            ++nOutside;
        }
    }
    if (nOutside > 0) {
        mne::Log::warning("{} GeometryInfo::scdcInterpolationMat - {} of {} source vertices are not on the mesh of {} vertices and stay empty.", mne::placement_issue_tag(mne::PlacementIssue::SourceOffMesh),
                          nOutside, nSources, nMeshVerts);
    }

    // For each source vertex, run Dijkstra from that source.
    // Collect distances to all reachable mesh vertices within cancelDist, source by source, since each Dijkstra
    // only touches a small neighbourhood.

    // Each worker writes the columns of its range of sources: the rows of each column in order, their weights before
    // the normalisation (a source vertex's own source marked by -1, as it keeps the weight 1) and the length of each
    // column. 8 bytes per weight, which are copied into the matrix block by block: the matrix of a full cortex at a
    // cancel distance of a few centimetres holds tens of millions of weights, and a second copy of all of them, as
    // triplets or per-vertex lists, doubled the peak memory
    // The weights are kept in chunks of a fixed size, so that no growing vector holds two copies while it moves
    struct WeightChunk
    {
        std::vector<std::int32_t> rows; /**< Vertex of each weight, column by column. */
        std::vector<float> weights;     /**< 1 / interpolation function of the distance; -1 for a source on itself. */
    };
    struct SourceBlock
    {
        std::vector<WeightChunk> chunks;   /**< The weights of the range of sources, in order. */
        std::vector<std::int32_t> lengths; /**< Number of weights of each source of the range. */

        void push(std::int32_t row, float weight)
        {
            constexpr std::size_t kChunk = std::size_t{1} << 20;
            if (chunks.empty() || chunks.back().rows.size() == kChunk) {
                chunks.emplace_back();
                chunks.back().rows.reserve(kChunk);
                chunks.back().weights.reserve(kChunk);
            }
            chunks.back().rows.push_back(row);
            chunks.back().weights.push_back(weight);
        }
    };

    // Parallelize the per-source Dijkstra loop. Sources are independent;
    // each worker keeps its own thread-local Dijkstra scratch buffers and
    // emits a flat list of (vertex, source, dist) triples. A final
    // single-threaded merge pass groups them per mesh vertex. This recovers
    // the multi-core scaling that the legacy scdc() path used to provide.
    int iCores = static_cast<int>(std::thread::hardware_concurrency());
    if (iCores <= 0) {
        iCores = 2;
    }
#ifdef __EMSCRIPTEN__
    iCores = std::min(iCores, 2);
#endif
    iCores = std::min(iCores, std::max(1, static_cast<int>(nSources)));

    std::atomic<bool> internalCancel(false);
    const std::atomic<bool>* cancelView = cancelledFlag ? cancelledFlag : &internalCancel;

    std::atomic<std::int32_t> progressCounter(0);

    std::vector<SourceBlock> blocks(static_cast<std::size_t>(iCores));

    const auto reportProgress = [&progressCallback, &progressCounter, nSources]() {
        if (progressCallback) {
            const std::int32_t done = progressCounter.fetch_add(1, std::memory_order_relaxed) + 1;
            if ((done % 100) == 0) {
                progressCallback(done, nSources);
            }
        }
    };

    auto worker = [&](int threadIdx, std::int32_t sBegin, std::int32_t sEnd) {
        SourceBlock& out = blocks[static_cast<std::size_t>(threadIdx)];
        out.lengths.reserve(static_cast<std::size_t>(sEnd - sBegin));

        // Thread-local Dijkstra scratch.
        std::vector<float> vecMinDists(static_cast<std::size_t>(nMeshVerts), FLOAT_INFINITY);
        // Track which entries we touched so we only have to reset those
        // between sources (avoids O(nVerts) fill() per source).
        std::vector<std::int32_t> touched;
        touched.reserve(1024);

        // Lazy-deletion priority queue: push (dist, vertex); skip stale entries
        // when popping. ~3-5x faster than std::set for Dijkstra.
        using QueueEntry = std::pair<float, std::int32_t>;
        std::priority_queue<QueueEntry, std::vector<QueueEntry>, std::greater<QueueEntry>> vertexQ;

        const float fCancelDist = static_cast<float>(dCancelDist);

        for (std::int32_t s = sBegin; s < sEnd; ++s) {
            // Cooperative cancellation; only check every 16 sources to keep
            // the atomic load out of the hot inner loop.
            if (((s - sBegin) & 0xF) == 0 && cancelView->load(std::memory_order_relaxed)) {
                return;
            }

            const std::int32_t iRoot = vecVertSubset[s];

            // Reset only previously-touched slots.
            for (std::int32_t idx : touched)
                vecMinDists[idx] = FLOAT_INFINITY;
            touched.clear();
            while (!vertexQ.empty())
                vertexQ.pop();

            if (!isMeshVertex(iRoot)) {
                out.lengths.push_back(0);
                reportProgress();
                continue;
            }

            vecMinDists[iRoot] = 0.0f;
            touched.push_back(iRoot);
            vertexQ.emplace(0.0f, iRoot);

            while (!vertexQ.empty()) {
                const float fDist = vertexQ.top().first;
                const std::int32_t u = vertexQ.top().second;
                vertexQ.pop();

                // Stale entry from lazy deletion?
                if (fDist > vecMinDists[u])
                    continue;
                if (fDist > fCancelDist)
                    continue;

                const VectorXi& vecNeighbours = vecNeighborVertices[u];
                const float ux = matVertices(u, 0);
                const float uy = matVertices(u, 1);
                const float uz = matVertices(u, 2);

                for (Eigen::Index ne = 0; ne < vecNeighbours.size(); ++ne) {
                    const std::int32_t v = vecNeighbours[ne];
                    if (!isMeshVertex(v))
                        continue;
                    const float dx = ux - matVertices(v, 0);
                    const float dy = uy - matVertices(v, 1);
                    const float dz = uz - matVertices(v, 2);
                    const float fDistWithU = fDist + std::sqrt(dx * dx + dy * dy + dz * dz);

                    if (fDistWithU < vecMinDists[v]) {
                        if (vecMinDists[v] == FLOAT_INFINITY)
                            touched.push_back(v);
                        vecMinDists[v] = fDistWithU;
                        if (fDistWithU <= fCancelDist)
                            vertexQ.emplace(fDistWithU, v);
                    }
                }
            }

            // The column of this source: the reachable vertices in order; a source vertex only in its own column
            std::ranges::sort(touched);
            std::int32_t length = 0;
            for (std::int32_t idx : touched) {
                const float d = vecMinDists[idx];
                if (d >= fCancelDist) {
                    continue;
                }
                const auto found = vertexToSourceIdx.find(idx);
                if (found == vertexToSourceIdx.end()) {
                    out.push(idx, std::fabs(1.0f / static_cast<float>(interpolationFunction(d))));
                    ++length;
                } else if (found->second == s) {
                    out.push(idx, -1.0f);
                    ++length;
                }
            }
            out.lengths.push_back(length);

            reportProgress();
        }
    };

    if (iCores <= 1) {
        worker(0, 0, nSources);
    } else {
        const std::int32_t chunk = nSources / iCores;
        ThreadPool::global().parallel_for(0, static_cast<std::size_t>(iCores), [&](std::size_t i) {
            const int t = static_cast<int>(i);
            const std::int32_t sBegin = t * chunk;
            const std::int32_t sEnd = (t == iCores - 1) ? nSources : (sBegin + chunk);
            worker(t, sBegin, sEnd);
        });
    }

    if (cancelView->load(std::memory_order_relaxed))
        return std::shared_ptr<SparseMatrix<float>>();

    // The weights of a vertex are normalised by their sum; a source vertex keeps its own source with weight 1
    std::vector<float> weightSums(static_cast<std::size_t>(nVerts), 0.0f);
    std::size_t entries = 0;
    for (const SourceBlock& block : blocks) {
        for (const WeightChunk& chunk : block.chunks) {
            for (std::size_t k = 0; k < chunk.rows.size(); ++k) {
                if (chunk.weights[k] >= 0.0f) {
                    weightSums[static_cast<std::size_t>(chunk.rows[k])] += chunk.weights[k];
                }
            }
            entries += chunk.rows.size();
        }
    }

    // The matrix, compressed, filled column by column from the blocks in the order of the sources; each block is
    // released once copied
    auto interpMat = std::make_shared<SparseMatrix<float>>(nVerts, nSources);
    interpMat->resizeNonZeros(static_cast<Eigen::Index>(entries));
    int* outer = interpMat->outerIndexPtr();
    int* inner = interpMat->innerIndexPtr();
    float* values = interpMat->valuePtr();
    outer[0] = 0;
    std::int32_t column = 0;
    std::size_t at = 0;
    for (SourceBlock& block : blocks) {
        for (const std::int32_t length : block.lengths) {
            outer[column + 1] = outer[column] + length;
            ++column;
        }
        for (WeightChunk& chunk : block.chunks) {
            for (std::size_t k = 0; k < chunk.rows.size(); ++k, ++at) {
                const std::int32_t row = chunk.rows[k];
                inner[at] = row;
                values[at] = chunk.weights[k] < 0.0f ? 1.0f : chunk.weights[k] / weightSums[static_cast<std::size_t>(row)];
            }
            std::vector<std::int32_t>().swap(chunk.rows);
            std::vector<float>().swap(chunk.weights);
        }
        std::vector<std::int32_t>().swap(block.lengths);
    }
    for (; column < nSources; ++column) {
        outer[column + 1] = outer[column];
    }

    return interpMat;
}

//=============================================================================================================

VectorXi GeometryInfo::projectSensors(const MatrixX3f& matVertices,
                                      const MatrixX3f& matSensorPositions)
{
    const std::int32_t iNumSensors = static_cast<std::int32_t>(matSensorPositions.rows());

    std::int32_t iCores = static_cast<int>(std::thread::hardware_concurrency());
    if (iCores <= 0) {
        iCores = 2;
    }
#ifdef __EMSCRIPTEN__
    iCores = std::min(iCores, 2);
#endif

    const std::int32_t iSubArraySize = static_cast<int>(static_cast<double>(iNumSensors) / static_cast<double>(iCores));

    if (iSubArraySize <= 1) {
        return nearestNeighbor(matVertices, matSensorPositions, 0, iNumSensors);
    }

    std::vector<VectorXi> vecPartials(static_cast<std::size_t>(iCores));
    ThreadPool::global().parallel_for(0, vecPartials.size(), [&](std::size_t i) {
        const std::int32_t iBeginOffset = static_cast<std::int32_t>(i) * iSubArraySize;
        const std::int32_t iEndOffset = (static_cast<std::int32_t>(i) == iCores - 1) ? iNumSensors : iBeginOffset + iSubArraySize;
        vecPartials[i] = nearestNeighbor(matVertices, matSensorPositions, iBeginOffset, iEndOffset);
    });

    // concatenate partial results
    VectorXi vecOutputArray(iNumSensors);
    std::int32_t iOffset = 0;
    for (const VectorXi& partial : vecPartials) {
        vecOutputArray.segment(iOffset, partial.size()) = partial;
        iOffset += static_cast<std::int32_t>(partial.size());
    }

    return vecOutputArray;
}

//=============================================================================================================

VectorXi GeometryInfo::nearestNeighbor(const MatrixX3f& matVertices,
                                       const MatrixX3f& matSensorPositions,
                                       std::int32_t iBegin,
                                       std::int32_t iEnd)
{
    VectorXi vecMappedSensors(iEnd - iBegin);

    for (std::int32_t s = iBegin; s < iEnd; ++s) {
        std::int32_t iChampionId = 0;
        double iChampDist = std::numeric_limits<double>::max();
        for (std::int32_t i = 0; i < matVertices.rows(); ++i) {
            double dDist = sqrt(squared(matVertices(i, 0) - matSensorPositions(s, 0)) + squared(matVertices(i, 1) - matSensorPositions(s, 1)) + squared(matVertices(i, 2) - matSensorPositions(s, 2)));
            if (dDist < iChampDist) {
                iChampionId = i;
                iChampDist = dDist;
            }
        }
        vecMappedSensors[s - iBegin] = iChampionId;
    }

    return vecMappedSensors;
}

//=============================================================================================================

void GeometryInfo::iterativeDijkstra(const std::shared_ptr<MatrixXd>& matOutputDistMatrix,
                                     const MatrixX3f& matVertices,
                                     const std::vector<VectorXi>& vecNeighborVertices,
                                     const VectorXi& vecVertSubset,
                                     std::int32_t iBegin,
                                     std::int32_t iEnd,
                                     double dCancelDistance)
{
    const std::vector<VectorXi>& vecAdjacency = vecNeighborVertices;
    std::int32_t n = static_cast<std::int32_t>(vecAdjacency.size());
    const std::int32_t nMesh = std::min(n, static_cast<std::int32_t>(matVertices.rows()));
    std::vector<double> vecMinDists(n);
    std::set<std::pair<double, std::int32_t>> vertexQ;
    const double INF = FLOAT_INFINITY;

    for (std::int32_t i = iBegin; i < iEnd; ++i) {
        if ((i - iBegin) > 0 && (i - iBegin) % 100 == 0) {
            mne::Log::debug("GeometryInfo::iterativeDijkstra progress: {}/{} (Thread range: {}-{})", i - iBegin, iEnd - iBegin, iBegin, iEnd);
        }

        std::int32_t iRoot = vecVertSubset[i];
        vertexQ.clear();
        std::ranges::fill(vecMinDists, INF);
        // A source vertex outside the mesh keeps an infinite distance column
        if (iRoot < 0 || iRoot >= nMesh) {
            matOutputDistMatrix->col(i).setConstant(INF);
            continue;
        }
        vecMinDists[iRoot] = 0.0;
        vertexQ.insert(std::make_pair(vecMinDists[iRoot], iRoot));

        while (vertexQ.empty() == false) {
            const double dDist = vertexQ.begin()->first;
            const std::int32_t u = vertexQ.begin()->second;
            vertexQ.erase(vertexQ.begin());

            if (dDist <= dCancelDistance) {
                const VectorXi& vecNeighbours = vecAdjacency[u];

                for (Eigen::Index ne = 0; ne < vecNeighbours.size(); ++ne) {
                    std::int32_t v = vecNeighbours[ne];
                    if (v < 0 || v >= nMesh)
                        continue;

                    const double dDistX = matVertices(u, 0) - matVertices(v, 0);
                    const double dDistY = matVertices(u, 1) - matVertices(v, 1);
                    const double dDistZ = matVertices(u, 2) - matVertices(v, 2);
                    const double dDistWithU = dDist + sqrt(dDistX * dDistX + dDistY * dDistY + dDistZ * dDistZ);

                    if (dDistWithU < vecMinDists[v]) {
                        vertexQ.erase(std::make_pair(vecMinDists[v], v));
                        vecMinDists[v] = dDistWithU;
                        vertexQ.insert(std::make_pair(vecMinDists[v], v));
                    }
                }
            }
        }

        for (std::int32_t m = 0; m < static_cast<std::int32_t>(matOutputDistMatrix->rows()); ++m) {
            matOutputDistMatrix->coeffRef(m, i) = m < nMesh ? vecMinDists[m] : INF;
        }
    }
}

//=============================================================================================================

mne::Expected<Eigen::MatrixX3f> GeometryInfo::channelPositionsInMri(const mne::Info& info, const std::vector<int>& channels, const mne::Transform& headMri)
{
    mne::Transform toMri = headMri;
    if (headMri.from == FIFFV_COORD_MRI && headMri.to == FIFFV_COORD_HEAD) {
        toMri = headMri.inverted();
    } else if (headMri.from != FIFFV_COORD_HEAD || headMri.to != FIFFV_COORD_MRI) {
        return mne::fail(mne::ErrorCode::InvalidArgument, "a transform from frame {} to {} instead of from head to MRI coordinates", headMri.from, headMri.to);
    }
    const bool deviceToHead = info.dev_head_t.from == FIFFV_COORD_DEVICE && info.dev_head_t.to == FIFFV_COORD_HEAD;
    // The MEG and the EEG channels each in one product, as their positions are moved as a matrix elsewhere
    std::array<std::vector<Eigen::Index>, 2> rows;
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const int channel = channels[i];
        if (channel < 0 || channel >= std::ssize(info.chs)) {
            return mne::fail(mne::ErrorCode::InvalidArgument, "channel {} of a measurement with {} channels", channel, info.chs.size());
        }
        const mne::ChannelInfo& ch = info.chs[static_cast<std::size_t>(channel)];
        if (ch.kind == FIFFV_MEG_CH && !deviceToHead) {
            return mne::fail(mne::ErrorCode::InvalidArgument, "the MEG channel {} has no device to head transform", ch.ch_name);
        }
        if (ch.kind != FIFFV_MEG_CH && ch.kind != FIFFV_EEG_CH) {
            return mne::fail(mne::ErrorCode::InvalidArgument, "the channel {} is neither MEG nor EEG", ch.ch_name);
        }
        rows[ch.kind == FIFFV_MEG_CH ? 0U : 1U].push_back(static_cast<Eigen::Index>(i));
    }
    const std::array<Eigen::Matrix4f, 2> transforms{Eigen::Matrix4f(toMri.trans * info.dev_head_t.trans), toMri.trans};
    Eigen::MatrixX3f positions(std::ssize(channels), 3);
    for (std::size_t kind = 0; kind < rows.size(); ++kind) {
        Eigen::MatrixX3f group(std::ssize(rows[kind]), 3);
        for (Eigen::Index k = 0; k < group.rows(); ++k) {
            group.row(k) = info.chs[static_cast<std::size_t>(channels[static_cast<std::size_t>(rows[kind][static_cast<std::size_t>(k)])])].chpos.r0.transpose();
        }
        group = ((group.rowwise().homogeneous() * transforms[kind].transpose()).leftCols<3>()).eval();
        for (Eigen::Index k = 0; k < group.rows(); ++k) {
            positions.row(rows[kind][static_cast<std::size_t>(k)]) = group.row(k);
        }
    }
    return positions;
}

//=============================================================================================================

VectorXi GeometryInfo::filterBadChannels(const std::shared_ptr<Eigen::MatrixXd>& matDistanceTable,
                                         const mne::Info& fiffInfo,
                                         std::int32_t iSensorType)
{
    std::vector<int> vecBadColumns;
    std::vector<const ChannelInfo*> vecSensors;
    for (const ChannelInfo& s : fiffInfo.chs) {
        if (s.kind == iSensorType && (s.unit == FIFF_UNIT_T || s.unit == FIFF_UNIT_V)) {
            vecSensors.push_back(&s);
        }
    }

    for (const std::string& b : fiffInfo.bads) {
        for (int col = 0; col < static_cast<int>(vecSensors.size()); ++col) {
            if (vecSensors[col]->ch_name == b) {
                vecBadColumns.push_back(col);
                for (int row = 0; row < matDistanceTable->rows(); ++row) {
                    matDistanceTable->coeffRef(row, col) = FLOAT_INFINITY;
                }
                break;
            }
        }
    }

    return Eigen::Map<VectorXi>(vecBadColumns.data(), static_cast<Eigen::Index>(vecBadColumns.size()));
}
