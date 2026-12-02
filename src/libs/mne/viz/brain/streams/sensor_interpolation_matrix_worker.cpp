//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sensor_interpolation_matrix_worker.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Off-thread dense MEG / EEG field-mapping matrix recomputation triggered by configuration changes.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sensor_interpolation_matrix_worker.h"

#include <mne/base/log.h>

#include <mne/viz/brain/sensorfieldmapper.h>
#include <mne/base/string_utils.h>
#include <mne/fwd/field_map.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/transform.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/fs/freesurfer_surface.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <utility>
#include <algorithm>
#include <cmath>
#include <vector>

using namespace mne;
using namespace mne::viz;
using namespace mne::viz;

//=============================================================================================================
// ANONYMOUS HELPERS
//=============================================================================================================

namespace
{

/**
 * Apply a coordinate transform to a 3-D point using mne::Transform.
 */
Eigen::Vector3f applyTransform(const Eigen::Vector3f& point,
                               const mne::Transform& trans)
{
    if (trans.empty())
        return point;
    float r[3] = {point.x(), point.y(), point.z()};
    mne::Transform::apply_trans(r, trans, FIFFV_MOVE);
    return Eigen::Vector3f(r[0], r[1], r[2]);
}

} // anonymous namespace

//=============================================================================================================
// MEMBER METHODS
//=============================================================================================================

SensorInterpolationMatrixWorker::SensorInterpolationMatrixWorker()
{
}

//=============================================================================================================

void SensorInterpolationMatrixWorker::setEvoked(const Evoked& evoked)
{
    std::scoped_lock locker(m_mutex);
    m_evoked = evoked;
    m_hasEvoked = (evoked.data.rows() > 0 && evoked.data.cols() > 0);
}

//=============================================================================================================

void SensorInterpolationMatrixWorker::setTransform(const mne::Transform& trans,
                                                   bool applySensorTrans)
{
    std::scoped_lock locker(m_mutex);
    m_headToMriTrans = trans;
    m_applySensorTrans = applySensorTrans;
}

//=============================================================================================================

void SensorInterpolationMatrixWorker::setMegFieldMapOnHead(bool onHead)
{
    std::scoped_lock locker(m_mutex);
    m_megOnHead = onHead;
}

//=============================================================================================================

void SensorInterpolationMatrixWorker::setMegSurface(const std::string& surfaceKey,
                                                    const Eigen::MatrixX3f& vertices,
                                                    const Eigen::MatrixX3f& normals,
                                                    const Eigen::MatrixX3i& triangles)
{
    std::scoped_lock locker(m_mutex);
    m_megSurfaceKey = surfaceKey;
    m_megVertices = vertices;
    m_megNormals = normals;
    m_megTriangles = triangles;
    m_hasMegSurface = (vertices.rows() > 0);
}

//=============================================================================================================

void SensorInterpolationMatrixWorker::setEegSurface(const std::string& surfaceKey,
                                                    const Eigen::MatrixX3f& vertices)
{
    std::scoped_lock locker(m_mutex);
    m_eegSurfaceKey = surfaceKey;
    m_eegVertices = vertices;
    m_hasEegSurface = (vertices.rows() > 0);
}

//=============================================================================================================

void SensorInterpolationMatrixWorker::setBadChannels(const std::vector<std::string>& bads)
{
    std::scoped_lock locker(m_mutex);
    m_bads = bads;
}

//=============================================================================================================

