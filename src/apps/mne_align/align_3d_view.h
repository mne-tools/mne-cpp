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
 *           Shows the head BEM, the digitised points and the live tracker in
 *           the toolkit-free brain scene (mne::viz::BrainSceneView) on a
 *           RenderSurfaceView, and registers two layers on a scene state
 *           (mne::viz::SceneState): the loaded head BEM mesh
 *           (`SceneLayerKind::BrainSurface`) and the acquired digitisation
 *           points (`SceneLayerKind::Custom`, id="acquired_points").
 */

#ifndef MNE_ALIGN_ALIGN_3D_VIEW_H
#define MNE_ALIGN_ALIGN_3D_VIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/devices/polhemus/digitized_point_set.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QMap>
#include <QMatrix4x4>
#include <QQuaternion>
#include <QTimer>
#include <QWidget>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <memory>
#include <string>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne::viz
{
class BrainSceneTree;
class BrainSceneView;
class SceneState;
class SettingsStore;
} // namespace mne::viz

namespace mne::viz::qt
{
class RenderSurfaceView;
} // namespace mne::viz::qt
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
 * Hosts a @ref mne::viz::BrainSceneView, renders the head BEM mesh,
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
     * @param[in] acquired   Shared digitised-point store (not owned); the owner calls onPointsChanged() on its changes.
     * @param[in] parent     Parent widget.
     */
    explicit Align3DView(mne::DigitizedPointSet* acquired, QWidget* parent = nullptr);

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
    mne::viz::SceneState* scene() const;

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

    /** Recomputes the alignment and redraws the points after a change of the digitised points. */
    void onPointsChanged();

    /**
     * Reports the pane count and the brain shader of the edited pane now and whenever they change, so the window's
     * controls follow the pane state the view restored.
     *
     * @param[in] viewCountChanged    Receives the number of panes.
     * @param[in] renderModeChanged   Receives the shader name ("Standard", "Holographic", ...).
     */
    void followViewState(std::function<void(int)> viewCountChanged, std::function<void(const std::string&)> renderModeChanged);

signals:
    /** @brief Emitted on double-click ray-pick against the BEM surface. */
    void surfacePointDoubleClicked(const QVector3D& worldPos);

private slots:
    void onLiveUpdateTick();

private:
    void rebuildAcquiredLayer();
    void rebuildBemSurfaces();
    void rebuildDigitizerLayer();
    void rebuildStaticMarkers();
    void recomputeAlignment();
    void applyViewConfiguration();

    mne::DigitizedPointSet* m_pPoints = nullptr;
    std::unique_ptr<mne::viz::SceneState> m_pScene;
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

    std::unique_ptr<mne::viz::BrainSceneTree> m_pBrainModel;       /**< Objects of the scene. */
    std::unique_ptr<mne::viz::SettingsStore> m_pViewSettingsStore; /**< Persisted pane state. */
    std::unique_ptr<mne::viz::BrainSceneView> m_pBrainView;        /**< The toolkit-free 3-D view. */
    mne::viz::qt::RenderSurfaceView* m_pBrainSurface = nullptr;    /**< The widget drawing it, a child of this widget. */
};

} // namespace MNEALIGN

#endif // MNE_ALIGN_ALIGN_3D_VIEW_H
