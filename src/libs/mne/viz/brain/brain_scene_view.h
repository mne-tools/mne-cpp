//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_view.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrainSceneView: the interactive 3-D brain scene as a render surface client - surfaces, BEM, sensors,
 *           digitizers, dipoles, source spaces, networks, electrodes, MRI slices and a video overlay in one to four
 *           panes, with picking, source estimates, sensor fields and their real-time streams. Every host draws it
 *           (qt::RenderSurfaceView, sdl::SDLHost, the software renderer). Replaces the Qt-only BrainView,
 *           BrainViewCore and BrainWindow of mne_viz_qt.
 */

#ifndef VIZ_BRAIN_SCENE_VIEW_H
#define VIZ_BRAIN_SCENE_VIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include <mne/core/position_set.h>
#include <mne/viz/host/dispatcher.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/figures/style.h>
#include <mne/viz/figures/text_metrics.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/views/brain_view_interaction.h>
#include <mne/viz/views/brain_view_overlay.h>
#include <mne/viz/views/camera.h>
#include <mne/viz/workbench/popup_menu.h>
#include "brain_scene_tree.h"
#include "brainframecomposer.h"
#include "pickresult.h"
#include "rendertypes.h"
#include "sensorfieldmapper.h"
#include "source_surface_mapping.h"
#include "sourceestimatesession.h"
#include "streams/sensorstreamsession.h"
#include "viewstate.h"
#include <mne/base/error.h>
#include <mne/core/dig_point_set.h>
#include <mne/core/transform.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class BEMSurface;
class ConnectivityNetwork;
class SourceEstimate;
class SourceSpaces;
} // namespace mne

namespace mne::viz
{
class BrainSurface;
class DipoleObject;
class ElectrodeObject;
class MRISliceObject;
class NetworkObject;
class PolylineObject;
class SettingsStore;
} // namespace mne::viz

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief A transient marker of the brain scene, drawn as a sphere: a tracker tip, a fiducial, an avatar.
 *
 * @snippet ex_brain_scene/main.cpp brain_view_usage
 *
 * @since 3.0.0
 */
struct BrainMarker
{
    Eigen::Vector3f position = Eigen::Vector3f::Zero(); /**< Position in world coordinates. */
    Color color = Color::white();                       /**< Colour. */
    float radius = 0.003f;                              /**< Radius in metres. */
    bool transparent = false;                           /**< Whether it is drawn blended. */
};