void SensorInterpolationMatrixWorker::computeMapping()
{
    // ── Snapshot parameters under lock ─────────────────────────────────
    Evoked evoked;
    mne::Transform headToMriTrans;
    bool applySensorTrans;
    bool megOnHead;
    std::string megSurfaceKey, eegSurfaceKey;
    Eigen::MatrixX3f megVerts, megNorms, eegVerts;
    Eigen::MatrixX3i megTris;
    bool hasMegSurface, hasEegSurface, hasEvoked;
    std::vector<std::string> bads;

    {
        std::scoped_lock locker(m_mutex);
        evoked = m_evoked;
        hasEvoked = m_hasEvoked;
        headToMriTrans = m_headToMriTrans;
        applySensorTrans = m_applySensorTrans;
        megOnHead = m_megOnHead;
        megSurfaceKey = m_megSurfaceKey;
        eegSurfaceKey = m_eegSurfaceKey;
        megVerts = m_megVertices;
        megNorms = m_megNormals;
        megTris = m_megTriangles;
        hasMegSurface = m_hasMegSurface;
        eegVerts = m_eegVertices;
        hasEegSurface = m_hasEegSurface;
        bads = m_bads;
    }

    if (!hasEvoked) {
        mne::Log::debug("SensorInterpolationMatrixWorker: No evoked data set, skipping.");
        return;
    }

    mne::Log::debug("SensorInterpolationMatrixWorker: Computing mapping matrices...");

    // ── Classify channels ──────────────────────────────────────────────
    std::vector<ChannelInfo> megChs, eegChs;
    std::vector<int> megPick, eegPick;

    for (int k = 0; k < std::ssize(evoked.info.chs); ++k) {
        const auto& ch = evoked.info.chs[k];
        if (std::ranges::contains(bads, ch.ch_name) || std::ranges::contains(evoked.info.bads, ch.ch_name))
            continue;

        if (ch.kind == FIFFV_MEG_CH) {
            megPick.push_back(k);
            megChs.push_back(ch);
        } else if (ch.kind == FIFFV_EEG_CH) {
            eegPick.push_back(k);
            eegChs.push_back(ch);
        }
    }

    // ── Constants (matching MNE-Python) ────────────────────────────────
    constexpr float kIntrad = 0.06f;
    constexpr float kMegMiss = 1e-4f;
    constexpr float kEegMiss = 1e-3f;
    // origin="auto" of MNE-Python's make_field_map, as in SensorFieldMapper::buildMapping()
    const Eigen::Vector3f fittedOrigin = SensorFieldMapper::fitSphereOrigin(evoked.info);

    mne::Transform headMri = (applySensorTrans && !headToMriTrans.empty())
        ? headToMriTrans
        : mne::Transform();
    mne::Transform devHead = (!evoked.info.dev_head_t.empty() &&
                              evoked.info.dev_head_t.from == FIFFV_COORD_DEVICE &&
                              evoked.info.dev_head_t.to == FIFFV_COORD_HEAD)
        ? evoked.info.dev_head_t
        : mne::Transform();

    // ── MEG mapping ────────────────────────────────────────────────────
    if (hasMegSurface && !megChs.empty()) {
        Eigen::MatrixX3f norms = megNorms;

        // Recompute normals if missing
        if (norms.rows() != megVerts.rows()) {
            if (megTris.rows() > 0) {
                norms = mne::FreeSurferSurface::compute_normals(megVerts, megTris);
            }
        }

        if (megVerts.rows() > 0 && norms.rows() == megVerts.rows()) {
            auto templates = mne::SensorCoilSet::read_coil_defs(mne::resource_path("general/coilDefinitions/coil_def.dat"));

            if (templates) {
                mne::Transform devToTarget;
                if (megOnHead && !headMri.empty()) {
                    if (!devHead.empty()) {
                        devToTarget = mne::Transform::combine(
                            FIFFV_COORD_DEVICE, FIFFV_COORD_MRI,
                            devHead, headMri);
                    }
                } else if (!devHead.empty()) {
                    devToTarget = devHead;
                }

                Eigen::Vector3f origin = fittedOrigin;
                if (megOnHead && !headMri.empty()) {
                    origin = applyTransform(origin, headMri);
                }

                auto coils = templates->create_meg_coils(
                    megChs, static_cast<int>(megChs.size()), mne::FWD_COIL_ACCURACY_NORMAL, devToTarget);

                if (coils && coils->ncoil() > 0) {
                    auto mat = mne::FieldMap::computeMegMapping(
                        *coils, megVerts, norms, origin, kIntrad, kMegMiss);

                    if (mat && mat->rows() > 0) {
                        mne::Log::debug("SensorInterpolationMatrixWorker: MEG mapping computed: {} x {}", mat->rows(), mat->cols());
                        if (m_newMegMappingAvailableCallback) {
                            m_newMegMappingAvailableCallback(megSurfaceKey,
                                                             std::shared_ptr<Eigen::MatrixXf>(std::move(mat)), megPick);
                        }
                    }
                }
            }
        }
    }

    // ── EEG mapping ────────────────────────────────────────────────────
    if (hasEegSurface && !eegChs.empty()) {
        if (eegVerts.rows() > 0) {
            Eigen::Vector3f origin = fittedOrigin;
            if (!headMri.empty())
                origin = applyTransform(origin, headMri);

            auto eegCoils =
                mne::SensorCoilSet::create_eeg_els(
                    eegChs, static_cast<int>(eegChs.size()), headMri);

            if (eegCoils && eegCoils->ncoil() > 0) {
                auto mat = mne::FieldMap::computeEegMapping(
                    *eegCoils, eegVerts, origin, kIntrad, kEegMiss);

                if (mat && mat->rows() > 0) {
                    mne::Log::debug("SensorInterpolationMatrixWorker: EEG mapping computed: {} x {}", mat->rows(), mat->cols());
                    if (m_newEegMappingAvailableCallback) {
                        m_newEegMappingAvailableCallback(eegSurfaceKey,
                                                         std::shared_ptr<Eigen::MatrixXf>(std::move(mat)), eegPick);
                    }
                }
            }
        }
    }

    mne::Log::debug("SensorInterpolationMatrixWorker: Mapping computation complete.");
}

//=============================================================================================================

void SensorInterpolationMatrixWorker::setNewMegMappingAvailableCallback(std::function<void(const std::string&, std::shared_ptr<Eigen::MatrixXf>, const std::vector<int>&)> callback)
{
    m_newMegMappingAvailableCallback = std::move(callback);
}

//=============================================================================================================

void SensorInterpolationMatrixWorker::setNewEegMappingAvailableCallback(std::function<void(const std::string&, std::shared_ptr<Eigen::MatrixXf>, const std::vector<int>&)> callback)
{
    m_newEegMappingAvailableCallback = std::move(callback);
}
