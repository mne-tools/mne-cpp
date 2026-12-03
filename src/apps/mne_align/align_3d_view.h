//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     align_3d_view.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Lightweight 3-D viewer for MNE Align.
 *
 *           Hosts a @ref mne::viz::qt::MultimodalScene and registers two
 *           layers: the loaded head BEM mesh (`SceneLayerKind::BrainSurface`)
 *           and the live set of acquired digitisation points
 *           (`SceneLayerKind::Custom`, id="acquired_points"). The actual
 *           QRhi rendering plugs in via `MultimodalScene` consumers; this
 *           widget keeps a status placeholder until the renderer is wired
 *           up.
 */

#ifndef MNE_ALIGN_ALIGN_3D_VIEW_H
#define MNE_ALIGN_ALIGN_3D_VIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "align_points.h"

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QMap>
#include <QMatrix4x4>
#include <QPointer>
#include <QQuaternion>
#include <QTimer>
#include <QWidget>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne::viz::qt
{
class BrainTreeModel;
class BrainView;
}

namespace mne::viz::qt
{
class MultimodalScene;
}
namespace mne
{
class BEMSurfaceSet;
}

//=============================================================================================================
// DEFINE NAMESPACE MNEALIGN
//=============================================================================================================

namespace MNEALIGN
{

//=============================================================================================================
/**
 * @brief Camera focus mode for the 3-D viewer.
 */
enum class CameraFocus
{
    Brain,
    Pointer
};

//=============================================================================================================
/**
 * @brief 3-D viewer widget for the MNE Align digitisation workflow.
 *
 * Hosts a @ref mne::viz::qt::MultimodalScene, renders the head BEM mesh,
 * digitised points, and live Polhemus tracker markers. Manages the
 * device→head and head→MRI transform chain.
 */
class Align3DView : public QWidget
{
    Q_OBJECT

public:
    //=========================================================================================================
    /**
     * @brief Constructs the 3-D viewer.
     *
     * @param[in] acquired   Shared digitised-point store (not owned).
     * @param[in] parent     Parent widget.
     */
    explicit Align3DView(AlignPoints* acquired, QWidget* parent = nullptr);

    //=========================================================================================================
    /**
     * @brief Destroys the 3-D viewer.
     */
    ~Align3DView() override;

    //=========================================================================================================
    /**
     * @brief Replace any previously registered head BEM.
     *
     * @param[in] bem   BEM model to display.
     */
    void setBem(std::shared_ptr<mne::BEMSurfaceSet> bem);

    /**
     * @brief Set the number of viewport panes (1–4).
     *
     * @param[in] count   Number of viewports.
     */
    void setViewCount(int count);

    /**
     * @brief Set the render shader mode ("Anatomical" or "Holographic").
     *
     * @param[in] modeName   Shader mode name.
     */
    void setRenderMode(const QString& modeName);

    /**
     * @brief Set the camera preset index (0–6).
     *
     * @param[in] preset   Camera preset index.
     */
    void setCameraPreset(int preset);

    /**
     * @brief Set the camera focus target.
     *
     * @param[in] focus   Camera focus mode.
     */
    void setCameraFocus(CameraFocus focus);

    /**
     * @brief Set the Polhemus pen station number (1–4).
     *
     * @param[in] station   Pen station id.
     */
    void setPenStation(int station);

    /** @return Current camera preset index. */
    int cameraPreset() const
    {
        return m_cameraPreset;
    }

    /** @return Current camera focus mode. */
    CameraFocus cameraFocus() const
    {
        return m_cameraFocus;
    }

    /** @return The underlying multimodal scene. */
    mne::viz::qt::MultimodalScene* scene() const;

    /** @return The loaded BEM data (may be null). */
    std::shared_ptr<mne::BEMSurfaceSet> bem() const
    {
        return m_pBem;
    }

    /** @return Combined device→MRI transform (device→head × head→MRI). */
    QMatrix4x4 trackerToMri() const
    {
        return m_headToMri * m_deviceToHead;
    }

    /** @return Device→Head transform (runtime, not stored in trans.fif). */
    QMatrix4x4 deviceToHead() const
    {
        return m_deviceToHead;
    }

    /** @return Head→MRI coregistration (stored in trans.fif). */
    QMatrix4x4 headToMri() const
    {
        return m_headToMri;
    }

    /**
     * @brief Notify that the digitizer connection state changed.
     *
     * @param[in] connected   True if a digitizer is connected.
     */
    void setDigitizerConnected(bool connected);

    /**
     * @brief Push a live tracker pose from the digitizer.
     *
     * @param[in] station      Polhemus station id (1–4).
     * @param[in] position     Position in metres, sensor frame.
     * @param[in] orientation  Sensor orientation quaternion.
     */
    void setLiveDigitizerPose(int station, const std::array<float, 3>& position, const std::array<float, 4>& orientation);

    /**
     * @brief Override the head→MRI transform with an externally refined fit
     *        (e.g. result of ICP). The override is cleared automatically the
     *        next time fiducials change via @ref recomputeAlignment.
     *
     * @param[in] headToMri   Refined head→MRI transform.
     */
    void setHeadToMriOverride(const QMatrix4x4& headToMri);

    /** @brief Drop any external head→MRI override and fall back to fiducial fit. */
    void clearHeadToMriOverride();

    /** @return true if an external head→MRI override is currently in effect. */
    bool hasHeadToMriOverride() const
    {
        return m_haveHeadToMriOverride;
    }

signals:
    /** @brief Emitted when the viewport count changes. */
    void viewCountChanged(int count);

    /** @brief Emitted when the render shader mode changes. */
    void renderModeChanged(const QString& modeName);

    /** @brief Emitted on single-click ray-pick against the BEM surface. */
    void surfacePointClicked(const QVector3D& worldPos);

    /** @brief Emitted on double-click ray-pick against the BEM surface. */
    void surfacePointDoubleClicked(const QVector3D& worldPos);

private slots:
    void onPointsChanged();
    void onLiveUpdateTick();

private:
    void rebuildAcquiredLayer();
    void rebuildBemSurfaces();
    void rebuildDigitizerLayer();
    void rebuildStaticMarkers();
    void recomputeAlignment();
    void applyViewConfiguration();

    AlignPoints* m_pPoints = nullptr;
    std::unique_ptr<mne::viz::qt::MultimodalScene> m_pScene;
    std::shared_ptr<mne::BEMSurfaceSet> m_pBem;
    int m_cameraPreset = 1;
    CameraFocus m_cameraFocus = CameraFocus::Brain;
    int m_penStation = 1;

    // Per-station live tracker state
    struct StationPose
    {
        QVector3D position;
        QQuaternion orientation;
    };
    bool m_digitizerConnected = false;
    bool m_liveTrackerDirty = false;
    QMap<int, StationPose> m_stationPoses;
    QTimer m_liveUpdateTimer;
    QMatrix4x4 m_deviceToHead; ///< runtime offset, not in trans.fif
    QMatrix4x4 m_headToMri;    ///< coregistration for trans.fif
    bool m_haveHeadToMriOverride = false;
    QMatrix4x4 m_headToMriOverride;

    QPointer<mne::viz::qt::BrainView> m_pBrainView;
    QPointer<mne::viz::qt::BrainTreeModel> m_pBrainModel;
};

} // namespace MNEALIGN

#endif // MNE_ALIGN_ALIGN_3D_VIEW_H
