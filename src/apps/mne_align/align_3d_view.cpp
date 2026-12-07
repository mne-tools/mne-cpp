//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     align_3d_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Implementation of the MNE Align 3-D viewer.
 */

#include "align_3d_view.h"

#include "align_session.h"
#include "qt_conversions.h"

#include <mne/core/core.h>
#include <mne/fwd/fwd.h>
#include <mne/io/io.h>
#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>

#include <QSettings>
#include <QVBoxLayout>

using namespace mne;
using namespace MNEALIGN;
using namespace mne::viz;
using namespace mne::viz::qt;
using mne::viz::SceneLayer;
using mne::viz::SceneLayerKind;

namespace
{
constexpr const char* kBemLayerId = "head_bem";
constexpr const char* kAcquiredLayerId = "acquired_points";
constexpr FiducialId kFiducialOrder[] = {FiducialId::NAS, FiducialId::LPA, FiducialId::RPA};

BrainMarker marker(const QVector3D& position, Color color, float radius, bool transparent = false)
{
    return BrainMarker{to_eigen(position), color, radius, transparent};
}
} // namespace

//=============================================================================================================

Align3DView::Align3DView(mne::DigitizedPointSet* acquired, QWidget* parent)
: QWidget(parent)
, m_pPoints(acquired)
, m_pScene(std::make_unique<SceneState>())
, m_pBrainModel(std::make_unique<BrainSceneTree>())
, m_pViewSettings(std::make_unique<QSettings>())
, m_pViewSettingsStore(std::make_unique<QtSettingsStore>(*m_pViewSettings))
, m_pBrainView(std::make_unique<BrainSceneView>(queued_dispatcher(this), m_pViewSettingsStore.get()))
{
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);

    m_pBrainView->setTree(m_pBrainModel.get());
    m_pBrainSurface = new RenderSurfaceView(this);
    m_pBrainSurface->setMinimumSize(320, 240);
    m_pBrainSurface->setClient(m_pBrainView.get());
    lay->addWidget(m_pBrainSurface);

    BrainSceneView::Callbacks& callbacks = m_pBrainView->callbacks();
    callbacks.view_count_changed = [this](int count) {
        emit viewCountChanged(count);
    };
    callbacks.shader_mode_changed = [this](const std::string& mode) {
        emit renderModeChanged(QString::fromStdString(mode));
    };
    callbacks.surface_point_clicked = [this](const Eigen::Vector3f& position) {
        emit surfacePointClicked(to_qvector3d(position));
    };
    callbacks.surface_point_double_clicked = [this](const Eigen::Vector3f& position) {
        emit surfacePointDoubleClicked(to_qvector3d(position));
    };
    // The window's combos follow the restored pane state once they are connected
    QTimer::singleShot(0, this, [this]() {
        emit viewCountChanged(m_pBrainView->viewCount());
        emit renderModeChanged(QString::fromStdString(m_pBrainView->shaderModeForTarget(m_pBrainView->visualizationEditTarget())));
    });

    // Throttle live tracker redraws to ~15 fps so the scene stays stable.
    m_liveUpdateTimer.setInterval(66);
    connect(&m_liveUpdateTimer, &QTimer::timeout,
            this, &Align3DView::onLiveUpdateTick);

    rebuildBemSurfaces();
    rebuildDigitizerLayer();
}

Align3DView::~Align3DView()
{
    // The widget is deleted after the members; it must not draw the view after it is gone
    if (m_pBrainSurface) {
        m_pBrainSurface->setClient(nullptr);
    }
}

SceneState* Align3DView::scene() const
{
    return m_pScene.get();
}

void Align3DView::setViewCount(int count)
{
    if (!m_pBrainView)
        return;
    m_pBrainView->setViewCount(qBound(1, count, 4));
    applyViewConfiguration();
}

void Align3DView::setRenderMode(const QString& modeName)
{
    if (modeName != QLatin1String("Anatomical") && modeName != QLatin1String("Holographic")) {
        return;
    }
    if (!m_pBrainView)
        return;
    m_pBrainView->setShaderMode(modeName.toStdString());
    applyViewConfiguration();
}

void Align3DView::setCameraPreset(int preset)
{
    m_cameraPreset = qBound(0, preset, 6);
    applyViewConfiguration();
}

void Align3DView::setCameraFocus(CameraFocus focus)
{
    m_cameraFocus = focus;
    if (!m_pBrainView)
        return;

    if (focus == CameraFocus::Pointer && m_stationPoses.contains(m_penStation)) {
        m_pBrainView->setCameraFocusOverride(to_eigen(m_stationPoses[m_penStation].position), 0.08f);
    } else {
        m_pBrainView->clearCameraFocusOverride();
    }
}