//=============================================================================================================
/**
 * @brief The interactive 3-D brain scene of MNE Analyze, drawn by any host.
 *
 * It shows the objects of a BrainSceneTree (cortical surfaces with annotations, BEM, sensors, digitizers, dipoles,
 * source spaces, networks) plus intracranial electrodes, up to three MRI slices, a video overlay or decal and
 * transient markers, in one view or in two to four panes with a camera and render state each (surface type,
 * shaders, overlay mode, visibility of every kind of object). A drag turns the camera of the pane under the pointer,
 * the right button pans, the wheel zooms, a drag on a splitter resizes the panes; hovering names the region, contact
 * or object under the pointer and a click picks it (cortical vertex, electrode contact, MRI voxel, sensor, BEM,
 * dipole). Source estimates and sensor fields play from files or real-time streams.
 *
 * As a RenderSurfaceClient it is shown by qt::RenderSurfaceView or sdl::SDLHost; every frame is a GPUFrame of
 * BrainFrameComposer, so QRhi, SDL GPU and the software renderer draw it alike. Worker results (source estimate
 * loading and streaming, sensor streaming) reach the view through the dispatcher given to the constructor, which
 * must run them on the thread that draws (qt::queued_dispatcher, SDLHost::post).
 *
 * @code
 * BrainSceneTree tree;
 * BrainSceneView view(mne::viz::qt::queued_dispatcher(&app));
 * view.setTree(&tree);
 * tree.addSurface("sample", "lh", "pial", lhPial);
 * mne::viz::qt::RenderSurfaceView surface;  // or: sdl::SDLHost host(options); host.run(view);
 * surface.setClient(&view);
 * surface.show();
 * @endcode
 *
 * @snippet ex_brain_scene/main.cpp brain_view_usage
 *
 * The video overlay, a billboard or a decal on the head, takes frames of a camera:
 *
 * @snippet ex_brain_scene/main.cpp video_overlay_usage
 *
 * The multimodal scene of MNE Analyze, shown by ex_brain_scene --show qt|sdl:
 *
 * @snippet ex_brain_scene/main.cpp brain_scene_view_window_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT BrainSceneView : public RenderSurfaceClient
{
public:
    /** @brief One view or several panes. */
    enum ViewMode
    {
        SingleView, /**< One pane with an interactive camera. */
        MultiView   /**< Two to four panes, each with its own camera and render state. */
    };

    /** @brief The labels and lines drawn over the scene. */
    enum OverlayItem
    {
        FpsLabel,            /**< Frame rate and visible vertex count, bottom right. */
        SingleViewInfoLabel, /**< Shader, surface and overlay of the single view, top right. */
        RegionLabel,         /**< Name of the region under the pointer, top left. */
        ViewportNameLabel,   /**< Camera preset name of a pane, top left of the pane. */
        ViewportInfoLabel,   /**< Shader, surface and overlay of a pane, top right of the pane. */
        VerticalSeparator,   /**< Line between the left and right panes. */
        HorizontalSeparator  /**< Line between the top and bottom panes. */
    };

    /** @brief What the view reports; each callback is optional and runs on the thread that draws. */
    struct Callbacks
    {
        std::function<void(int index, float time)> time_point_changed;                                              /**< The source estimate moved to a sample. */
        std::function<void(int count)> source_estimate_loaded;                                                      /**< A source estimate with @p count samples was loaded. */
        std::function<void(int count, int initial)> sensor_field_loaded;                                            /**< A sensor field was loaded and shows sample @p initial. */
        std::function<void(float min, float mid, float max)> source_thresholds_updated;                             /**< The colour thresholds of the estimate changed. */
        std::function<void(int percent, const std::string& message)> stc_loading_progress;                          /**< Progress of loading an estimate. */
        std::function<void(int index, float time)> sensor_field_time_point_changed;                                 /**< The sensor field moved to a sample. */
        std::function<void(const std::string& name)> hovered_region_changed;                                        /**< The name under the pointer changed. */
        std::function<void(const std::string& contact, const Eigen::Vector3f& position)> electrode_contact_clicked; /**< An electrode contact was clicked. */
        std::function<void(int target)> visualization_edit_target_changed;                                          /**< Another pane is edited. */
        std::function<void(int count)> view_count_changed;                                                          /**< The number of panes changed. */
        std::function<void(const std::string& mode)> shader_mode_changed;                                           /**< The brain shader of the edited pane changed. */
        std::function<void(const Eigen::Vector3f& position)> surface_point_clicked;                                 /**< A surface was clicked. */
        std::function<void(const Eigen::Vector3f& position)> surface_point_double_clicked;                          /**< A surface was double-clicked. */
        std::function<void(const PickResult& pick)> picked;                                                         /**< A click picked something, or nothing. */
        std::function<void(int viewport, Point position)> preset_menu_requested;                                    /**< The name of a pane was clicked; without a callback the view opens its own menu of the presets. */
    };

    //=========================================================================================================
    /**
     * @param[in] dispatcher   Hands worker results to the thread that draws; the immediate dispatcher only suits
     *                         views without loading or streaming.
     * @param[in] settings     Store of the pane layout and per-pane state (keys "BrainView/..."), read now and
     *                         written on changes; nullptr to keep nothing. Must outlive the view.
     *
     * @since 3.0.0
     */
    explicit BrainSceneView(Dispatcher dispatcher = immediate_dispatcher(), SettingsStore* settings = nullptr);

    ~BrainSceneView() override;

    BrainSceneView(const BrainSceneView&) = delete;
    BrainSceneView& operator=(const BrainSceneView&) = delete;

    /** @return The callbacks, to set or replace. @since 3.0.0 */
    Callbacks& callbacks()
    {
        return m_callbacks;
    }

    //=========================================================================================================
    /**
     * Shows the objects of a tree and follows its changes. Objects of a previous tree leave the view (the tree is
     * not modified).
     *
     * @param[in] tree   The tree, which must outlive the view or be replaced first; nullptr to detach.
     *
     * @since 3.0.0
     */
    void setTree(BrainSceneTree* tree);

    /** @return The tree shown, or nullptr. @since 3.0.0 */
    BrainSceneTree* tree() const
    {
        return m_tree;
    }

    // RenderSurfaceClient
    void attach(RenderSurface* surface) override;
    void resize(const RenderSurfaceSize& size) override;
    bool handle_pointer(const PointerEvent& event) override;
    bool handle_wheel(const WheelEvent& event) override;
    bool handle_key(const KeyEvent& event) override;
    bool tick(std::int64_t now_ms) override;
    void set_text_metrics(const TextMetrics* metrics) override;
    GPUFrame frame(const GPUFrameTarget& target) override;
    const GPUResources& resources() const override;

    //=========================================================================================================
    /**
     * Renders the scene without the overlay with the software renderer.
     *
     * @param[in] width    Width in pixels.
     * @param[in] height   Height in pixels.
     *
     * @return The image, opaque.
     *
     * @since 3.0.0
     */
    Image snapshot(int width, int height);

    /** @param[in] rotation   Camera rotation of the single view. @since 3.0.0 */
    void setInitialCameraRotation(const Eigen::Quaternionf& rotation);

    /** @return Camera rotation of the single view. @since 3.0.0 */
    Eigen::Quaternionf cameraRotation() const;

    /** @param[in] target   -1 for the single view, else a pane. @return Its zoom. @since 3.0.0 */
    float zoomForTarget(int target) const;

    /** @param[in] item The item. @param[in] viewport Pane of per-pane items. @return Its text. @since 3.0.0 */
    std::string overlayText(OverlayItem item, int viewport = 0) const;

    /** @param[in] item The item. @param[in] viewport Pane of per-pane items. @return Its box in logical pixels. @since 3.0.0 */
    PixelRect overlayGeometry(OverlayItem item, int viewport = 0) const;

    /** @param[in] item The item. @param[in] viewport Pane of per-pane items. @return Whether it is drawn. @since 3.0.0 */
    bool isOverlayItemVisible(OverlayItem item, int viewport = 0) const;

    /** @param[in] type   Surface type shown in the edited pane, e.g. "pial". @since 3.0.0 */
    void setActiveSurface(const std::string& type);

    /** @param[in] mode   Brain shader of the edited pane ("Standard", "Holographic", "Anatomical", ...). @since 3.0.0 */
    void setShaderMode(const std::string& mode);

    /** @param[in] mode   BEM shader of the edited pane. @since 3.0.0 */
    void setBemShaderMode(const std::string& mode);

    /** Gives every pane's BEM the shader of its brain. @since 3.0.0 */
    void syncBemShadersToBrainShaders();

    /** @param[in] mode   Overlay of the edited pane ("Surface", "Annotation", "Scientific", "Source Estimate"). @since 3.0.0 */
    void setVisualizationMode(const std::string& mode);

    /** @param[in] hemiIdx 0 left, 1 right. @param[in] visible Whether it is drawn in the edited pane. @since 3.0.0 */
    void setHemiVisible(int hemiIdx, bool visible);

    /** @param[in] name BEM name, e.g. "head". @param[in] visible Whether it is drawn in the edited pane. @since 3.0.0 */
    void setBemVisible(const std::string& name, bool visible);

    /** @param[in] enabled   Whether BEM surfaces use their high-contrast default colours. @since 3.0.0 */
    void setBemHighContrast(bool enabled);

    /** @param[in] type "MEG", "MEG/Grad", "MEG/Mag", "MEG Helmet", "EEG", "Digitizer", ... @param[in] visible Shown in the edited pane. @since 3.0.0 */
    void setSensorVisible(const std::string& type, bool visible);

    /** @param[in] enabled   Whether sensors, digitizers and dipoles are moved by the head-to-MRI transform. @since 3.0.0 */
    void setSensorTransEnabled(bool enabled);

    /** @param[in] path   Helmet surface loadSensors() uses instead of the one of the system. @since 3.0.0 */
    void setMegHelmetOverride(const std::filesystem::path& path);

    /** @param[in] helmetFilePath Helmet surface file. @return Whether it was loaded. @since 3.0.0 */
    bool loadMegHelmetSurface(const std::filesystem::path& helmetFilePath);

    //=========================================================================================================
    /**
     * Shows a MEG helmet already in head coordinates, e.g. placed by an HPI fit (MNE Scan's Digitize step), as
     * loadSensors() shows the helmet of a recording; an empty surface removes it.
     *
     * @param[in] helmet   The helmet surface, head coordinates.
     *
     * @since 3.0.0
     */
    void setMegHelmet(const mne::BEMSurface& helmet);

    /** @param[in] visible   Whether dipoles are drawn in the edited pane. @since 3.0.0 */
    void setDipoleVisible(bool visible);

    /** @param[in] network The network. @param[in] name Name in the tree. @return Whether it had nodes. @since 3.0.0 */
    bool loadNetwork(const mne::ConnectivityNetwork& network, const std::string& name = "Network");

    /** @param[in] visible   Whether the network is drawn in the edited pane. @since 3.0.0 */
    void setNetworkVisible(bool visible);

    /** @param[in] threshold   Edges below it are hidden. @since 3.0.0 */
    void setNetworkThreshold(double threshold);

    /** @param[in] name   Colour map of the network. @since 3.0.0 */
    void setNetworkColormap(const std::string& name);

    /** @param[in] enabled   Whether surfaces and glyphs are lit. @since 3.0.0 */
    void setLightingEnabled(bool enabled);

    /** @param[in] enabled   Whether the cameras turn by themselves. @since 3.0.0 */
    void setAutomatedRotation(bool enabled);

    /** @return Whether the cameras turn by themselves. @since 3.0.0 */
    bool automatedRotation() const
    {
        return m_autoRotate;
    }

    /** @param[in] vecPositions   Head positions over a measurement; fewer than two clear the path. @since 3.0.0 */
    void setHeadMovementPath(const std::vector<Eigen::Vector3f>& vecPositions);

    /** Removes the head movement path. @since 3.0.0 */
    void clearHeadMovementPath();

    /** Writes a snapshot to ./Screenshots/YYYY_MM_DD-hh_mm_ss-3DView.png. @return Whether it was written. @since 3.0.0 */
    bool saveSnapshot();

    /** @param[in] fileName PNG file. @return Whether a snapshot of the current size was written. @since 3.0.0 */
    bool takeScreenshot(const std::filesystem::path& fileName);

    //=========================================================================================================
    /**
     * Writes a snapshot of the single view at a size.
     *
     * @param[in] path          PNG file.
     * @param[in] width         Width in pixels.
     * @param[in] height        Height in pixels.
     * @param[in] surfaceType   Surface type the single view shows.
     *
     * @return Whether it was written.
     *
     * @since 3.0.0
     */
    bool savePng(const std::filesystem::path& path, int width = 1200, int height = 800, const std::string& surfaceType = "pial");

    /** Shows one pane. @since 3.0.0 */
    void showSingleView();

    /** Shows the panes. @since 3.0.0 */
    void showMultiView();

    /** @param[in] count   Number of panes, 1 to 4; 1 is the single view. @since 3.0.0 */
    void setViewCount(int count);

    /** @return Number of panes. @since 3.0.0 */
    int viewCount() const
    {
        return m_viewCount;
    }

    /** @param[in] index Pane. @param[in] enabled Whether it is shown. @since 3.0.0 */
    void setViewportEnabled(int index, bool enabled);

    /** @param[in] index Pane. @param[in] preset Camera preset (0 top ... 6 right). @since 3.0.0 */
    void setViewportCameraPreset(int index, int preset);

    /**
     * Turns a pane as setInitialCameraRotation() turns the single view: in perspective, with the rotation applied to
     * the perspective preset, e.g. for a direction along a subject's own axes.
     *
     * @param[in] index      Pane.
     * @param[in] rotation   Camera rotation on top of the perspective preset.
     * @param[in] name       Label of the pane instead of the preset's.
     *
     * @since 3.0.0
     */
    void setViewportCameraRotation(int index, const Eigen::Quaternionf& rotation, const std::string& name);

    /** Resets the camera of the single view. @since 3.0.0 */
    void resetSingleViewCameraState();

    /** @param[in] index   Pane whose camera is reset. @since 3.0.0 */
    void resetViewportCameraState(int index);

    /** Resets cameras and render state of every pane. @since 3.0.0 */
    void resetAllSubViewState();

    /** @param[in] index Pane. @return Its camera preset, -1 for no pane. @since 3.0.0 */
    int viewportCameraPreset(int index) const;

    /** Puts the splitters back in the middle. @since 3.0.0 */
    void resetMultiViewLayout();

    /** @param[in] target   Pane the setters act on, -1 for the single view. @since 3.0.0 */
    void setVisualizationEditTarget(int target);

    /** @return Pane the setters act on, -1 for the single view. @since 3.0.0 */
    int visualizationEditTarget() const
    {
        return m_visualizationEditTarget;
    }

    /** @param[in] target Pane or -1. @return Its surface type. @since 3.0.0 */
    std::string activeSurfaceForTarget(int target) const;

    /** @param[in] target Pane or -1. @return Its brain shader. @since 3.0.0 */
    std::string shaderModeForTarget(int target) const;

    /** @param[in] target Pane or -1. @return Its BEM shader. @since 3.0.0 */
    std::string bemShaderModeForTarget(int target) const;

    /** @param[in] target Pane or -1. @return Its overlay mode. @since 3.0.0 */
    std::string overlayModeForTarget(int target) const;

    /** @param[in] object Object key, e.g. "lh", "bem_head", "sens_meg". @param[in] target Pane or -1. @return Whether it is shown there. @since 3.0.0 */
    bool objectVisibleForTarget(const std::string& object, int target) const;

    /** @param[in] target Pane or -1. @return Whether the MEG field is mapped onto the head there. @since 3.0.0 */
    bool megFieldMapOnHeadForTarget(int target) const;

    /** @param[in] index Pane. @return Whether it is shown. @since 3.0.0 */
    bool isViewportEnabled(int index) const;

    /** @param[in] visible   Whether the FPS and info labels are drawn. @since 3.0.0 */
    void setInfoPanelVisible(bool visible);

    /** @return Whether the menu of camera presets the view draws over a pane is open. @since 3.0.0 */
    bool isPresetMenuOpen() const;

    /** @return Whether the FPS and info labels are drawn. @since 3.0.0 */
    bool isInfoPanelVisible() const
    {
        return m_infoPanelVisible;
    }

    /** @return One view or panes. @since 3.0.0 */
    ViewMode viewMode() const
    {
        return m_viewMode;
    }

    /** @param[in] lhPath Left estimate. @param[in] rhPath Right estimate. @return Whether loading started. @since 3.0.0 */
    bool loadSourceEstimate(const std::filesystem::path& lhPath, const std::filesystem::path& rhPath);

    /**
     * Shows a source estimate on the brain surfaces of the active type as map_source_values() places it and the
     * figures show it: the value of each source on its vertex, that of a cluster of a clustered source space on all
     * vertices of the cluster, spread over the mesh as @p spread chooses.
     *
     * @param[in] stc      The estimate, one row per source of @p src, the sources of its first source space first;
     *                     its vertices, if it names them, are those of the sources.
     * @param[in] src      The source spaces of the estimate, clustered or not.
     * @param[in] spread   How the values spread over the mesh, as in the figures by default.
     *
     * @return Nothing once loading started; ErrorCode::InvalidArgument if the rows are not the sources of @p src (also
     *         when a row names another vertex than its source stands on, @c [placement/vertex-not-in-source-space]),
     *         a source has no vertex on its surface, a brain surface has another number of vertices than its source
     *         space, or ErrorCode::NotFound if there is no brain surface to show it on.
     *
     * @since 3.0.0
     */
    [[nodiscard]] mne::Expected<void> loadSourceEstimate(const mne::SourceEstimate& stc, const mne::SourceSpaces& src,
                                                         const SurfaceSpread& spread = SurfaceSpread::fill_then_smooth(5));

    /**
     * Finishes the loading of a source estimate in progress now: waits for its thread and shows the estimate, with the
     * source_estimate_loaded callback, before it returns rather than on a later frame. A screenshot drawn next shows
     * it.
     *
     * @return Whether a source estimate is loaded.
     *
     * @since 3.0.0
     */
    bool finishSourceEstimateLoading();

    /** @param[in] fifPath Measurement file. @return Whether sensors or digitizers were added to the tree. @since 3.0.0 */
    bool loadSensors(const std::filesystem::path& fifPath);

    /**
     * @return The cardinal points of the last loadSensors() by ident, each with its frame: MRI coordinates when a head
     *         to MRI transform is loaded, else head coordinates.
     *
     * @since 3.0.0
     */
    std::map<int, mne::Position> cardinalFiducials() const;

    /** @param[out] pos Top of the BEM head. @return Whether a BEM head exists. @since 3.0.0 */
    bool bemTopVertexInMri(Eigen::Vector3f& pos) const;

    /** @param[in] dipPath Dipole file. @return Whether dipoles were added to the tree. @since 3.0.0 */
    bool loadDipoles(const std::filesystem::path& dipPath);

    /** @param[in] fwdPath Forward or source space file. @return Whether it was added to the tree. @since 3.0.0 */
    bool loadSourceSpace(const std::filesystem::path& fwdPath);

    /** @param[in] evokedPath Evoked file. @return Names of its evoked sets. @since 3.0.0 */
    static std::vector<std::string> probeEvokedSets(const std::filesystem::path& evokedPath);

    /** @param[in] evokedPath Evoked file. @param[in] aveIndex Set. @return Whether the field was mapped. @since 3.0.0 */
    bool loadSensorField(const std::filesystem::path& evokedPath, int aveIndex = 0);

    /** @param[in] visible   Whether the source space is drawn in the edited pane. @since 3.0.0 */
    void setSourceSpaceVisible(bool visible);

    /** @param[in] transPath Head-to-MRI transform file. @return Whether it was loaded. @since 3.0.0 */
    bool loadTransformation(const std::filesystem::path& transPath);

    //=========================================================================================================
    /**
     * Places the objects in head coordinates (sensors, digitizer points, dipoles, the helmet) in MRI coordinates, as
     * loadTransformation() does with a transform already read, e.g. that of an inverse operator.
     *
     * @param[in] headToMri  The head to MRI transform; one from MRI to head is inverted.
     *
     * @return Whether it was taken: false for a transform between other frames.
     *
     * @since 3.0.0
     */
    bool setTransformation(const mne::Transform& headToMri);

    /** @param[in] index   Sample of the source estimate to show. @since 3.0.0 */
    void setTimePoint(int index);

    /** @param[in] pos   Point in logical pixels; hovers what lies under it. @since 3.0.0 */
    void castRay(const Point& pos);

    /** @return What the last click picked. @since 3.0.0 */
    const PickResult& lastPick() const
    {
        return m_lastPick;
    }

    /** @param[in] name   Colour map of the source estimate. @since 3.0.0 */
    void setSourceColormap(const std::string& name);

    /** @param[in] min Lower. @param[in] mid Middle. @param[in] max Upper threshold. @since 3.0.0 */
    void setSourceThresholds(float min, float mid, float max);

    /** @param[in] index   Sample of the sensor field to show. @since 3.0.0 */
    void setSensorFieldTimePoint(int index);

    /** @param[in] type "MEG" or "EEG". @param[in] visible Shown in the edited pane. @since 3.0.0 */
    void setSensorFieldVisible(const std::string& type, bool visible);

    /** @param[in] type "MEG" or "EEG". @param[in] visible Contours shown in the edited pane. @since 3.0.0 */
    void setSensorFieldContourVisible(const std::string& type, bool visible);

    /** @param[in] useHead   Whether the MEG field is mapped onto the head instead of the helmet. @since 3.0.0 */
    void setMegFieldMapOnHead(bool useHead);

    /** @param[in] name   Colour map of the sensor field. @since 3.0.0 */
    void setSensorFieldColormap(const std::string& name);

    /** @return Sample step of the source estimate in seconds. @since 3.0.0 */
    float stcStep() const;

    /** @return First time of the source estimate in seconds. @since 3.0.0 */
    float stcTmin() const;

    /** @return Samples of the source estimate. @since 3.0.0 */
    int stcNumTimePoints() const;

    /** @param[in] timeSec Time. @return Nearest sample of the sensor field, -1 for none. @since 3.0.0 */
    int closestSensorFieldIndex(float timeSec) const;

    /** @param[in] timeSec Time. @return Nearest sample of the source estimate. @since 3.0.0 */
    int closestStcIndex(float timeSec) const;

    /** Plays the source estimate as a real-time stream. @since 3.0.0 */
    void startRealtimeStreaming();

    /** Stops the source stream. @since 3.0.0 */
    void stopRealtimeStreaming();

    /** @return Whether the source stream runs. @since 3.0.0 */
    bool isRealtimeStreaming() const;

    /** @param[in] matData   One sample of source values for the stream. @since 3.0.0 */
    void pushRealtimeSourceData(const Eigen::VectorXd& matData);

    /** @param[in] msec   Interval of the source stream. @since 3.0.0 */
    void setRealtimeInterval(int msec);

    /** @param[in] enabled   Whether the source stream loops. @since 3.0.0 */
    void setRealtimeLooping(bool enabled);

    /** @param[out] tmin First time. @param[out] tmax Last time. @return Whether a sensor field is loaded. @since 3.0.0 */
    bool sensorFieldTimeRange(float& tmin, float& tmax) const;

    /** @param[in] modality   "MEG" or "EEG"; starts the sensor stream. @since 3.0.0 */
    void startRealtimeSensorStreaming(const std::string& modality = "MEG");

    /** Stops the sensor stream. @since 3.0.0 */
    void stopRealtimeSensorStreaming();

    /** @return Whether the sensor stream runs. @since 3.0.0 */
    bool isRealtimeSensorStreaming() const;

    /** @param[in] vecData   One sample of sensor values for the stream. @since 3.0.0 */
    void pushRealtimeSensorData(const Eigen::VectorXf& vecData);

    /** @param[in] msec   Interval of the sensor stream. @since 3.0.0 */
    void setRealtimeSensorInterval(int msec);

    /** @param[in] enabled   Whether the sensor stream loops. @since 3.0.0 */
    void setRealtimeSensorLooping(bool enabled);

    /** @param[in] numAvr   Samples the sensor stream averages. @since 3.0.0 */
    void setRealtimeSensorAverages(int numAvr);

    /** @param[in] name   Colour map of the sensor stream. @since 3.0.0 */
    void setRealtimeSensorColormap(const std::string& name);

    /** Removes the cortical surfaces (from the tree too). @since 3.0.0 */
    void clearSurfaces();

    /** Removes the BEM surfaces. @since 3.0.0 */
    void clearBem();

    /** Removes the colours of the source estimate, cancels one still loading and stops its stream. @since 3.0.0 */
    void clearSourceEstimate();

    /** Removes the dipoles. @since 3.0.0 */
    void clearDipoles();

    /** Removes the source space. @since 3.0.0 */
    void clearSourceSpace();

    /** Removes sensors, helmet and digitizers. @since 3.0.0 */
    void clearSensors();

    /** @param[in] markers   Live markers; they do not move the camera. @since 3.0.0 */
    void setLiveMarkers(const std::vector<BrainMarker>& markers);

    /** Removes the live markers. @since 3.0.0 */
    void clearLiveMarkers();

    /** @param[in] from Start. @param[in] to End. @param[in] color Colour. @param[in] radius Radius of the ray. @since 3.0.0 */
    void setLiveRay(const Eigen::Vector3f& from, const Eigen::Vector3f& to, Color color, float radius = 0.001f);

    /** Removes the live ray. @since 3.0.0 */
    void clearLiveRay();

    //=========================================================================================================
    /**
     * Draws a probe: its tip, an optional shaft, a glow and, with an orientation, a crosshair and an axis frame.
     *
     * @param[in] tip           Tip position.
     * @param[in] direction     Direction of the shaft from the handle to the tip.
     * @param[in] length        Shaft length; 0 for none.
     * @param[in] color         Colour of tip and shaft.
     * @param[in] glowColor     Colour of the glow around the tip; transparent for none.
     * @param[in] orientation   Orientation of the probe for the crosshair and axes; none for neither.
     *
     * @since 3.0.0
     */
    void setProbeVisualization(const Eigen::Vector3f& tip, const Eigen::Vector3f& direction, float length, Color color,
                               Color glowColor = Color::transparent(), const std::optional<Eigen::Quaternionf>& orientation = std::nullopt);

    /** Removes the probe. @since 3.0.0 */
    void clearProbeVisualization();

    /** @param[in] markers   Static markers. @since 3.0.0 */
    void setStaticMarkers(const std::vector<BrainMarker>& markers);

    /** Removes the static markers. @since 3.0.0 */
    void clearStaticMarkers();

    /** @param[in] center Centre the cameras look at. @param[in] size Size of the region they frame. @since 3.0.0 */
    void setCameraFocusOverride(const Eigen::Vector3f& center, float size);

    /** The cameras frame the scene again. @since 3.0.0 */
    void clearCameraFocusOverride();

    /**
     * Where a point of the scene is drawn in a frame of the view: through the camera of the first pane.
     *
     * @param[in] position      Position in world coordinates, as BrainMarker::position (MRI surface RAS, m).
     * @param[in] pixelWidth    Width of the frame, pixels.
     * @param[in] pixelHeight   Height of the frame, pixels.
     *
     * @return The pixel from the top left, or nothing when the point lies behind the camera.
     *
     * @since 3.0.0
     */
    std::optional<Point> projectToPixel(const Eigen::Vector3f& position, int pixelWidth, int pixelHeight) const;

    /**
     * @param[in] entries   The legend of what the scene shows, drawn bottom left over the panes; empty for none.
     *
     * @since 3.0.0
     */
    void setLegend(std::vector<BrainViewOverlay::LegendEntry> entries);

    /** @return The legend. @since 3.0.0 */
    const std::vector<BrainViewOverlay::LegendEntry>& legend() const
    {
        return m_overlay.legend();
    }

    /** Removes the sensor field and stops the sensor stream. @since 3.0.0 */
    void clearEvoked();

    /** Removes the head-to-MRI transform. @since 3.0.0 */
    void clearTransformation();

    /** Removes the network. @since 3.0.0 */
    void clearNetwork();

    /** Stops loading and every stream. @since 3.0.0 */
    void stopAllStreaming();

    /** @param[in] enabled   Whether the video overlay is drawn once it has a frame. @since 3.0.0 */
    void setVideoOverlayEnabled(bool enabled);

    /** @return Whether the video overlay is enabled. @since 3.0.0 */
    bool isVideoOverlayEnabled() const
    {
        return m_video.enabled;
    }

    /** @param[in] position   Centre of the video frame in world coordinates. @since 3.0.0 */
    void setVideoOverlayFocusPosition(const Eigen::Vector3f& position);

    /** @param[in] dir   Up direction of the frame; zero to derive one. @since 3.0.0 */
    void setVideoOverlayUpHint(const Eigen::Vector3f& dir);

    /** @param[in] meters   Width of the frame, at least 1 mm. @since 3.0.0 */
    void setVideoOverlaySize(float meters);

    /** @param[in] opacity   Opacity, clamped to 0 to 1. @since 3.0.0 */
    void setVideoOverlayOpacity(float opacity);

    /** @param[in] frame   Next video frame, RGBA; an empty image is ignored. @since 3.0.0 */
    void pushVideoOverlayFrame(Image frame);

    /** @param[in] enabled   Whether the overlay follows a depth frame as a decal. @since 3.0.0 */
    void setVideoDepthEnabled(bool enabled);

    /** @param[in] scale   Relief per depth unit, clamped to 0 to 1. @since 3.0.0 */
    void setVideoDepthScale(float scale);

    /** @param[in] steps   Steps of the relief, clamped to 8 to 64. @since 3.0.0 */
    void setVideoDepthSteps(int steps);

    /** @param[in] depthFrame   Next depth frame; an empty image is ignored. @since 3.0.0 */
    void pushVideoDepthFrame(Image depthFrame);

    //=========================================================================================================
    /**
     * Intersects a world ray with the BEM head (even when hidden), else with the visible surfaces.
     *
     * @param[in] origin      Ray origin.
     * @param[in] direction   Ray direction.
     * @param[out] hitPoint   The nearest hit.
     *
     * @return Whether something was hit.
     *
     * @since 3.0.0
     */
    bool intersectWorldRay(const Eigen::Vector3f& origin, const Eigen::Vector3f& direction, Eigen::Vector3f& hitPoint) const;

    /** @param[in] slotIndex Slot 0 to 2. @param[in] slice The slice, outliving the view or replaced first; nullptr empties the slot. @since 3.0.0 */
    void setSlice(int slotIndex, const MRISliceObject* slice);

    /** @param[in] slotIndex Slot 0 to 2. @param[in] visible Whether its slice is drawn. @since 3.0.0 */
    void setSliceVisible(int slotIndex, bool visible);

    /** @param[in] visible   Whether MRI slices are drawn in the edited pane. @since 3.0.0 */
    void setMriSlicesVisible(bool visible);

    /** @param[in] electrodes   Electrodes, outliving the view or replaced first; nullptr for none. @since 3.0.0 */
    void setElectrodes(ElectrodeObject* electrodes);

    /** @param[in] values   Value per contact name; colours contacts and the cortex near them. @since 3.0.0 */
    void setElectrodeValues(const std::map<std::string, float>& values);

    /** @return Surfaces by key ("lh_pial", "bem_head", "sens_surface_meg", ...), for tests and tools. @since 3.0.0 */
    const std::map<std::string, std::shared_ptr<BrainSurface>>& surfaces() const
    {
        return m_surfaces;
    }

    /** @return Number of frames composed. @since 3.0.0 */
    std::int64_t frameCount() const
    {
        return m_framesComposed;
    }

