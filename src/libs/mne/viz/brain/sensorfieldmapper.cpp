//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sensorfieldmapper.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Dense MEG / EEG field-map matrix construction plus iso-contour line-strip generation on the target surface.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sensorfieldmapper.h"

#include <mne/base/log.h>
#include <mne/base/placement_issue.h>
#include <mne/core/position_set.h>

#include "brainsurface.h"
#include "rendertypes.h"
#include <mne/base/string_utils.h>
#include <mne/fwd/field_map.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/transform.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/fs/freesurfer_surface.h>
#include "../figures/colormap.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Geometry>
#include <Eigen/LU>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <vector>

using namespace mne;

namespace mne::viz
{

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

void SensorFieldMapper::setEvoked(const Evoked& evoked)
{
    m_evoked = evoked;
    m_loaded = (m_evoked.nave != -1 && m_evoked.data.rows() > 0);

    // Apply baseline correction if not already applied.
    // This matches MNE-Python's default baseline=(None, 0) which subtracts
    // the mean of the pre-stimulus period (t < 0) from each channel.
    // Without baseline correction the DC offset dominates the mapped field,
    // causing it to appear static ("slightly wobbling") instead of showing
    // the actual temporal evolution of the neural response.
    if (m_loaded && m_evoked.baseline.first == m_evoked.baseline.second) {
        // Find earliest time and t=0 boundaries
        float tmin = m_evoked.times.size() > 0 ? m_evoked.times(0) : 0.0f;
        if (tmin < 0.0f) {
            std::pair<float, float> bl(tmin, 0.0f);
            m_evoked.applyBaselineCorrection(bl);
        }
    }
}

//=============================================================================================================

bool SensorFieldMapper::hasMappingFor(const Evoked& newEvoked) const
{
    // No existing mapping to reuse
    if (!m_loaded || (!m_megMapping && !m_eegMapping))
        return false;

    // Quick check: same number of channels
    if (m_evoked.info.chs.size() != newEvoked.info.chs.size())
        return false;

    // Same channel names in same order
    for (int i = 0; i < std::ssize(m_evoked.info.chs); ++i) {
        if (m_evoked.info.chs[i].ch_name != newEvoked.info.chs[i].ch_name)
            return false;
    }

    // Same bad channels
    if (m_evoked.info.bads != newEvoked.info.bads)
        return false;

    // Same number of SSP projectors
    if (m_evoked.info.projs.size() != newEvoked.info.projs.size())
        return false;

    // Same dev_head transform (sensor positions)
    if (m_evoked.info.dev_head_t.trans != newEvoked.info.dev_head_t.trans)
        return false;

    return true;
}

//=============================================================================================================

std::string SensorFieldMapper::findHeadSurfaceKey(
    const std::map<std::string, std::shared_ptr<BrainSurface>>& surfaces)
{
    if (surfaces.contains("bem_head"))
        return "bem_head";

    std::string fallback;
    for (const auto& [key, surface] : surfaces) {
        if (!key.starts_with("bem_"))
            continue;
        if (surface && surface->tissueType() == BrainSurface::TissueSkin)
            return key;
        if (fallback.empty())
            fallback = key;
    }
    return fallback;
}

//=============================================================================================================

std::string SensorFieldMapper::findHelmetSurfaceKey(
    const std::map<std::string, std::shared_ptr<BrainSurface>>& surfaces)
{
    return surfaces.contains("sens_surface_meg")
        ? std::string("sens_surface_meg")
        : std::string();
}

//=============================================================================================================

float SensorFieldMapper::contourStep(float minVal, float maxVal, int targetTicks)
{
    if (targetTicks <= 0)
        return 0.0f;
    const double range = static_cast<double>(maxVal - minVal);
    if (range <= 0.0)
        return 0.0f;

    const double raw = range / static_cast<double>(targetTicks);
    const double exponent = std::floor(std::log10(raw));
    const double base = std::pow(10.0, exponent);
    const double frac = raw / base;

    double niceFrac = 1.0;
    if (frac <= 1.0)
        niceFrac = 1.0;
    else if (frac <= 2.0)
        niceFrac = 2.0;
    else if (frac <= 5.0)
        niceFrac = 5.0;
    else
        niceFrac = 10.0;

    return static_cast<float>(niceFrac * base);
}

//=============================================================================================================

bool SensorFieldMapper::buildMapping(
    const std::map<std::string, std::shared_ptr<BrainSurface>>& surfaces,
    const mne::Transform& headToMriTrans,
    bool applySensorTrans)
{
    if (!m_loaded || m_evoked.empty())
        return false;

    // ── Reset state ────────────────────────────────────────────────────
    m_megPick.resize(0);
    m_eegPick.resize(0);
    m_megPositions.clear();
    m_eegPositions.clear();
    m_megMapping.reset();
    m_eegMapping.reset();

    // ── Resolve target surfaces ────────────────────────────────────────
    m_megSurfaceKey = m_megOnHead
        ? findHeadSurfaceKey(surfaces)
        : findHelmetSurfaceKey(surfaces);

    if (m_megOnHead && m_megSurfaceKey.empty()) {
        m_megSurfaceKey = findHelmetSurfaceKey(surfaces);
        if (!m_megSurfaceKey.empty())
            mne::Log::warning("SensorFieldMapper: Head surface missing, falling back to helmet.");
    }
    m_eegSurfaceKey = findHeadSurfaceKey(surfaces);

    if (m_megSurfaceKey.empty() && m_eegSurfaceKey.empty()) {
        mne::Log::warning("SensorFieldMapper: No helmet/head surface for field mapping.");
        return false;
    }

    // ── Build coordinate transforms ────────────────────────────────────
    bool hasDevHead = false;
    Eigen::Matrix4f devToHead = Eigen::Matrix4f::Identity();
    if (!m_evoked.info.dev_head_t.empty() &&
        m_evoked.info.dev_head_t.from == FIFFV_COORD_DEVICE &&
        m_evoked.info.dev_head_t.to == FIFFV_COORD_HEAD &&
        !m_evoked.info.dev_head_t.trans.isIdentity()) {
        hasDevHead = true;
        devToHead = m_evoked.info.dev_head_t.trans;
    }

    Eigen::Matrix4f headToMri = Eigen::Matrix4f::Identity();
    if (applySensorTrans && !headToMriTrans.empty()) {
        headToMri = headToMriTrans.trans;
    }
    // Maps a point like QMatrix4x4::map, with the projective divide
    const auto map = [](const Eigen::Matrix4f& m, const Eigen::Vector3f& p) -> Eigen::Vector3f {
        const Eigen::Vector4f q = m * p.homogeneous();
        return q.head<3>() / q.w();
    };

    // ── Classify channels ──────────────────────────────────────────────
    std::vector<ChannelInfo> megChs, eegChs;
    std::vector<std::string> megChNames, eegChNames;

    auto isBad = [this](const std::string& name) {
        return std::ranges::contains(m_evoked.info.bads, name);
    };

    const int nChs = static_cast<int>(m_evoked.info.chs.size());
    m_megPick.resize(nChs); // upper bound
    m_eegPick.resize(nChs);
    int nMeg = 0, nEeg = 0;

    for (int k = 0; k < nChs; ++k) {
        const auto& ch = m_evoked.info.chs[k];
        if (isBad(ch.ch_name))
            continue;

        Eigen::Vector3f pos = ch.chpos.r0;

        if (ch.kind == FIFFV_MEG_CH) {
            if (hasDevHead)
                pos = map(devToHead, pos);
            if (applySensorTrans && !headToMriTrans.empty())
                pos = map(headToMri, pos);
            m_megPick(nMeg++) = k;
            m_megPositions.push_back(pos);
            megChs.push_back(ch);
            megChNames.push_back(ch.ch_name);
        } else if (ch.kind == FIFFV_EEG_CH) {
            if (applySensorTrans && !headToMriTrans.empty())
                pos = map(headToMri, pos);
            m_eegPick(nEeg++) = k;
            m_eegPositions.push_back(pos);
            eegChs.push_back(ch);
            eegChNames.push_back(ch.ch_name);
        }
    }

    m_megPick.conservativeResize(nMeg);
    m_eegPick.conservativeResize(nEeg);

    // ── Constants (matching MNE-Python) ────────────────────────────────
    constexpr float kIntrad = 0.06f;
    constexpr float kMegMiss = 1e-4f;
    constexpr float kEegMiss = 1e-3f;

    // Fit sphere origin to digitisation points (matching MNE-Python's
    // make_field_map with origin='auto').
    const Eigen::Vector3f fittedOrigin = fitSphereOrigin(m_evoked.info);

    mne::Transform headMri = (applySensorTrans && !headToMriTrans.empty())
        ? headToMriTrans
        : mne::Transform();
    mne::Transform devHead = (!m_evoked.info.dev_head_t.empty() &&
                              m_evoked.info.dev_head_t.from == FIFFV_COORD_DEVICE &&
                              m_evoked.info.dev_head_t.to == FIFFV_COORD_HEAD)
        ? m_evoked.info.dev_head_t
        : mne::Transform();

    // ── Frames ─────────────────────────────────────────────────────────
    // The surfaces are in the frame of the scene: MRI coordinates when the head to MRI transform applies, else head
    // coordinates. The sensors have to reach it: MEG sensors from the device with the device to head transform, EEG
    // electrodes from the frame of their channels (head coordinates)
    const std::int32_t sceneFrame = headMri.empty() ? FIFFV_COORD_HEAD : FIFFV_COORD_MRI;
    const auto reached = [&headMri](std::int32_t frame) {
        return frame == FIFFV_COORD_HEAD && !headMri.empty() ? FIFFV_COORD_MRI : frame;
    };
    // Refuses a map whose sensors are in another frame than the surface
    const auto inScene = [sceneFrame](const char* modality, const std::string& key, std::int32_t frame) {
        if (frame != sceneFrame) {
            mne::Log::warning("{}; no {} field map",
                              mne::frame_mismatch(std::format("SensorFieldMapper: {} sensors mapped onto {}", modality, key), frame, sceneFrame).error().what(), modality);
            return false;
        }
        return true;
    };
    bool megInFrame = !megChs.empty();
    if (megInFrame && devHead.empty()) {
        mne::Log::warning("{} SensorFieldMapper: the MEG sensors are in device coordinates and the measurement has no device to head transform; no MEG field map",
                          mne::placement_issue_tag(mne::PlacementIssue::MissingTransform));
        megInFrame = false;
    }
    megInFrame = megInFrame && inScene("MEG", m_megSurfaceKey, reached(FIFFV_COORD_HEAD));
    const auto eegFrame = [&eegChs]() {
        const std::int32_t frame = eegChs.front().coord_frame;
        return std::ranges::all_of(eegChs, [frame](const ChannelInfo& ch) { return ch.coord_frame == frame; }) ? frame : FIFFV_COORD_UNKNOWN;
    };
    const bool eegInFrame = !eegChs.empty() && !m_eegSurfaceKey.empty() && inScene("EEG", m_eegSurfaceKey, reached(eegFrame()));

    // ── MEG mapping ────────────────────────────────────────────────────
    if (megInFrame && !m_megSurfaceKey.empty() && surfaces.contains(m_megSurfaceKey)) {
        const BrainSurface& surf = *surfaces.at(m_megSurfaceKey);
        Eigen::MatrixX3f verts = surf.vertexPositions();
        Eigen::MatrixX3f norms = surf.vertexNormals();

        // Recompute normals if missing
        if (norms.rows() != verts.rows()) {
            const std::vector<uint32_t> idx = surf.triangleIndices();
            const int nTris = static_cast<int>(idx.size() / 3);
            if (nTris > 0) {
                Eigen::MatrixX3i tris(nTris, 3);
                for (int t = 0; t < nTris; ++t) {
                    tris(t, 0) = static_cast<int>(idx[t * 3]);
                    tris(t, 1) = static_cast<int>(idx[t * 3 + 1]);
                    tris(t, 2) = static_cast<int>(idx[t * 3 + 2]);
                }
                norms = mne::FreeSurferSurface::compute_normals(verts, tris);
            }
        }

        if (verts.rows() > 0 && norms.rows() == verts.rows()) {
            auto templates = mne::SensorCoilSet::read_coil_defs(mne::resource_path("general/coilDefinitions/coil_def.dat"));

            if (templates) {
                // The coils and the origin go to the frame of the surface: MRI when the head to MRI transform
                // applies, which moves the helmet there as well as the sensors, else head
                mne::Transform devToTarget;
                if (!devHead.empty()) {
                    devToTarget = headMri.empty() ? devHead : mne::Transform::combine(FIFFV_COORD_DEVICE, FIFFV_COORD_MRI, devHead, headMri);
                }

                Eigen::Vector3f origin = fittedOrigin;
                if (!headMri.empty())
                    origin = applyTransform(origin, headMri);

                auto coils = templates->create_meg_coils(
                    megChs, static_cast<int>(megChs.size()), mne::FWD_COIL_ACCURACY_NORMAL, devToTarget);

                if (coils && coils->ncoil() > 0) {
                    m_megMapping = mne::FieldMap::computeMegMapping(
                        *coils, verts, norms, origin,
                        m_evoked.info, megChNames,
                        kIntrad, kMegMiss);
                }
            } else {
                mne::Log::warning("MEG coil definitions not found at {}", mne::utf8_from_path(mne::resource_path("general/coilDefinitions/coil_def.dat")));
            }
        }
    }

    // ── EEG mapping ────────────────────────────────────────────────────
    if (eegInFrame && surfaces.contains(m_eegSurfaceKey)) {
        const BrainSurface& surf = *surfaces.at(m_eegSurfaceKey);
        Eigen::MatrixX3f verts = surf.vertexPositions();

        if (verts.rows() > 0) {
            Eigen::Vector3f origin = fittedOrigin;
            if (!headMri.empty())
                origin = applyTransform(origin, headMri);

            auto eegCoils =
                mne::SensorCoilSet::create_eeg_els(
                    eegChs, static_cast<int>(eegChs.size()), headMri);

            if (eegCoils && eegCoils->ncoil() > 0) {
                m_eegMapping = mne::FieldMap::computeEegMapping(
                    *eegCoils, verts, origin,
                    m_evoked.info, eegChNames,
                    kIntrad, kEegMiss);
            }
        }
    }

    computeNormRange();
    return true;
}

//=============================================================================================================

Eigen::Vector3f SensorFieldMapper::fitSphereOrigin(const mne::Info& info,
                                                   float* radius)
{
    const Eigen::Vector3f fallback(0.0f, 0.0f, 0.04f);

    // ── Gather head-frame digitization points ──────────────────────────
    // MNE-Python's fit_sphere_to_headshape (bem.py) first tries
    // FIFFV_POINT_EXTRA only; if < 4 points, falls back to EXTRA + EEG.
    // Points in the nose/face region (z < 0 && y > 0) are excluded.

    auto gatherPoints = [&](bool includeEeg) -> Eigen::MatrixXd {
        std::vector<Eigen::Vector3d> pts;
        for (const auto& dp : info.dig) {
            if (dp.coord_frame != FIFFV_COORD_HEAD)
                continue;
            if (dp.kind == FIFFV_POINT_EXTRA ||
                (includeEeg && dp.kind == FIFFV_POINT_EEG)) {
                const double x = dp.r[0], y = dp.r[1], z = dp.r[2];
                // Exclude nose / face region
                if (z < 0.0 && y > 0.0)
                    continue;
                pts.push_back(Eigen::Vector3d(x, y, z));
            }
        }

        Eigen::MatrixXd mat(pts.size(), 3);
        for (int i = 0; i < std::ssize(pts); ++i)
            mat.row(i) = pts[i].transpose();
        return mat;
    };

    Eigen::MatrixXd points = gatherPoints(false); // EXTRA only
    if (points.rows() < 4)
        points = gatherPoints(true); // EXTRA + EEG
    if (points.rows() < 4) {
        mne::Log::warning("SensorFieldMapper::fitSphereOrigin: fewer than 4 dig points – falling back to default origin (0, 0, 0.04).");
        if (radius)
            *radius = 0.0f;
        return fallback;
    }

    // ── Linear least-squares sphere fit ────────────────────────────────
    // Expanding  (x-cx)^2 + (y-cy)^2 + (z-cz)^2 = R^2  gives:
    //   2*cx*x + 2*cy*y + 2*cz*z + (R^2 - cx^2 - cy^2 - cz^2) = x^2 + y^2 + z^2
    // which is linear in [cx, cy, cz, D] with D = R^2 - cx^2 - cy^2 - cz^2.
    const int n = static_cast<int>(points.rows());
    Eigen::MatrixXd A(n, 4);
    Eigen::VectorXd b(n);
    for (int i = 0; i < n; ++i) {
        A(i, 0) = 2.0 * points(i, 0);
        A(i, 1) = 2.0 * points(i, 1);
        A(i, 2) = 2.0 * points(i, 2);
        A(i, 3) = 1.0;
        b(i) = points(i, 0) * points(i, 0) + points(i, 1) * points(i, 1) + points(i, 2) * points(i, 2);
    }

    // Solve via normal equations: x = (A^T A)^{-1} A^T b
    // The 4x4 system (A^T A) is tiny and well-conditioned for n >> 4.
    // Use Cramer's rule via Eigen's fixed-size matrix solve.
    Eigen::Matrix4d AtA = A.transpose() * A;
    Eigen::Vector4d Atb = A.transpose() * b;
    // Full-pivot LU for a 4×4 matrix — no extra Eigen module needed.
    Eigen::Vector4d x;
    x = AtA.fullPivLu().solve(Atb);

    const float cx = static_cast<float>(x(0));
    const float cy = static_cast<float>(x(1));
    const float cz = static_cast<float>(x(2));
    const float R = static_cast<float>(
        std::sqrt(x(0) * x(0) + x(1) * x(1) + x(2) * x(2) + x(3)));

    if (radius)
        *radius = R;

    return Eigen::Vector3f(cx, cy, cz);
}

//=============================================================================================================

void SensorFieldMapper::setMegFieldMapOnHead(bool onHead)
{
    m_megOnHead = onHead;
}

//=============================================================================================================

bool SensorFieldMapper::megFieldMapOnHead() const
{
    return m_megOnHead;
}

//=============================================================================================================

void SensorFieldMapper::setColormap(const std::string& name)
{
    m_colormap = name;
}

//=============================================================================================================

const std::string& SensorFieldMapper::colormap() const
{
    return m_colormap;
}

//=============================================================================================================

void SensorFieldMapper::computeNormRange()
{
    m_megVmax = 0.0f;
    m_eegVmax = 0.0f;

    if (!m_loaded || m_evoked.empty())
        return;

    // The colour scale is symmetric, [-vmax, vmax], with vmax the largest magnitude the field reaches on its surface at
    // any time: no time point is clipped, a time point keeps its colours while the time moves, and at the peak of the
    // response vmax is MNE-Python's (plot_evoked_field takes the largest value of the field at the peak it shows)
    const auto largestMagnitude = [this](const Eigen::MatrixXf& mapping, const Eigen::VectorXi& pick) {
        Eigen::MatrixXf measured(pick.size(), m_evoked.data.cols());
        for (Eigen::Index i = 0; i < pick.size(); ++i) {
            measured.row(i) = m_evoked.data.row(pick(i)).cast<float>();
        }
        return measured.size() > 0 ? (mapping * measured).cwiseAbs().maxCoeff() : 0.0f;
    };
    if (m_megMapping && m_megMapping->rows() > 0 && m_megPick.size() > 0 && m_megMapping->cols() == m_megPick.size()) {
        m_megVmax = largestMagnitude(*m_megMapping, m_megPick);
    }
    if (m_eegMapping && m_eegMapping->rows() > 0 && m_eegPick.size() > 0 && m_eegMapping->cols() == m_eegPick.size()) {
        m_eegVmax = largestMagnitude(*m_eegMapping, m_eegPick);
    }

    if (m_megVmax <= 0.0f)
        m_megVmax = 1.0f;
    if (m_eegVmax <= 0.0f)
        m_eegVmax = 1.0f;
}

//=============================================================================================================

void SensorFieldMapper::apply(
    std::map<std::string, std::shared_ptr<BrainSurface>>& surfaces,
    const SubView& singleView,
    const std::vector<SubView>& subViews)
{
    if (!m_loaded || m_evoked.empty())
        return;

    // ── Lambda that maps one modality onto its target surface ───────────
    auto applyMap = [&](const std::string& key,
                        const std::string& contourPrefix,
                        const Eigen::VectorXi& pick,
                        const Eigen::MatrixXf* mat,
                        float globalMaxAbs,
                        bool visible,
                        bool showContours) {
        if (key.empty() || !surfaces.contains(key))
            return;

        auto surface = surfaces[key];
        if (!visible || !mat || pick.size() == 0) {
            surface->setVisualizationMode(mne::viz::ModeSurface);
            updateContourSurfaces(surfaces, contourPrefix, *surface,
                                  std::vector<float>(), 0.0f, false);
            return;
        }
        if (mat->cols() != pick.size()) {
            surface->setVisualizationMode(mne::viz::ModeSurface);
            updateContourSurfaces(surfaces, contourPrefix, *surface,
                                  std::vector<float>(), 0.0f, false);
            return;
        }

        // Assemble measurement vector
        Eigen::VectorXf meas(pick.size());
        for (int i = 0; i < pick.size(); ++i)
            meas(i) = static_cast<float>(m_evoked.data(pick(i), m_timePoint));

        Eigen::VectorXf mapped = (*mat) * meas;

        // The symmetric range of computeNormRange()
        const float maxAbs = globalMaxAbs;

        // Per-vertex ABGR colours
        std::vector<uint32_t> colors(mapped.size());
        for (int i = 0; i < mapped.size(); ++i) {
            double norm = (mapped(i) / maxAbs) * 0.5 + 0.5;
            norm = std::clamp(norm, 0.0, 1.0);

            const Color rgb = map_color(m_colormap, norm);
            colors[i] = pack_abgr(rgb.r, rgb.g, rgb.b);
        }
        surface->applySourceEstimateColors(colors);

        // Contour lines — 21 levels matching MNE-Python's default
        // (linspace(-vmax, vmax, 21) → step = vmax / 10)
        std::vector<float> values(mapped.size());
        for (int i = 0; i < mapped.size(); ++i)
            values[i] = mapped(i);

        constexpr int nContours = 21;
        float step = (2.0f * maxAbs) / static_cast<float>(nContours - 1);
        updateContourSurfaces(surfaces, contourPrefix, *surface,
                              values, step, showContours);
    };

    // ── Aggregate visibility across all views ──────────────────────────
    bool anyMegField = singleView.visibility.megFieldMap;
    bool anyEegField = singleView.visibility.eegFieldMap;
    bool anyMegContours = singleView.visibility.megFieldContours;
    bool anyEegContours = singleView.visibility.eegFieldContours;
    for (int i = 0; i < std::ssize(subViews); ++i) {
        anyMegField |= subViews[i].visibility.megFieldMap;
        anyEegField |= subViews[i].visibility.eegFieldMap;
        anyMegContours |= subViews[i].visibility.megFieldContours;
        anyEegContours |= subViews[i].visibility.eegFieldContours;
    }

    applyMap(m_megSurfaceKey, m_megContourPrefix,
             m_megPick, m_megMapping.get(),
             m_megVmax,
             anyMegField, anyMegContours);

    applyMap(m_eegSurfaceKey, m_eegContourPrefix,
             m_eegPick, m_eegMapping.get(),
             m_eegVmax,
             anyEegField, anyEegContours);
}

//=============================================================================================================

void SensorFieldMapper::updateContourSurfaces(
    std::map<std::string, std::shared_ptr<BrainSurface>>& surfaces,
    const std::string& prefix,
    const BrainSurface& surface,
    const std::vector<float>& values,
    float step,
    bool visible)
{
    // ── Helper: hide all three contour sets ─────────────────────────────
    auto hideContours = [&]() {
        for (const char* suffix : {"_neg", "_zero", "_pos"}) {
            const auto it = surfaces.find(prefix + suffix);
            if (it != surfaces.end())
                it->second->setVisible(false);
        }
    };

    if (!visible || values.empty() || step <= 0.0f) {
        hideContours();
        return;
    }

    // ── Value range ────────────────────────────────────────────────────
    float minVal = values[0], maxVal = values[0];
    for (int i = 1; i < std::ssize(values); ++i) {
        minVal = std::min(minVal, values[i]);
        maxVal = std::max(maxVal, values[i]);
    }

    // ── Contour levels ─────────────────────────────────────────────────
    std::vector<float> negLevels, posLevels;
    const bool hasZero = (minVal < 0.0f && maxVal > 0.0f);
    for (float lv = -step; lv >= minVal; lv -= step)
        negLevels.push_back(lv);
    for (float lv = step; lv <= maxVal; lv += step)
        posLevels.push_back(lv);

    // ── Segment buffer ─────────────────────────────────────────────────
    struct ContourBuf
    {
        std::vector<Eigen::Vector3f> verts;
        std::vector<Eigen::Vector3f> norms;
        std::vector<Eigen::Vector3i> tris;
    };

    auto addSegment = [](ContourBuf& buf,
                         const Eigen::Vector3f& p0, const Eigen::Vector3f& p1,
                         const Eigen::Vector3f& normal,
                         float halfW, float shift) {
        Eigen::Vector3f dir = p1 - p0;
        const float len = dir.norm();
        if (len < 1e-6f)
            return;
        dir /= len;

        Eigen::Vector3f binormal = normal.cross(dir);
        if (binormal.norm() < 1e-6f)
            binormal = Eigen::Vector3f::UnitY().cross(dir);
        if (binormal.norm() < 1e-6f)
            binormal = Eigen::Vector3f::UnitX().cross(dir);
        binormal.normalize();

        const Eigen::Vector3f off = normal * shift;

        // Horizontal quad: width along binormal (visible from above)
        {
            const Eigen::Vector3f w = binormal * halfW;
            const int base = static_cast<int>(buf.verts.size());
            const Eigen::Vector3f n = normal;

            buf.verts.push_back(p0 - w + off);
            buf.verts.push_back(p0 + w + off);
            buf.verts.push_back(p1 - w + off);
            buf.verts.push_back(p1 + w + off);
            buf.norms.push_back(n);
            buf.norms.push_back(n);
            buf.norms.push_back(n);
            buf.norms.push_back(n);
            buf.tris.push_back(Eigen::Vector3i(base, base + 1, base + 2));
            buf.tris.push_back(Eigen::Vector3i(base + 1, base + 3, base + 2));
        }

        // Vertical quad: height along normal (visible from the side)
        {
            const Eigen::Vector3f h = normal * halfW;
            const int base = static_cast<int>(buf.verts.size());
            const Eigen::Vector3f n = binormal;

            buf.verts.push_back(p0 - h + off);
            buf.verts.push_back(p0 + h + off);
            buf.verts.push_back(p1 - h + off);
            buf.verts.push_back(p1 + h + off);
            buf.norms.push_back(n);
            buf.norms.push_back(n);
            buf.norms.push_back(n);
            buf.norms.push_back(n);
            buf.tris.push_back(Eigen::Vector3i(base, base + 1, base + 2));
            buf.tris.push_back(Eigen::Vector3i(base + 1, base + 3, base + 2));
        }
    };

    // ── Marching-triangle iso-line extraction ──────────────────────────
    auto buildContours = [&](const std::vector<float>& levels, ContourBuf& buf) {
        const Eigen::MatrixX3f rr = surface.vertexPositions();
        const Eigen::MatrixX3f nn = surface.vertexNormals();
        const std::vector<uint32_t> idx = surface.triangleIndices();
        if (rr.rows() == 0 || nn.rows() == 0 || idx.empty())
            return;

        constexpr float shift = 0.001f;
        constexpr float halfW = 0.0005f;

        for (float level : levels) {
            for (int t = 0; t + 2 < std::ssize(idx); t += 3) {
                const int i0 = idx[t], i1 = idx[t + 1], i2 = idx[t + 2];
                const float v0 = values[i0], v1 = values[i1], v2 = values[i2];

                const Eigen::Vector3f p0 = rr.row(i0).transpose();
                const Eigen::Vector3f p1 = rr.row(i1).transpose();
                const Eigen::Vector3f p2 = rr.row(i2).transpose();

                Eigen::Vector3f triN = (nn.row(i0) + nn.row(i1) + nn.row(i2)).transpose().normalized();
                if (triN.norm() < 1e-6f)
                    triN = (p1 - p0).cross(p2 - p0).normalized();

                std::vector<Eigen::Vector3f> hits;
                auto checkEdge = [&](const Eigen::Vector3f& a, const Eigen::Vector3f& b,
                                     float va, float vb) {
                    if (va == vb)
                        return;
                    float tval = (level - va) / (vb - va);
                    if (tval >= 0.0f && tval < 1.0f)
                        hits.push_back(a + (b - a) * tval);
                };
                checkEdge(p0, p1, v0, v1);
                checkEdge(p1, p2, v1, v2);
                checkEdge(p2, p0, v2, v0);

                if (hits.size() == 2)
                    addSegment(buf, hits[0], hits[1], triN, halfW, shift);
            }
        }
    };

    ContourBuf negBuf, posBuf, zeroBuf;
    buildContours(negLevels, negBuf);
    buildContours(posLevels, posBuf);
    if (hasZero) {
        std::vector<float> zeroLevels = {0.0f};
        buildContours(zeroLevels, zeroBuf);
    }

    // ── Upload contour meshes ──────────────────────────────────────────
    auto updateSurf = [&](const char* suffix,
                          const ContourBuf& buf,
                          const Color& color,
                          bool show) {
        const std::string key = prefix + suffix;
        if (!show || buf.verts.empty()) {
            if (const auto it = surfaces.find(key); it != surfaces.end())
                it->second->setVisible(false);
            return;
        }

        Eigen::MatrixX3f rr(buf.verts.size(), 3);
        Eigen::MatrixX3f nn(buf.norms.size(), 3);
        Eigen::MatrixX3i tris(buf.tris.size(), 3);
        for (int i = 0; i < std::ssize(buf.verts); ++i) {
            rr.row(i) = buf.verts[i];
            nn.row(i) = buf.norms[i];
        }
        for (int i = 0; i < std::ssize(buf.tris); ++i)
            tris.row(i) = buf.tris[i];

        std::shared_ptr<BrainSurface>& csurf = surfaces[key];
        if (!csurf) {
            csurf = std::make_shared<BrainSurface>();
        }
        csurf->createFromData(rr, nn, tris, color);
        csurf->setVisible(true);
    };

    updateSurf("_neg", negBuf, Color{0, 0, 255}, visible && !negBuf.verts.empty());
    updateSurf("_zero", zeroBuf, Color{0, 0, 0}, visible && !zeroBuf.verts.empty());
    updateSurf("_pos", posBuf, Color{255, 0, 0}, visible && !posBuf.verts.empty());
}

} // namespace mne::viz