void Align3DView::setPenStation(int station)
{
    m_penStation = qBound(1, station, 4);
}

//=============================================================================================================

void Align3DView::setBem(std::shared_ptr<mne::BEMSurfaceSet> bem)
{
    m_pBem = std::move(bem);
    m_pScene->removeLayer(kBemLayerId);

    if (m_pBem) {
        SceneLayer layer;
        layer.id = kBemLayerId;
        layer.displayName = "Head BEM";
        layer.kind = SceneLayerKind::BrainSurface;
        layer.payload = std::shared_ptr<void>(m_pBem, m_pBem.get());
        m_pScene->addLayer(layer);
    }
    rebuildBemSurfaces();
}

void Align3DView::setDigitizerConnected(bool connected)
{
    m_digitizerConnected = connected;
    if (!connected) {
        m_liveTrackerDirty = false;
        m_stationPoses.clear();
        m_liveUpdateTimer.stop();
        if (m_pBrainView) {
            m_pBrainView->clearLiveMarkers();
            m_pBrainView->clearCameraFocusOverride();
        }
    } else if (!m_liveUpdateTimer.isActive()) {
        m_liveUpdateTimer.start();
    }
}

void Align3DView::setLiveDigitizerPose(int station,
                                       const std::array<float, 3>& position,
                                       const std::array<float, 4>& orientation)
{
    m_digitizerConnected = true;
    m_stationPoses[station] = {toQt(position), toQt(orientation)};
    m_liveTrackerDirty = true;

    if (!m_liveUpdateTimer.isActive()) {
        m_liveUpdateTimer.start();
    }
}

void Align3DView::setHeadToMriOverride(const QMatrix4x4& headToMri)
{
    m_haveHeadToMriOverride = true;
    m_headToMriOverride = headToMri;
    m_headToMri = headToMri;
    rebuildAcquiredLayer();
    rebuildDigitizerLayer();
    rebuildStaticMarkers();
    m_liveTrackerDirty = true;
    onLiveUpdateTick();
}

void Align3DView::clearHeadToMriOverride()
{
    if (!m_haveHeadToMriOverride)
        return;
    m_haveHeadToMriOverride = false;
    m_headToMriOverride.setToIdentity();
    recomputeAlignment();
    rebuildAcquiredLayer();
    rebuildDigitizerLayer();
    rebuildStaticMarkers();
    m_liveTrackerDirty = true;
    onLiveUpdateTick();
}

void Align3DView::onLiveUpdateTick()
{
    if (!m_liveTrackerDirty || !m_pBrainView) {
        return;
    }
    m_liveTrackerDirty = false;

    constexpr float kBaseRadius = 0.004f;    // 4 mm — transmitter base
    constexpr float kTrackerRadius = 0.005f; // 5 mm — stylus tip
    constexpr float kAxisRadius = 0.002f;    // 2 mm — axis-tip spheres
    constexpr float kAxisLength = 0.015f;    // 1.5 cm axis arm

    // Per-station colours: distinct hues for up to 4 stations.
    static const Color kStationColors[] = {
        Color{255, 220, 40, 255}, // station 1 — yellow
        Color{255, 120, 0, 255},  // station 2 — orange
        Color{180, 60, 255, 255}, // station 3 — purple
        Color{0, 220, 220, 255},  // station 4 — cyan
    };
    constexpr int kMaxStationColors = 4;

    std::vector<BrainMarker> markers;

    const QMatrix4x4 devToMri = trackerToMri();

    // Base station (transmitter origin, transformed)
    if (m_digitizerConnected) {
        markers.push_back(marker(devToMri.map(QVector3D(0.0f, 0.0f, 0.0f)),
                                 Color{60, 120, 255, 255}, kBaseRadius));
    }

    QVector3D focusPos;
    bool haveFocus = false;

    for (auto it = m_stationPoses.constBegin(); it != m_stationPoses.constEnd(); ++it) {
        const int station = it.key();
        const StationPose& pose = it.value();
        const Color tipColor = kStationColors[qBound(0, station - 1, kMaxStationColors - 1)];

        // Transform tracker positions into MRI space
        const QVector3D pos = devToMri.map(pose.position);

        // Tracker tip — pen station gets a transparent aura sphere
        if (station == m_penStation) {
            markers.push_back(marker(pos, tipColor, 0.008f, true));   // 8 mm transparent aura
            markers.push_back(marker(pos, tipColor, kTrackerRadius)); // solid core
        } else {
            markers.push_back(marker(pos, tipColor, kTrackerRadius));
        }

        // Orientation axes: R/G/B tip spheres (transformed)
        const QVector3D xTip = devToMri.map(
            pose.position + pose.orientation.rotatedVector(QVector3D(kAxisLength, 0.0f, 0.0f)));
        const QVector3D yTip = devToMri.map(
            pose.position + pose.orientation.rotatedVector(QVector3D(0.0f, kAxisLength, 0.0f)));
        const QVector3D zTip = devToMri.map(
            pose.position + pose.orientation.rotatedVector(QVector3D(0.0f, 0.0f, kAxisLength)));

        markers.push_back(marker(xTip, Color{255, 50, 50, 255}, kAxisRadius));
        markers.push_back(marker(yTip, Color{50, 220, 50, 255}, kAxisRadius));
        markers.push_back(marker(zTip, Color{80, 140, 255, 255}, kAxisRadius));

        // Use pen station for camera focus
        if (station == m_penStation) {
            focusPos = pos;
            haveFocus = true;
        }
    }

    m_pBrainView->setLiveMarkers(markers);

    if (m_cameraFocus == CameraFocus::Pointer && haveFocus) {
        m_pBrainView->setCameraFocusOverride(to_eigen(focusPos), 0.08f);
    }
}