private:
    struct VideoOverlayState
    {
        bool enabled = false;
        Eigen::Vector3f focus = Eigen::Vector3f(0.0f, 0.05f, 0.08f);
        Eigen::Vector3f upHint = Eigen::Vector3f::Zero();
        float size = 0.06f;
        float opacity = 1.0f;
        Image frame;
        std::uint64_t frameRevision = 0;
        bool depthEnabled = false;
        Image depth;
        std::uint64_t depthRevision = 0;
        float depthScale = 0.25f;
        int depthSteps = 32;
    };

    SubView& subViewForTarget(int target);
    const SubView& subViewForTarget(int target) const;
    ViewVisibilityProfile& visibilityProfileForTarget(int target);
    const ViewVisibilityProfile& visibilityProfileForTarget(int target) const;
    void onTreeChanged(const BrainSceneTree::Change& change);
    void insertNode(int id);
    void updateNode(int id, BrainSceneTree::Property property);
    void removeNodeObjects(int id);
    void refreshSensorTransforms();
    Eigen::Matrix4f nodeTransform(int id) const;
    int nodeForSurface(const std::shared_ptr<BrainSurface>& surface) const;
    void removeSurfacesByPrefix(std::initializer_list<std::string_view> prefixes);
    void removeTreeNode(int id);
    std::vector<int> enabledViewportIndices() const;
    void setupInteraction();
    void syncInteraction();
    void cameraChanged();
    void updateOverlayLayout();
    void requestUpdate();
    void markOverlayDirty();
    PixelSize viewSize() const;
    void composeScene(int pixelWidth, int pixelHeight);
    std::vector<BrainScenePane> panes(int pixelWidth, int pixelHeight) const;
    void loadMultiViewSettings();
    void saveMultiViewSettings() const;
    void updateInflatedSurfaceTransforms();
    void updateSceneBounds();
    void onSourceEstimateLoaded(int numTimePoints);
    void onRealtimeColorsAvailable(const std::vector<uint32_t>& colorsLh, const std::vector<uint32_t>& colorsRh);
    void onSensorStreamColorsAvailable(const std::string& surfaceKey, const std::vector<uint32_t>& colors);
    void clicked(Point pos);
    void openPresetMenu(int viewport, Point pos);
    void choosePreset(const std::string& id);
    const TextMetrics& metrics() const;

    Callbacks m_callbacks;               /**< What the view reports. */
    std::shared_ptr<int> m_alive;        /**< Expires with the view, so late worker results are dropped. */
    Dispatcher m_dispatcher;             /**< Hands worker results to the drawing thread while the view lives. */
    SettingsStore* m_settings = nullptr; /**< Persisted pane state; not owned. */
    BrainSceneTree* m_tree = nullptr;    /**< Objects shown; not owned. */
    int m_treeListener = 0;              /**< Listener id on m_tree. */

    BrainFrameComposer m_composer;               /**< Describes the frames. */
    RenderSurfaceSize m_size;                    /**< Size of the surface. */
    ApproximateTextMetrics m_approximateMetrics; /**< Metrics without a host. */
    const TextMetrics* m_metrics = nullptr;      /**< Metrics of the host's font. */
    double m_overlayRatio = 0.0;                 /**< Device pixel ratio of the uploaded overlay. */
    PixelSize m_overlaySize;                     /**< Logical size of the uploaded overlay. */

    std::map<int, std::shared_ptr<BrainSurface>> m_nodeSurfaces;     /**< Tree node -> surface. */
    std::map<int, std::shared_ptr<DipoleObject>> m_nodeDipoles;      /**< Tree node -> dipoles. */
    std::map<std::string, std::shared_ptr<BrainSurface>> m_surfaces; /**< Key -> surface ("lh_pial", "bem_head", ...). */
    std::shared_ptr<BrainSurface> m_activeSurface;                   /**< Surface for statistics. */
    std::string m_activeSurfaceType;                                 /**< Surface type of the edited pane. */
    int m_digitizerKeyCounter = 0;                                   /**< Makes digitizer keys unique. */

    static constexpr int kDefaultViewportCount = 4;      /**< Number of panes. */
    SubView m_singleView;                                /**< Render state of the single view. */
    std::vector<SubView> m_subViews;                     /**< Render state of each pane. */
    std::vector<std::string> m_viewportNames;            /**< Label of each pane turned by setViewportCameraRotation(). */
    int m_visualizationEditTarget = -1;                  /**< Pane the setters act on, -1 for the single view. */
    ShaderMode m_brainShaderMode = ShaderMode::Standard; /**< Brain shader of the edited pane. */
    ShaderMode m_bemShaderMode = ShaderMode::Standard;   /**< BEM shader of the edited pane. */
    VisualizationMode m_currentVisMode = ModeSurface;    /**< Overlay of the edited pane. */
    bool m_lightingEnabled = true;                       /**< Whether surfaces are lit. */

    OrbitCamera m_camera;                  /**< Camera maths. */
    BrainViewInteraction m_interaction;    /**< Pointer, wheel and key handling and the pane layout. */
    SensorFieldMapper m_fieldMapper;       /**< Maps sensor fields onto surfaces. */
    SourceEstimateSession m_sourceSession; /**< Source estimate loading and streaming. */
    SensorStreamSession m_sensorSession;   /**< Real-time sensor streaming. */

    Eigen::Vector3f m_sceneCenter = Eigen::Vector3f::Zero();       /**< Centre of the scene's bounding box. */
    float m_sceneSize = 0.3f;                                      /**< Largest extent of the scene. */
    bool m_cameraFocusOverride = false;                            /**< Whether the cameras frame a given region. */
    Eigen::Vector3f m_cameraFocusCenter = Eigen::Vector3f::Zero(); /**< Centre of that region. */
    float m_cameraFocusSize = 0.3f;                                /**< Size of that region. */
    bool m_autoRotate = false;                                     /**< Whether the cameras turn by themselves. */
    std::int64_t m_lastTick = -1;                                  /**< Time of the last tick while turning. */

    int m_frameCount = 0;                             /**< Frames since the last FPS sample. */
    std::int64_t m_framesComposed = 0;                /**< Frames composed in total. */
    std::chrono::steady_clock::time_point m_fpsStart; /**< Start of the FPS sample. */
    std::int64_t m_cachedVertexCount = 0;             /**< Visible vertices. */
    bool m_vertexCountDirty = true;                   /**< Recount on the next FPS sample. */
    bool m_infoPanelVisible = true;                   /**< Whether FPS and info labels are drawn. */

    std::unique_ptr<DipoleObject> m_dipoles;    /**< Dipoles not from the tree. */
    std::unique_ptr<NetworkObject> m_network;   /**< Connectivity network. */
    std::unique_ptr<PolylineObject> m_headPath; /**< Head movement path. */
    VideoOverlayState m_video;                  /**< Video overlay or decal. */

    static constexpr int kMaxSliceSlots = 3;
    ElectrodeObject* m_electrodes = nullptr;                      /**< Not owned. */
    std::array<const MRISliceObject*, kMaxSliceSlots> m_slices{}; /**< Not owned. */
    std::array<bool, kMaxSliceSlots> m_sliceVisible{true, true, true};

    mne::Transform m_headToMriTrans;                              /**< Head-to-MRI transform. */
    mne::DigPointSet m_cardinalDigPoints;                         /**< Cardinal points of the last loadSensors(). */
    bool m_applySensorTrans = true;                               /**< Whether head objects are moved to MRI. */
    std::filesystem::path m_megHelmetOverridePath;                /**< Helmet surface instead of the system's. */
    Eigen::Matrix4f m_devHeadTrans = Eigen::Matrix4f::Identity(); /**< Device-to-head transform of the last loadSensors(). */
    bool m_hasDevHead = false;                                    /**< Whether it exists. */
    bool m_dipolesVisible = true;                                 /**< Whether dipoles are drawn in the edited pane. */
    bool m_networkVisible = false;                                /**< Whether the network is drawn in the edited pane. */

    int m_hoveredNode = -1;                                            /**< Tree node under the pointer. */
    int m_hoveredIndex = -1;                                           /**< Vertex or dipole under the pointer. */
    std::string m_hoveredRegion;                                       /**< Name under the pointer. */
    std::string m_hoveredSurfaceKey;                                   /**< Helmet key under the pointer. */
    std::shared_ptr<BrainSurface> m_pointerSurface;                    /**< Sphere at the hit point. */
    Eigen::Vector3f m_lastIntersectionPoint = Eigen::Vector3f::Zero(); /**< Last hit. */
    bool m_hasIntersection = false;                                    /**< Whether the last ray hit. */
    PickResult m_hoverPick;                                            /**< What the last ray hit. */
    PickResult m_lastPick;                                             /**< What the last click picked. */

    ViewMode m_viewMode = SingleView;    /**< One view or panes. */
    int m_viewCount = 1;                 /**< Number of panes. */
    BrainViewOverlay m_overlay;          /**< Labels and separators, in logical pixels. */
    PopupMenu m_presetMenu;              /**< Camera presets of a pane, drawn over the scene by the view itself. */
    int m_presetMenuViewport = -1;       /**< Pane the preset menu belongs to. */
    bool m_presetMenuHasPointer = false; /**< The menu took a press whose release is still to come. */
    Theme m_theme = Theme::dark();       /**< Tokens of the preset menu. */
    bool m_overlayDirty = true;          /**< Lay out and upload the overlay again. */
    bool m_inFrame = false;              /**< True while a frame is composed. */
};

} // namespace mne::viz

#endif // VIZ_BRAIN_SCENE_VIEW_H