//=============================================================================================================

void Align3DView::onPointsChanged()
{
    // Any change in captured/twin fiducials invalidates a prior ICP fit.
    m_haveHeadToMriOverride = false;
    m_headToMriOverride.setToIdentity();

    recomputeAlignment();
    rebuildAcquiredLayer();
    rebuildDigitizerLayer();
    rebuildStaticMarkers();

    // Force live markers to refresh with the new transform even if no
    // new Polhemus data has arrived (e.g. stream paused by pen button).
    m_liveTrackerDirty = true;
    onLiveUpdateTick();
}

void Align3DView::rebuildAcquiredLayer()
{
    m_pScene->removeLayer(kAcquiredLayerId);
    if (!m_pPoints || m_pPoints->points().empty())
        return;

    auto snapshot = std::make_shared<std::vector<DigitizedPoint>>(m_pPoints->points());

    SceneLayer layer;
    layer.id = kAcquiredLayerId;
    layer.displayName = "Digitised points";
    layer.kind = SceneLayerKind::Custom;
    layer.payload = std::shared_ptr<void>(snapshot, snapshot.get());
    m_pScene->addLayer(layer);
}

void Align3DView::rebuildBemSurfaces()
{
    if (!m_pBrainView || !m_pBrainModel) {
        return;
    }

    m_pBrainView->clearBem();
    if (!m_pBem) {
        return;
    }

    for (std::size_t i = 0; i < m_pBem->size(); ++i) {
        QString name;
        switch ((*m_pBem)[i].id) {
            case FIFFV_BEM_SURF_ID_HEAD:
                name = QStringLiteral("head");
                break;
            case FIFFV_BEM_SURF_ID_SKULL:
                name = QStringLiteral("outer_skull");
                break;
            case FIFFV_BEM_SURF_ID_BRAIN:
                name = QStringLiteral("inner_skull");
                break;
            default:
                name = QString::number(i);
                break;
        }
        m_pBrainModel->addBemSurface("align", name.toStdString(), (*m_pBem)[i]);
    }
}

void Align3DView::rebuildDigitizerLayer()
{
    if (!m_pBrainView || !m_pBrainModel) {
        return;
    }

    m_pBrainView->clearSensors();

    if (!m_pPoints || m_pPoints->points().empty()) {
        return;
    }

    std::vector<mne::DigPoint> fiffPts;
    fiffPts.reserve(m_pPoints->points().size());

    const QMatrix4x4 devToMri = trackerToMri();

    for (const auto& pt : m_pPoints->points()) {
        mne::DigPoint dig;
        dig.coord_frame = FIFFV_COORD_HEAD;
        const QVector3D pos = devToMri.map(toQt(pt.position));
        dig.r[0] = pos.x();
        dig.r[1] = pos.y();
        dig.r[2] = pos.z();

        switch (pt.kind) {
            case DigitizedPointKind::Fiducial:
                dig.kind = FIFFV_POINT_CARDINAL;
                dig.ident = pt.ident_number;
                break;
            case DigitizedPointKind::Eeg:
                dig.kind = FIFFV_POINT_EEG;
                dig.ident = pt.ident_number;
                break;
            case DigitizedPointKind::HeadShape:
                dig.kind = FIFFV_POINT_EXTRA;
                dig.ident = pt.ident_number;
                break;
        }
        fiffPts.push_back(dig);
    }

    m_pBrainModel->addDigitizerData(fiffPts);
}

void Align3DView::rebuildStaticMarkers()
{
    if (!m_pBrainView || !m_pPoints)
        return;

    std::vector<BrainMarker> markers;

    constexpr float kFidRadius = 0.004f; // 4 mm
    constexpr float kEegRadius = 0.003f; // 3 mm
    constexpr float kHspRadius = 0.002f; // 2 mm

    // Twin fiducials (BEM-space, clicked on surface)
    static const Color kTwinColors[] = {
        Color{0, 220, 0, 255}, // NAS — green
        Color{220, 0, 0, 255}, // LPA — red
        Color{0, 0, 220, 255}, // RPA — blue
    };
    for (int i = 0; i < 3; ++i) {
        if (m_pPoints->has_twin_fiducial(kFiducialOrder[i])) {
            markers.push_back(marker(toQt(m_pPoints->twin_fiducial(kFiducialOrder[i])),
                                     kTwinColors[i], kFidRadius));
        }
    }

    // Captured fiducial colors — match twin colors but lighter/brighter
    static const Color kCapFidColors[] = {
        Color{120, 255, 120, 255}, // NAS — bright green
        Color{255, 120, 120, 255}, // LPA — bright red
        Color{120, 120, 255, 255}, // RPA — bright blue
    };
    constexpr float kCapFidRadius = 0.005f; // 5 mm — slightly larger than twins

    // Acquired points (sensor-frame → transformed to MRI space for display)
    const QMatrix4x4 devToMri = trackerToMri();
    for (const auto& pt : m_pPoints->points()) {
        const QVector3D pos = devToMri.map(toQt(pt.position));
        switch (pt.kind) {
            case DigitizedPointKind::Fiducial: {
                // Color per identity so captured NAS/LPA/RPA are visually distinct
                const int idx = qBound(0, pt.ident_number - 1, 2); // FiducialId 1..3 → 0..2
                markers.push_back(marker(pos, kCapFidColors[idx], kCapFidRadius));
                break;
            }
            case DigitizedPointKind::Eeg:
                markers.push_back(marker(pos, Color{220, 120, 255, 255}, kEegRadius)); // purple
                break;
            case DigitizedPointKind::HeadShape:
                markers.push_back(marker(pos, Color{200, 200, 200, 255}, kHspRadius)); // light grey
                break;
        }
    }

    if (markers.empty()) {
        m_pBrainView->clearStaticMarkers();
    } else {
        m_pBrainView->setStaticMarkers(markers);
    }
}

void Align3DView::recomputeAlignment()
{
    m_deviceToHead.setToIdentity();
    m_headToMri.setToIdentity();
    if (!m_pPoints)
        return;

    // Device -> head from the captured fiducials, head -> MRI from them and the twin fiducials
    const AlignTransforms transforms = computeAlignment(*m_pPoints);
    m_deviceToHead = to_qmatrix(transforms.deviceToHead);
    m_headToMri = to_qmatrix(transforms.headToMri);
}

void Align3DView::applyViewConfiguration()
{
    if (!m_pBrainView) {
        return;
    }

    // Read the authoritative state from the brain view itself — setters that
    // call us have already pushed their values down.
    const int viewCount = qBound(1, m_pBrainView->viewCount(), 4);
    const std::string renderMode = m_pBrainView->shaderModeForTarget(-1);

    // Default per-pane preset assignment for the 2x2 multi-view grid.
    // Slot 0 mirrors the user-selected camera; the remaining slots show
    // complementary orthographic angles useful for fiducial alignment.
    static constexpr int kFallbackMultiViewPresets[4] = {1, 2, 3, 0};

    m_pBrainView->resetSingleViewCameraState();
    m_pBrainView->setInitialCameraRotation(view_preset_rotation(m_cameraPreset));

    if (viewCount > 1) {
        for (int i = 0; i < viewCount; ++i) {
            const int preset = (i == 0) ? m_cameraPreset : kFallbackMultiViewPresets[i];
            m_pBrainView->resetViewportCameraState(i);
            m_pBrainView->setViewportCameraPreset(i, preset);
        }
        m_pBrainView->resetMultiViewLayout();
    }

    // Apply alignment-specific shader/overlay to single-view + every pane.
    auto applyShaders = [this, &renderMode](int target) {
        m_pBrainView->setVisualizationEditTarget(target);
        m_pBrainView->setShaderMode(renderMode);
        m_pBrainView->setBemShaderMode(renderMode);
        m_pBrainView->setVisualizationMode("Scientific");
    };

    applyShaders(-1);
    for (int i = 0; i < viewCount && i < 4; ++i) {
        applyShaders(i);
    }

    m_pBrainView->setVisualizationEditTarget(viewCount > 1 ? 0 : -1);
}
