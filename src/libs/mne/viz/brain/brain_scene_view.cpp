//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrainSceneView definition: scene wiring to the BrainSceneTree, camera interaction, picking, overlay and
 *           frame description. Ported from BrainViewCore and RayPicker of mne_viz_qt.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_view.h"

#include "brain_data_loader.h"
#include "brainsurface.h"
#include "dipoleobject.h"
#include "electrodeobject.h"
#include "meshfactory.h"
#include "mri_slice_object.h"
#include "networkobject.h"
#include "polylineobject.h"
#include "surfacekeys.h"
#include <mne/viz/figures/canvas.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/host/settings_store.h>
#include <mne/viz/views/ray_picking.h>

#include <mne/base/log.h>
#include <mne/base/placement_issue.h>
#include <mne/base/raster_image.h>
#include <mne/base/string_utils.h>
#include <mne/connectivity/network/connectivity_network.h>
#include <mne/core/evoked_set.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/inv/dipole_fit/dipole.h>
#include <mne/inv/source_estimate.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <ctime>
#include <format>
#include <limits>
#include <set>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

BrainViewOverlay::Item to_overlay_item(BrainSceneView::OverlayItem item)
{
    switch (item) {
        case BrainSceneView::FpsLabel:
            return BrainViewOverlay::Item::FpsLabel;
        case BrainSceneView::SingleViewInfoLabel:
            return BrainViewOverlay::Item::SingleViewInfoLabel;
        case BrainSceneView::RegionLabel:
            return BrainViewOverlay::Item::RegionLabel;
        case BrainSceneView::ViewportNameLabel:
            return BrainViewOverlay::Item::ViewportNameLabel;
        case BrainSceneView::ViewportInfoLabel:
            return BrainViewOverlay::Item::ViewportInfoLabel;
        case BrainSceneView::VerticalSeparator:
            return BrainViewOverlay::Item::VerticalSeparator;
        case BrainSceneView::HorizontalSeparator:
            break;
    }
    return BrainViewOverlay::Item::HorizontalSeparator;
}

std::string capitalized(std::string text)
{
    if (!text.empty()) {
        text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    }
    return text;
}

/** What a ray hit in the scene. */
struct SceneHit
{
    bool hit = false;                                /**< Whether something was hit. */
    float distance = 0.0f;                           /**< Distance along the ray. */
    Eigen::Vector3f point = Eigen::Vector3f::Zero(); /**< Hit point. */
    int node = -1;                                   /**< Tree node of the hit object, or -1. */
    std::string surfaceKey;                          /**< Key of the hit surface. */
    int vertexIndex = -1;                            /**< Vertex or dipole index. */
    bool isDipole = false;                           /**< Whether a dipole was hit. */
    std::string regionName;                          /**< Annotation label at the vertex. */
    int regionId = -1;                               /**< Annotation label id. */
    int slice = -1;                                  /**< Slot of the hit MRI slice, or -1. */
};

constexpr std::array<const char*, 15> kProbeKeys = {"dig_probe_shaft", "dig_probe_tip", "dig_probe_tipglow", "dig_probe_axis_x",
                                                    "dig_probe_axis_y", "dig_probe_axis_z", "dig_probe_axis_x_tip", "dig_probe_axis_y_tip",
                                                    "dig_probe_axis_z_tip", "dig_probe_axis_xn_tip", "dig_probe_axis_yn_tip", "dig_probe_axis_zn_tip",
                                                    "dig_probe_cross_x", "dig_probe_cross_y", "dig_probe_cross_z"};

/** Write @p image as an opaque PNG. */
bool write_png(const Image& image, const std::filesystem::path& path)
{
    if (image.width <= 0 || image.height <= 0) {
        return false;
    }
    mne::RasterImage rgb(image.width, image.height, mne::RGB{0, 0, 0});
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = image.pixel(x, y);
            rgb.blend_pixel(x, y, mne::RGB{c.r, c.g, c.b}, c.a);
        }
    }
    std::error_code error;
    const std::filesystem::path directory = std::filesystem::absolute(path, error).parent_path();
    std::filesystem::create_directories(directory, error);
    return std::filesystem::is_directory(directory, error) && rgb.save_png(path).has_value();
}

/** Runs the tasks of @p inner only while @p alive exists, on the thread @p inner runs them on. */
Dispatcher guarded(Dispatcher inner, const std::shared_ptr<int>& alive)
{
    return [dispatch = std::move(inner), weak = std::weak_ptr<int>(alive)](std::function<void()> task) {
        dispatch([weak, work = std::move(task)]() {
            if (weak.lock()) {
                work();
            }
        });
    };
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BrainSceneView::BrainSceneView(Dispatcher dispatcher, SettingsStore* settings)
: m_alive(std::make_shared<int>(0))
, m_dispatcher(guarded(std::move(dispatcher), m_alive))
, m_settings(settings)
, m_sourceSession(m_dispatcher)
, m_sensorSession(m_dispatcher)
{
    m_fpsStart = std::chrono::steady_clock::now();

    m_subViews.resize(kDefaultViewportCount);
    for (int i = 0; i < kDefaultViewportCount; ++i) {
        m_subViews[static_cast<std::size_t>(i)] = SubView::defaultForIndex(i);
    }
    m_overlay.set_viewport_count(kDefaultViewportCount);
    setupInteraction();

    loadMultiViewSettings();
    updateOverlayLayout();

    // A small translucent sphere marks the hit point
    m_pointerSurface = MeshFactory::createSphere(Eigen::Vector3f::Zero(), 0.002f, Color{200, 255, 255, 160});

    m_sourceSession.setLoadedCallback([this](int numTimePoints) { onSourceEstimateLoaded(numTimePoints); });
    m_sourceSession.setThresholdsUpdatedCallback([this](float min, float mid, float max) {
        if (m_callbacks.source_thresholds_updated) {
            m_callbacks.source_thresholds_updated(min, mid, max);
        }
    });
    m_sourceSession.setTimePointChangedCallback([this](int index, float time) {
        if (m_callbacks.time_point_changed) {
            m_callbacks.time_point_changed(index, time);
        }
    });
    m_sourceSession.setLoadingProgressCallback([this](int percent, const std::string& message) {
        if (m_callbacks.stc_loading_progress) {
            m_callbacks.stc_loading_progress(percent, message);
        }
    });
    m_sourceSession.setRealtimeColorsAvailableCallback(
        [this](const std::vector<uint32_t>& colorsLh, const std::vector<uint32_t>& colorsRh) { onRealtimeColorsAvailable(colorsLh, colorsRh); });
    m_sensorSession.setColorsAvailableCallback(
        [this](const std::string& surfaceKey, const std::vector<uint32_t>& colors) { onSensorStreamColorsAvailable(surfaceKey, colors); });
}

//=============================================================================================================

BrainSceneView::~BrainSceneView()
{
    // Workers may still deliver; their results must not reach a half-destroyed view. The loading thread is joined
    // before the callbacks go: a dispatcher that runs its results on that thread reads them there.
    m_alive.reset();
    stopAllStreaming();
    m_sourceSession.setLoadedCallback({});
    m_sourceSession.setThresholdsUpdatedCallback({});
    m_sourceSession.setTimePointChangedCallback({});
    m_sourceSession.setLoadingProgressCallback({});
    m_sourceSession.setRealtimeColorsAvailableCallback({});
    m_sensorSession.setColorsAvailableCallback({});
    if (m_tree) {
        m_tree->removeListener(m_treeListener);
    }
    saveMultiViewSettings();
}

//=============================================================================================================

void BrainSceneView::attach(RenderSurface* surface)
{
    RenderSurfaceClient::attach(surface);
    markOverlayDirty();
}

//=============================================================================================================

void BrainSceneView::resize(const RenderSurfaceSize& size)
{
    m_size = size;
    updateOverlayLayout();
}

//=============================================================================================================

bool BrainSceneView::handle_pointer(const PointerEvent& event)
{
    // The open preset menu takes the pointer; a press outside closes it, and the panes see nothing of that press
    // until its release
    if (m_presetMenu.is_open()) {
        const std::string chosen = m_presetMenu.handle_pointer(event);
        markOverlayDirty();
        requestUpdate();
        m_presetMenuHasPointer = event.type == PointerEvent::Type::Press && event.buttons != MouseButtons::None;
        if (!chosen.empty()) {
            choosePreset(chosen);
            return true;
        }
        if (m_presetMenu.is_open() || event.type != PointerEvent::Type::Move) {
            return true;
        }
    } else if (m_presetMenuHasPointer) {
        m_presetMenuHasPointer = event.type != PointerEvent::Type::Release;
        return true;
    }
    syncInteraction();
    return m_interaction.handle_pointer(event);
}

//=============================================================================================================

bool BrainSceneView::handle_wheel(const WheelEvent& event)
{
    if (m_presetMenu.is_open() && m_presetMenu.handle_wheel(event)) {
        markOverlayDirty();
        requestUpdate();
        return true;
    }
    syncInteraction();
    m_interaction.handle_wheel(event);
    return true;
}

//=============================================================================================================

bool BrainSceneView::handle_key(const KeyEvent& event)
{
    if (m_presetMenu.is_open()) {
        const std::string chosen = m_presetMenu.handle_key(event);
        markOverlayDirty();
        requestUpdate();
        if (!chosen.empty()) {
            choosePreset(chosen);
        }
        return true;
    }
    syncInteraction();
    return m_interaction.handle_key(event);
}

//=============================================================================================================

bool BrainSceneView::tick(std::int64_t now_ms)
{
    if (!m_autoRotate) {
        m_lastTick = -1;
        return false;
    }
    // Turn the cameras, not the objects, so every object keeps its coregistration: 2 degrees per 33 ms
    if (m_lastTick >= 0 && now_ms > m_lastTick) {
        syncInteraction();
        m_interaction.orbit_perspective_views(2.0 * static_cast<double>(now_ms - m_lastTick) / 33.0, 0.0);
    }
    m_lastTick = now_ms;
    return true;
}

//=============================================================================================================

void BrainSceneView::set_text_metrics(const TextMetrics* metrics)
{
    m_metrics = metrics;
    updateOverlayLayout();
}

//=============================================================================================================

const TextMetrics& BrainSceneView::metrics() const
{
    return m_metrics ? *m_metrics : m_approximateMetrics;
}

//=============================================================================================================

void BrainSceneView::requestUpdate()
{
    if (surface()) {
        surface()->request_update();
    }
}

//=============================================================================================================

void BrainSceneView::markOverlayDirty()
{
    m_overlayDirty = true;
    // Labels change while a frame is composed (FPS, pane info); that frame already draws them
    if (!m_inFrame) {
        requestUpdate();
    }
}

//=============================================================================================================

PixelSize BrainSceneView::viewSize() const
{
    return {m_size.width, m_size.height};
}

//=============================================================================================================

void BrainSceneView::setupInteraction()
{
    std::vector<PaneCamera*> paneCameras;
    paneCameras.reserve(m_subViews.size());
    for (SubView& subView : m_subViews) {
        paneCameras.push_back(&subView);
    }
    m_interaction.attach_cameras(&m_singleView, std::move(paneCameras));

    BrainViewInteraction::Effects effects;
    effects.redraw = [this] {
        cameraChanged();
    };
    effects.layout_changed = [this] {
        updateOverlayLayout();
        cameraChanged();
    };
    effects.settings_changed = [this] {
        saveMultiViewSettings();
    };
    effects.cursor_changed = [this](CursorShape shape) {
        if (surface()) {
            surface()->set_cursor(shape);
        }
    };
    effects.viewport_selected = [this](int viewport) {
        if (viewport != m_visualizationEditTarget) {
            setVisualizationEditTarget(viewport);
        }
    };
    effects.hits_viewport_label = [this](int viewport, Point pos) {
        const BrainViewOverlay::Label* name = m_overlay.item(BrainViewOverlay::Item::ViewportNameLabel, viewport);
        return name && name->visible && name->geometry.contains(pos);
    };
    effects.preset_menu_requested = [this](int viewport, Point pos) {
        openPresetMenu(viewport, pos);
    };
    effects.hovered = [this](Point pos) {
        castRay(pos);
    };
    effects.clicked = [this](Point pos) {
        clicked(pos);
    };
    effects.double_clicked = [this](Point pos) {
        castRay(pos);
        if (m_hasIntersection) {
            if (m_callbacks.surface_point_double_clicked) {
                m_callbacks.surface_point_double_clicked(m_lastIntersectionPoint);
            }
            return true;
        }
        return false;
    };
    effects.snapshot_requested = [this] {
        saveSnapshot();
    };
    m_interaction.set_effects(std::move(effects));
}

//=============================================================================================================

void BrainSceneView::syncInteraction()
{
    m_interaction.set_view_size(viewSize());
    m_interaction.set_panes(m_viewMode == MultiView, enabledViewportIndices());
    m_interaction.set_scene_size(m_sceneSize);
}

//=============================================================================================================

void BrainSceneView::cameraChanged()
{
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::openPresetMenu(int viewport, Point pos)
{
    if (viewport < 0 || viewport >= kDefaultViewportCount) {
        return;
    }
    if (m_callbacks.preset_menu_requested) {
        m_callbacks.preset_menu_requested(viewport, pos);
        return;
    }
    // The view draws the menu itself, so it looks and works the same in every host: the presets with the pane's
    // checked, the bottom views after a separator, below the pane's name
    const int current = viewportCameraPreset(viewport);
    std::vector<MenuItemDescription> items;
    for (int preset = 0; preset < view_preset_count; ++preset) {
        if (preset == 4) {
            MenuItemDescription separator;
            separator.separator = true;
            items.push_back(std::move(separator));
        }
        MenuItemDescription item;
        item.id = std::to_string(preset);
        item.label = std::string(view_preset_name(preset));
        item.checkable = true;
        item.checked = preset == current;
        items.push_back(std::move(item));
    }
    const BrainViewOverlay::Label* name = m_overlay.item(BrainViewOverlay::Item::ViewportNameLabel, viewport);
    const Rect anchor = name ? name->geometry.to_rect() : Rect{pos.x, pos.y, 1.0, 1.0};
    const PixelSize size = viewSize();
    m_presetMenu.open(items, anchor, Rect{0.0, 0.0, static_cast<double>(size.width), static_cast<double>(size.height)}, m_theme, metrics());
    m_presetMenuViewport = viewport;
    markOverlayDirty();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::choosePreset(const std::string& id)
{
    int preset = 0;
    const auto [end, error] = std::from_chars(id.data(), id.data() + id.size(), preset);
    if (error == std::errc() && end == id.data() + id.size() && m_presetMenuViewport >= 0) {
        setViewportCameraPreset(m_presetMenuViewport, preset);
    }
}

//=============================================================================================================

bool BrainSceneView::isPresetMenuOpen() const
{
    return m_presetMenu.is_open();
}

//=============================================================================================================

void BrainSceneView::clicked(Point pos)
{
    castRay(pos);
    m_lastPick = m_hoverPick;
    if (m_lastPick.kind == PickKind::ElectrodeContact) {
        if (m_callbacks.electrode_contact_clicked) {
            m_callbacks.electrode_contact_clicked(m_lastPick.label, m_lastPick.world);
        }
    } else if (m_hasIntersection && m_callbacks.surface_point_clicked) {
        m_callbacks.surface_point_clicked(m_lastIntersectionPoint);
    }
    if (m_callbacks.picked) {
        m_callbacks.picked(m_lastPick);
    }
}

//=============================================================================================================
// Tree
//=============================================================================================================

void BrainSceneView::setTree(BrainSceneTree* tree)
{
    if (tree == m_tree) {
        return;
    }
    if (m_tree) {
        m_tree->removeListener(m_treeListener);
        for (const auto& [node, surface] : m_nodeSurfaces) {
            for (auto it = m_surfaces.begin(); it != m_surfaces.end();) {
                it = (it->second == surface) ? m_surfaces.erase(it) : std::next(it);
            }
        }
        m_nodeSurfaces.clear();
        m_nodeDipoles.clear();
        m_hoveredNode = -1;
        m_activeSurface.reset();
    }
    m_tree = tree;
    if (m_tree) {
        m_treeListener = m_tree->addListener([this](const BrainSceneTree::Change& change) { onTreeChanged(change); });
        for (const int root : m_tree->children(-1)) {
            insertNode(root);
        }
        updateInflatedSurfaceTransforms();
    }
    updateSceneBounds();
    m_vertexCountDirty = true;
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::onTreeChanged(const BrainSceneTree::Change& change)
{
    switch (change.type) {
        case BrainSceneTree::Change::Type::Inserted:
            insertNode(change.id);
            if (m_tree->node(change.id).kind == BrainSceneTree::Kind::Surface && (m_tree->text(change.id) == "inflated" || m_tree->text(change.id) == "sphere")) {
                updateInflatedSurfaceTransforms();
            }
            break;
        case BrainSceneTree::Change::Type::Changed:
            updateNode(change.id, change.property);
            break;
        case BrainSceneTree::Change::Type::Removed:
            removeNodeObjects(change.id);
            break;
    }
    updateSceneBounds();
    m_vertexCountDirty = true;
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::insertNode(int id)
{
    using Kind = BrainSceneTree::Kind;
    const BrainSceneTree::Node& node = m_tree->node(id);
    const int parent = m_tree->parent(id);
    const std::string parentText = parent >= 0 ? m_tree->text(parent) : std::string();
    const std::string& text = m_tree->text(id);

    switch (node.kind) {
        case Kind::Surface: {
            const auto& data = std::get<BrainSceneTree::SurfaceData>(node.payload);
            auto surface = std::make_shared<BrainSurface>();
            surface->fromSurface(*data.surface);
            if (parentText == "lh") {
                surface->setHemi(0);
            } else if (parentText == "rh") {
                surface->setHemi(1);
            }
            surface->setVisible(node.visible);
            surface->setTissueType(BrainSurface::TissueBrain);
            if (data.annotation && !data.annotation->empty()) {
                surface->addAnnotation(*data.annotation);
            }
            m_nodeSurfaces[id] = surface;
            // Keys "<hemi>_<type>", e.g. "lh_pial"
            m_surfaces[parentText.empty() ? text : parentText + "_" + text] = surface;
            if (!m_activeSurface) {
                m_activeSurface = surface;
                m_activeSurfaceType = text;
            }
            break;
        }
        case Kind::BEM: {
            const auto& bem = std::get<std::shared_ptr<const mne::BEMSurface>>(node.payload);
            auto surface = std::make_shared<BrainSurface>();
            // The head carries the EEG field (and the MEG field on the scalp)
            surface->fromBemSurface(*bem, m_tree->effectiveColor(id), bem->id == FIFFV_BEM_SURF_ID_HEAD ? SensorFieldMapper::kMinFieldVertices : 0);
            surface->setVisible(node.visible);
            // A known compartment is keyed by its BEM id, whatever the node is called, so that several surfaces named
            // alike do not replace each other and setBemVisible() reaches them
            std::string compartment = text;
            switch (bem->id) {
                case FIFFV_BEM_SURF_ID_HEAD:
                    compartment = "head";
                    break;
                case FIFFV_BEM_SURF_ID_SKULL:
                    compartment = "outer_skull";
                    break;
                case FIFFV_BEM_SURF_ID_BRAIN:
                    compartment = "inner_skull";
                    break;
                default:
                    break;
            }
            std::string name = compartment;
            std::ranges::transform(name, name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (name.contains("head") || name.contains("skin") || name.contains("scalp")) {
                surface->setTissueType(BrainSurface::TissueSkin);
            } else if (name.contains("inner") && name.contains("skull")) {
                surface->setTissueType(BrainSurface::TissueInnerSkull);
            } else if (name.contains("skull")) {
                surface->setTissueType(BrainSurface::TissueOuterSkull);
            } else if (name.contains("brain")) {
                surface->setTissueType(BrainSurface::TissueBrain);
            }
            m_nodeSurfaces[id] = surface;
            m_surfaces["bem_" + compartment] = surface;
            break;
        }
        case Kind::Sensor: {
            const auto& data = std::get<BrainSceneTree::SensorData>(node.payload);
            const Color color = m_tree->effectiveColor(id);
            std::shared_ptr<BrainSurface> surface;
            if (parentText.contains("MEG/Grad") && data.orientation) {
                surface = MeshFactory::createBarbell(data.position, *data.orientation, color, data.scale);
            } else if (parentText.contains("MEG/Mag") && data.orientation) {
                surface = MeshFactory::createPlate(data.position, *data.orientation, color, data.scale);
            } else {
                surface = MeshFactory::createSphere(data.position, data.scale, color);
            }
            surface->setVisible(node.visible);
            m_nodeSurfaces[id] = surface;
            m_surfaces[std::format("{}{}_{}", surface_keys::sensor_parent_to_key_prefix(parentText), text, id)] = surface;
            break;
        }
        case Kind::Dipoles: {
            auto dipoles = std::make_shared<DipoleObject>();
            dipoles->load(*std::get<std::shared_ptr<const mne::Dipole>>(node.payload));
            dipoles->setVisible(node.visible);
            m_nodeDipoles[id] = dipoles;
            break;
        }
        case Kind::SourceSpace:
        case Kind::Digitizer: {
            const auto& points = std::get<BrainSceneTree::PointData>(node.payload);
            if (points.positions.empty()) {
                break;
            }
            auto surface = MeshFactory::createBatchedSpheres(points.positions, points.scale, m_tree->effectiveColor(id));
            surface->setVisible(node.visible);
            m_nodeSurfaces[id] = surface;
            if (node.kind == Kind::SourceSpace) {
                m_surfaces["srcsp_" + text] = surface;
                break;
            }
            // Visibility matches digitizer keys by the prefix "dig_<kind>"; the counter keeps the keys unique
            static constexpr std::array<const char*, 4> kKinds = {"cardinal", "hpi", "eeg", "extra"};
            m_surfaces[std::format("dig_{}_{}", kKinds[static_cast<std::size_t>(points.kind)], m_digitizerKeyCounter++)] = surface;
            break;
        }
        case Kind::Group:
        case Kind::Network:
            break;
    }

    if (const auto surface = m_nodeSurfaces.find(id); surface != m_nodeSurfaces.end()) {
        surface->second->applyTransform(nodeTransform(id));
    }
    if (const auto dipoles = m_nodeDipoles.find(id); dipoles != m_nodeDipoles.end()) {
        dipoles->second->applyTransform(nodeTransform(id));
    }
    for (const int child : m_tree->children(id)) {
        insertNode(child);
    }
}

//=============================================================================================================

void BrainSceneView::updateNode(int id, BrainSceneTree::Property property)
{
    const BrainSceneTree::Node& node = m_tree->node(id);
    if (const auto it = m_nodeSurfaces.find(id); it != m_nodeSurfaces.end()) {
        BrainSurface& surface = *it->second;
        switch (property) {
            case BrainSceneTree::Property::Visible:
                surface.setVisible(node.visible);
                break;
            case BrainSceneTree::Property::Color:
                surface.setColor(m_tree->effectiveColor(id));
                break;
            case BrainSceneTree::Property::Transform:
                surface.applyTransform(nodeTransform(id));
                if (node.kind == BrainSceneTree::Kind::Surface && (m_tree->text(id) == "inflated" || m_tree->text(id) == "sphere")) {
                    updateInflatedSurfaceTransforms();
                }
                break;
            case BrainSceneTree::Property::Annotation:
                if (const auto* data = std::get_if<BrainSceneTree::SurfaceData>(&node.payload); data && data->annotation && !data->annotation->empty()) {
                    surface.addAnnotation(*data->annotation);
                }
                break;
        }
    }
    if (const auto it = m_nodeDipoles.find(id); it != m_nodeDipoles.end()) {
        if (property == BrainSceneTree::Property::Visible) {
            it->second->setVisible(node.visible);
        } else if (property == BrainSceneTree::Property::Transform) {
            it->second->applyTransform(nodeTransform(id));
        }
    }
}

//=============================================================================================================

void BrainSceneView::removeNodeObjects(int id)
{
    for (const int child : m_tree->children(id)) {
        removeNodeObjects(child);
    }
    if (const auto it = m_nodeSurfaces.find(id); it != m_nodeSurfaces.end()) {
        for (auto surface = m_surfaces.begin(); surface != m_surfaces.end();) {
            surface = (surface->second == it->second) ? m_surfaces.erase(surface) : std::next(surface);
        }
        if (m_activeSurface == it->second) {
            m_activeSurface.reset();
        }
        m_nodeSurfaces.erase(it);
    }
    m_nodeDipoles.erase(id);
    if (m_hoveredNode == id) {
        m_hoveredNode = -1;
    }
}

//=============================================================================================================

void BrainSceneView::removeTreeNode(int id)
{
    if (!m_tree || !m_tree->contains(id)) {
        return;
    }
    // Groups left empty go with their last child
    int parent = m_tree->parent(id);
    m_tree->remove(id);
    while (parent >= 0 && m_tree->contains(parent) && m_tree->children(parent).empty() && m_tree->node(parent).kind == BrainSceneTree::Kind::Group) {
        const int next = m_tree->parent(parent);
        m_tree->remove(parent);
        parent = next;
    }
}

//=============================================================================================================

int BrainSceneView::nodeForSurface(const std::shared_ptr<BrainSurface>& surface) const
{
    const auto it = std::ranges::find_if(m_nodeSurfaces, [&](const auto& entry) { return entry.second == surface; });
    return it == m_nodeSurfaces.end() ? -1 : it->first;
}

//=============================================================================================================

Eigen::Matrix4f BrainSceneView::nodeTransform(int id) const
{
    if (!m_tree || !m_tree->contains(id)) {
        return Eigen::Matrix4f::Identity();
    }
    const BrainSceneTree::Node& node = m_tree->node(id);
    Eigen::Matrix4f transform = node.transform;
    // Objects in head coordinates (sensors, digitizer points, dipoles) move to MRI with the head to MRI transform
    const bool inHead = node.frame == FIFFV_COORD_HEAD;
    if (inHead && m_applySensorTrans && !m_headToMriTrans.empty()) {
        transform = m_headToMriTrans.trans * transform;
    }
    return transform;
}

//=============================================================================================================

void BrainSceneView::setInitialCameraRotation(const Eigen::Quaternionf& rotation)
{
    m_singleView.rotation = rotation;
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

Eigen::Quaternionf BrainSceneView::cameraRotation() const
{
    return m_singleView.rotation;
}

//=============================================================================================================

float BrainSceneView::zoomForTarget(int target) const
{
    return subViewForTarget(target).zoom;
}

//=============================================================================================================
// Render state of the panes
//=============================================================================================================

void BrainSceneView::setActiveSurface(const std::string& type)
{
    SubView& pane = subViewForTarget(m_visualizationEditTarget);
    if (pane.surfaceType != type) {
        pane.surfaceType = type;
        updateInflatedSurfaceTransforms();
    }
    m_activeSurfaceType = type;
    if (const auto lh = m_surfaces.find("lh_" + type); lh != m_surfaces.end()) {
        m_activeSurface = lh->second;
    } else if (const auto rh = m_surfaces.find("rh_" + type); rh != m_surfaces.end()) {
        m_activeSurface = rh->second;
    }
    saveMultiViewSettings();
    updateSceneBounds();
    m_vertexCountDirty = true;
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::updateSceneBounds()
{
    Eigen::Vector3f min = Eigen::Vector3f::Constant(std::numeric_limits<float>::max());
    Eigen::Vector3f max = Eigen::Vector3f::Constant(std::numeric_limits<float>::lowest());
    bool hasContent = false;
    for (const auto& [key, surface] : m_surfaces) {
        if (surface && surface->isVisible()) {
            Eigen::Vector3f sMin;
            Eigen::Vector3f sMax;
            surface->boundingBox(sMin, sMax);
            min = min.cwiseMin(sMin);
            max = max.cwiseMax(sMax);
            hasContent = true;
        }
    }
    for (const auto& [node, dipoles] : m_nodeDipoles) {
        Eigen::Vector3f dMin;
        Eigen::Vector3f dMax;
        if (dipoles->isVisible() && dipoles->boundingBox(dMin, dMax)) {
            min = min.cwiseMin(dMin);
            max = max.cwiseMax(dMax);
            hasContent = true;
        }
    }
    if (hasContent) {
        m_sceneCenter = (min + max) * 0.5f;
        m_sceneSize = (max - min).maxCoeff();
        if (m_sceneSize < 0.01f) {
            m_sceneSize = 0.3f;
        }
    } else {
        m_sceneCenter = Eigen::Vector3f::Zero();
        m_sceneSize = 0.3f;
    }
}

//=============================================================================================================

void BrainSceneView::setShaderMode(const std::string& modeName)
{
    const ShaderMode mode = shader_mode_from_name(modeName);
    subViewForTarget(m_visualizationEditTarget).brainShader = mode;
    m_brainShaderMode = mode;
    saveMultiViewSettings();
    requestUpdate();
    if (m_callbacks.shader_mode_changed) {
        m_callbacks.shader_mode_changed(shader_mode_name(mode));
    }
}

//=============================================================================================================

void BrainSceneView::setVisualizationEditTarget(int target)
{
    const int prev = m_visualizationEditTarget;
    m_visualizationEditTarget = normalized_visualization_target(target, static_cast<int>(m_subViews.size()) - 1);

    const SubView& sv = subViewForTarget(m_visualizationEditTarget);
    m_activeSurfaceType = sv.surfaceType;
    m_brainShaderMode = sv.brainShader;
    m_bemShaderMode = sv.bemShader;
    m_currentVisMode = sv.overlayMode;
    const ViewVisibilityProfile& visibility = sv.visibility;

    const bool remapMegSurface = (m_fieldMapper.megFieldMapOnHead() != visibility.megFieldMapOnHead);
    m_fieldMapper.setMegFieldMapOnHead(visibility.megFieldMapOnHead);
    m_dipolesVisible = visibility.dipoles;
    m_networkVisible = visibility.network;

    // The overlay mode of each pane is a uniform of its draws, so the surfaces keep their colour channels
    if (m_fieldMapper.isLoaded()) {
        if (remapMegSurface) {
            m_fieldMapper.buildMapping(m_surfaces, m_headToMriTrans, m_applySensorTrans);
        }
        m_fieldMapper.apply(m_surfaces, m_singleView, m_subViews);
    }

    updateOverlayLayout();
    saveMultiViewSettings();

    if (prev != m_visualizationEditTarget && m_callbacks.visualization_edit_target_changed) {
        m_callbacks.visualization_edit_target_changed(m_visualizationEditTarget);
    }
}

//=============================================================================================================

std::string BrainSceneView::activeSurfaceForTarget(int target) const
{
    return subViewForTarget(target).surfaceType;
}

//=============================================================================================================

std::string BrainSceneView::shaderModeForTarget(int target) const
{
    return shader_mode_name(subViewForTarget(target).brainShader);
}

//=============================================================================================================

std::string BrainSceneView::bemShaderModeForTarget(int target) const
{
    return shader_mode_name(subViewForTarget(target).bemShader);
}

//=============================================================================================================

std::string BrainSceneView::overlayModeForTarget(int target) const
{
    return visualization_mode_name(subViewForTarget(target).overlayMode);
}

//=============================================================================================================

ViewVisibilityProfile& BrainSceneView::visibilityProfileForTarget(int target)
{
    return subViewForTarget(target).visibility;
}

//=============================================================================================================

const ViewVisibilityProfile& BrainSceneView::visibilityProfileForTarget(int target) const
{
    return subViewForTarget(target).visibility;
}

//=============================================================================================================

SubView& BrainSceneView::subViewForTarget(int target)
{
    const int normalized = normalized_visualization_target(target, static_cast<int>(m_subViews.size()) - 1);
    return (normalized < 0) ? m_singleView : m_subViews[static_cast<std::size_t>(normalized)];
}

//=============================================================================================================

const SubView& BrainSceneView::subViewForTarget(int target) const
{
    const int normalized = normalized_visualization_target(target, static_cast<int>(m_subViews.size()) - 1);
    return (normalized < 0) ? m_singleView : m_subViews[static_cast<std::size_t>(normalized)];
}

//=============================================================================================================

bool BrainSceneView::objectVisibleForTarget(const std::string& object, int target) const
{
    return visibilityProfileForTarget(target).isObjectVisible(object);
}

//=============================================================================================================

bool BrainSceneView::megFieldMapOnHeadForTarget(int target) const
{
    return visibilityProfileForTarget(target).megFieldMapOnHead;
}

//=============================================================================================================

void BrainSceneView::updateInflatedSurfaceTransforms()
{
    // The inflated hemispheres and the spheres overlap; while one of them is shown, they move apart with a 5 mm gap
    for (const char* type : {"inflated", "sphere"}) {
        const bool shown = (m_singleView.surfaceType == type) || std::ranges::any_of(m_subViews, [type](const SubView& sv) { return sv.surfaceType == type; });
        const auto lhIt = m_surfaces.find(std::string("lh_") + type);
        const auto rhIt = m_surfaces.find(std::string("rh_") + type);
        if (lhIt == m_surfaces.end() || rhIt == m_surfaces.end()) {
            continue;
        }
        const std::shared_ptr<BrainSurface> lhSurf = lhIt->second;
        const std::shared_ptr<BrainSurface> rhSurf = rhIt->second;
        lhSurf->applyTransform(nodeTransform(nodeForSurface(lhSurf)));
        rhSurf->applyTransform(nodeTransform(nodeForSurface(rhSurf)));
        if (!shown) {
            continue;
        }
        constexpr float kGap = 0.005f;
        lhSurf->translateX(-kGap / 2.0f - lhSurf->maxX());
        rhSurf->translateX(kGap / 2.0f - rhSurf->minX());
    }
}

//=============================================================================================================

void BrainSceneView::setBemShaderMode(const std::string& modeName)
{
    const ShaderMode mode = shader_mode_from_name(modeName);
    subViewForTarget(m_visualizationEditTarget).bemShader = mode;
    m_bemShaderMode = mode;
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::syncBemShadersToBrainShaders()
{
    m_singleView.bemShader = m_singleView.brainShader;
    for (SubView& subView : m_subViews) {
        subView.bemShader = subView.brainShader;
    }
    m_bemShaderMode = subViewForTarget(m_visualizationEditTarget).bemShader;
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setSensorVisible(const std::string& type, bool visible)
{
    const std::string object = surface_keys::sensor_type_to_object_key(type);
    if (object.empty()) {
        return;
    }
    ViewVisibilityProfile& profile = visibilityProfileForTarget(m_visualizationEditTarget);
    profile.setObjectVisible(object, visible);
    // "MEG" and "Digitizer" switch their sub-types too; the helmet has its own switch
    if (type == "MEG") {
        profile.sensMegGrad = visible;
        profile.sensMegMag = visible;
    } else if (type == "Digitizer") {
        profile.digCardinal = visible;
        profile.digHpi = visible;
        profile.digEeg = visible;
        profile.digExtra = visible;
    }
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setSensorTransEnabled(bool enabled)
{
    if (m_applySensorTrans != enabled) {
        m_applySensorTrans = enabled;
        refreshSensorTransforms();
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setMegHelmetOverride(const std::filesystem::path& path)
{
    m_megHelmetOverridePath = path;
}

//=============================================================================================================

void BrainSceneView::setDipoleVisible(bool visible)
{
    visibilityProfileForTarget(m_visualizationEditTarget).dipoles = visible;
    m_dipolesVisible = visible;
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setVisualizationMode(const std::string& modeName)
{
    const VisualizationMode mode = visualization_mode_from_name(modeName);
    subViewForTarget(m_visualizationEditTarget).overlayMode = mode;
    m_currentVisMode = mode;
    // The hemispheres' primary colours hold curvature or estimate colours; BEM, sensors and source spaces keep theirs
    for (const auto& [key, surface] : m_surfaces) {
        if (key.starts_with("lh_") || key.starts_with("rh_")) {
            surface->setVisualizationMode(mode);
        }
    }
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setHemiVisible(int hemiIdx, bool visible)
{
    ViewVisibilityProfile& profile = visibilityProfileForTarget(m_visualizationEditTarget);
    if (hemiIdx == 0) {
        profile.lh = visible;
    } else if (hemiIdx == 1) {
        profile.rh = visible;
    }
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setBemVisible(const std::string& name, bool visible)
{
    visibilityProfileForTarget(m_visualizationEditTarget).setObjectVisible("bem_" + name, visible);
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setBemHighContrast(bool enabled)
{
    for (const auto& [key, surface] : m_surfaces) {
        if (key.starts_with("bem_")) {
            surface->setUseDefaultColor(enabled);
        }
    }
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setLightingEnabled(bool enabled)
{
    m_lightingEnabled = enabled;
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setAutomatedRotation(bool enabled)
{
    m_autoRotate = enabled;
    m_lastTick = -1;
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setHeadMovementPath(const std::vector<Eigen::Vector3f>& vecPositions)
{
    if (vecPositions.size() < 2) {
        clearHeadMovementPath();
        return;
    }
    if (!m_headPath) {
        m_headPath = std::make_unique<PolylineObject>();
    }
    m_headPath->setPoints(vecPositions);
    m_headPath->setVisible(true);
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearHeadMovementPath()
{
    if (m_headPath) {
        m_headPath.reset();
        requestUpdate();
    }
}

//=============================================================================================================
// Snapshots
//=============================================================================================================

Image BrainSceneView::snapshot(int width, int height)
{
    if (width <= 0 || height <= 0) {
        return {};
    }
    GPUFrameTarget target;
    target.pixel_width = width;
    target.pixel_height = height;
    m_composer.begin(target, Color::black());
    composeScene(width, height);
    const GPUFrame frame = m_composer.finish();
    SoftwareRenderer renderer;
    Image image = renderer.render(frame, m_composer.resources());
    // The next frame on screen draws its overlay again
    m_overlayRatio = 0.0;
    markOverlayDirty();
    return image;
}

//=============================================================================================================

bool BrainSceneView::saveSnapshot()
{
    const std::time_t seconds = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    std::array<char, 64> name{};
    std::strftime(name.data(), name.size(), "./Screenshots/%Y_%m_%d-%H_%M_%S-3DView.png", &local);
    return takeScreenshot(std::filesystem::path(name.data()));
}

//=============================================================================================================

bool BrainSceneView::takeScreenshot(const std::filesystem::path& fileName)
{
    const int width = m_size.pixel_width > 0 ? m_size.pixel_width : 1200;
    const int height = m_size.pixel_height > 0 ? m_size.pixel_height : 800;
    if (!write_png(snapshot(width, height), fileName)) {
        mne::Log::warning("[BrainSceneView::takeScreenshot] Cannot write {}", mne::utf8_from_path(fileName));
        return false;
    }
    return true;
}

//=============================================================================================================

bool BrainSceneView::savePng(const std::filesystem::path& path, int width, int height, const std::string& surfaceType)
{
    // The single view shows the surfaces of this type, e.g. "white" instead of the default "pial"
    m_singleView.surfaceType = surfaceType;
    updateInflatedSurfaceTransforms();
    const ViewMode mode = m_viewMode;
    m_viewMode = SingleView;
    updateSceneBounds();
    const Image image = snapshot(width, height);
    m_viewMode = mode;
    return write_png(image, path);
}

//=============================================================================================================
// Panes
//=============================================================================================================

void BrainSceneView::showSingleView()
{
    m_viewMode = SingleView;
    m_interaction.cancel_splitter_drag();
    saveMultiViewSettings();
    updateOverlayLayout();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::showMultiView()
{
    m_viewMode = MultiView;
    saveMultiViewSettings();
    updateOverlayLayout();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setViewCount(int count)
{
    count = std::clamp(count, 1, static_cast<int>(m_subViews.size()));
    m_viewCount = count;
    if (count == 1) {
        m_viewMode = SingleView;
        m_interaction.cancel_splitter_drag();
        setVisualizationEditTarget(-1);
    } else {
        m_viewMode = MultiView;
        if (m_visualizationEditTarget < 0) {
            setVisualizationEditTarget(0);
        }
    }
    for (int i = 0; i < std::ssize(m_subViews); ++i) {
        m_subViews[static_cast<std::size_t>(i)].enabled = (i < count);
    }
    saveMultiViewSettings();
    updateOverlayLayout();
    requestUpdate();
    if (m_callbacks.view_count_changed) {
        m_callbacks.view_count_changed(m_viewCount);
    }
}

//=============================================================================================================

void BrainSceneView::resetMultiViewLayout()
{
    m_interaction.layout().reset_splits();
    saveMultiViewSettings();
    updateOverlayLayout();
    requestUpdate();
}

//=============================================================================================================

bool BrainSceneView::isViewportEnabled(int index) const
{
    return index >= 0 && index < std::ssize(m_subViews) && m_subViews[static_cast<std::size_t>(index)].enabled;
}

//=============================================================================================================

std::vector<int> BrainSceneView::enabledViewportIndices() const
{
    std::vector<int> viewports;
    if (m_viewMode == MultiView) {
        for (int i = 0; i < std::ssize(m_subViews); ++i) {
            if (m_subViews[static_cast<std::size_t>(i)].enabled) {
                viewports.push_back(i);
            }
        }
    }
    if (viewports.empty()) {
        viewports.push_back(0);
    }
    return viewports;
}

//=============================================================================================================

void BrainSceneView::updateOverlayLayout()
{
    const std::vector<int> viewports = enabledViewportIndices();
    std::vector<int> presets;
    presets.reserve(m_subViews.size());
    for (const SubView& subView : m_subViews) {
        presets.push_back(subView.preset);
    }
    BrainViewOverlay::LayoutInput input;
    input.size = viewSize();
    input.multi_view = m_viewMode == MultiView;
    input.viewports = viewports;
    input.presets = presets;
    input.names = m_viewportNames;
    input.edit_target = m_visualizationEditTarget;
    input.info_visible = m_infoPanelVisible;
    input.layout = &m_interaction.layout();
    m_overlay.update_layout(input, metrics());
    markOverlayDirty();
}

//=============================================================================================================

void BrainSceneView::loadMultiViewSettings()
{
    for (int i = 0; i < std::ssize(m_subViews); ++i) {
        m_subViews[static_cast<std::size_t>(i)] = SubView::defaultForIndex(i);
    }
    if (!m_settings) {
        return;
    }
    const SettingsStore& settings = *m_settings;
    m_interaction.layout().set_split_x(static_cast<float>(settings.read_double("BrainView/multiSplitX", 0.5)));
    m_interaction.layout().set_split_y(static_cast<float>(settings.read_double("BrainView/multiSplitY", 0.5)));

    const int savedViewMode = settings.read_int("BrainView/viewMode", static_cast<int>(SingleView));
    m_viewCount = std::clamp(settings.read_int("BrainView/viewCount", 1), 1, static_cast<int>(m_subViews.size()));
    // A single pane is always the single view; showSingleView keeps the pane count for showMultiView
    m_viewMode = (savedViewMode == static_cast<int>(MultiView) && m_viewCount > 1) ? MultiView : SingleView;

    Eigen::Quaternionf cameraRotation = m_singleView.rotation;
    if (settings.contains("BrainView/cameraRotW") && settings.contains("BrainView/cameraRotX") && settings.contains("BrainView/cameraRotY") &&
        settings.contains("BrainView/cameraRotZ")) {
        cameraRotation = Eigen::Quaternionf(static_cast<float>(settings.read_double("BrainView/cameraRotW", 1.0)),
                                            static_cast<float>(settings.read_double("BrainView/cameraRotX", 0.0)),
                                            static_cast<float>(settings.read_double("BrainView/cameraRotY", 0.0)),
                                            static_cast<float>(settings.read_double("BrainView/cameraRotZ", 0.0)));
        if (cameraRotation.squaredNorm() <= std::numeric_limits<float>::epsilon()) {
            cameraRotation = Eigen::Quaternionf::Identity();
        } else {
            cameraRotation.normalize();
        }
    }
    for (int i = 0; i < std::ssize(m_subViews); ++i) {
        m_subViews[static_cast<std::size_t>(i)].enabled = (i < m_viewCount);
    }
    m_singleView.load(settings, "BrainView/single_", cameraRotation);
    // The single view turns by the camera rotation, which is stored on its own
    m_singleView.rotation = cameraRotation;
    for (int i = 0; i < std::ssize(m_subViews); ++i) {
        m_subViews[static_cast<std::size_t>(i)].load(settings, std::format("BrainView/multi{}_", i), cameraRotation);
    }
    m_visualizationEditTarget = normalized_visualization_target(settings.read_int("BrainView/visualizationEditTarget", -1),
                                                                static_cast<int>(m_subViews.size()) - 1);
    m_infoPanelVisible = settings.read_bool("BrainView/infoPanelVisible", true);
    setVisualizationEditTarget(m_visualizationEditTarget);
}

//=============================================================================================================

void BrainSceneView::saveMultiViewSettings() const
{
    if (!m_settings) {
        return;
    }
    SettingsStore& settings = *m_settings;
    settings.set_value("BrainView/multiSplitX", static_cast<double>(m_interaction.layout().split_x()));
    settings.set_value("BrainView/multiSplitY", static_cast<double>(m_interaction.layout().split_y()));
    settings.set_value("BrainView/viewMode", static_cast<int>(m_viewMode));
    settings.set_value("BrainView/viewCount", m_viewCount);
    settings.set_value("BrainView/cameraRotW", static_cast<double>(m_singleView.rotation.w()));
    settings.set_value("BrainView/cameraRotX", static_cast<double>(m_singleView.rotation.x()));
    settings.set_value("BrainView/cameraRotY", static_cast<double>(m_singleView.rotation.y()));
    settings.set_value("BrainView/cameraRotZ", static_cast<double>(m_singleView.rotation.z()));
    for (int i = 0; i < std::ssize(m_subViews); ++i) {
        settings.set_value(std::format("BrainView/viewportEnabled{}", i), m_subViews[static_cast<std::size_t>(i)].enabled);
    }
    settings.set_value("BrainView/visualizationEditTarget", m_visualizationEditTarget);
    settings.set_value("BrainView/infoPanelVisible", m_infoPanelVisible);
    m_singleView.save(settings, "BrainView/single_");
    for (int i = 0; i < std::ssize(m_subViews); ++i) {
        m_subViews[static_cast<std::size_t>(i)].save(settings, std::format("BrainView/multi{}_", i));
    }
}

//=============================================================================================================

void BrainSceneView::setViewportEnabled(int index, bool enabled)
{
    if (index >= 0 && index < std::ssize(m_subViews)) {
        m_subViews[static_cast<std::size_t>(index)].enabled = enabled;
        saveMultiViewSettings();
        updateOverlayLayout();
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setViewportCameraPreset(int index, int preset)
{
    if (index < 0 || index >= std::ssize(m_subViews)) {
        return;
    }
    preset = clamp_view_preset(preset);
    if (index < std::ssize(m_viewportNames)) {
        m_viewportNames[static_cast<std::size_t>(index)].clear();
    }
    SubView& subView = m_subViews[static_cast<std::size_t>(index)];
    if (subView.preset == preset) {
        return;
    }
    subView.preset = preset;
    saveMultiViewSettings();
    updateOverlayLayout();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setViewportCameraRotation(int index, const Eigen::Quaternionf& rotation, const std::string& name)
{
    if (index < 0 || index >= std::ssize(m_subViews)) {
        return;
    }
    SubView& subView = m_subViews[static_cast<std::size_t>(index)];
    subView.preset = static_cast<int>(ViewPreset::Perspective);
    subView.rotation = rotation;
    m_viewportNames.resize(m_subViews.size());
    m_viewportNames[static_cast<std::size_t>(index)] = name;
    saveMultiViewSettings();
    updateOverlayLayout();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::resetSingleViewCameraState()
{
    m_singleView.rotation = Eigen::Quaternionf::Identity();
    m_singleView.zoom = 0.0f;
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::resetViewportCameraState(int index)
{
    if (index < 0 || index >= std::ssize(m_subViews)) {
        return;
    }
    SubView& subView = m_subViews[static_cast<std::size_t>(index)];
    subView.zoom = 0.0f;
    subView.pan = Eigen::Vector2f::Zero();
    subView.rotation = Eigen::Quaternionf::Identity();
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::resetAllSubViewState()
{
    m_singleView = SubView{};
    for (int i = 0; i < std::ssize(m_subViews); ++i) {
        SubView& subView = m_subViews[static_cast<std::size_t>(i)];
        const bool wasEnabled = subView.enabled;
        subView = SubView::defaultForIndex(i);
        subView.enabled = wasEnabled;
    }
    updateInflatedSurfaceTransforms();
    saveMultiViewSettings();
    updateOverlayLayout();
    requestUpdate();
}

//=============================================================================================================

int BrainSceneView::viewportCameraPreset(int index) const
{
    if (index < 0 || index >= std::ssize(m_subViews)) {
        return -1;
    }
    return clamp_view_preset(m_subViews[static_cast<std::size_t>(index)].preset);
}

//=============================================================================================================

void BrainSceneView::setInfoPanelVisible(bool visible)
{
    m_infoPanelVisible = visible;
    saveMultiViewSettings();
    updateOverlayLayout();
}

//=============================================================================================================
// Frames
//=============================================================================================================

GPUFrame BrainSceneView::frame(const GPUFrameTarget& target)
{
    m_inFrame = true;
    const double ratio = target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0;
    m_composer.begin(target, Color::black());
    composeScene(target.pixel_width, target.pixel_height);

    // The overlay is laid out after the panes updated their info labels, and uploaded only when it changed
    const PixelSize logical{static_cast<int>(std::ceil(target.pixel_width / ratio)), static_cast<int>(std::ceil(target.pixel_height / ratio))};
    const bool resized = m_overlaySize.width != logical.width || m_overlaySize.height != logical.height || m_overlayRatio != ratio;
    if (m_overlayDirty || resized || !m_composer.redraw_overlay()) {
        DisplayList overlay = m_overlay.draw(logical.width, logical.height, metrics());
        if (m_presetMenu.is_open()) {
            Canvas menu(logical.width, logical.height);
            m_presetMenu.paint(menu, m_theme, metrics());
            const DisplayList drawn = menu.take();
            overlay.commands.insert(overlay.commands.end(), drawn.commands.begin(), drawn.commands.end());
        }
        m_composer.draw_overlay(overlay, ratio);
        m_overlaySize = logical;
        m_overlayRatio = ratio;
        m_overlayDirty = false;
    }
    GPUFrame result = m_composer.finish();
    m_inFrame = false;
    return result;
}

//=============================================================================================================

const GPUResources& BrainSceneView::resources() const
{
    return m_composer.resources();
}

//=============================================================================================================

std::vector<BrainScenePane> BrainSceneView::panes(int pixelWidth, int pixelHeight) const
{
    const std::vector<int> enabledViewports = enabledViewportIndices();
    const int numEnabled = static_cast<int>(enabledViewports.size());
    OrbitCamera camera = m_camera;
    camera.set_scene_center(m_cameraFocusOverride ? m_cameraFocusCenter : m_sceneCenter);
    camera.set_scene_size(m_cameraFocusOverride ? m_cameraFocusSize : m_sceneSize);
    std::vector<BrainScenePane> result;
    result.reserve(static_cast<std::size_t>(numEnabled));
    const PaneLayout& layout = m_interaction.layout();
    for (int slot = 0; slot < numEnabled; ++slot) {
        const bool multi = m_viewMode == MultiView;
        const SubView& sv = multi ? m_subViews[static_cast<std::size_t>(enabledViewports[static_cast<std::size_t>(slot)])] : m_singleView;
        // The panes leave the separator lines to their right and below free
        const PixelRect pixels =
            multi ? layout.inset_for_separator(layout.slot_rect(slot, numEnabled, PixelSize{pixelWidth, pixelHeight}), slot, numEnabled) : PixelRect{0, 0, pixelWidth, pixelHeight};
        const GPURect viewport{pixels.x, pixels.y, std::max(1, pixels.width), std::max(1, pixels.height)};
        const float aspect = static_cast<float>(viewport.width) / static_cast<float>(viewport.height);
        const CameraMatrices matrices = multi ? camera.pane_view(sv, aspect) : camera.single_view(m_singleView.rotation, m_singleView.zoom, aspect);
        result.push_back({viewport, matrices, &sv});
    }
    return result;
}

//=============================================================================================================

void BrainSceneView::composeScene(int pixelWidth, int pixelHeight)
{
    ++m_framesComposed;
    // Without anything loaded the frame shows the overlay on black
    if (m_surfaces.empty() && m_nodeDipoles.empty() && !m_dipoles && !m_electrodes &&
        std::ranges::none_of(m_slices, [](const MRISliceObject* slice) { return slice != nullptr; }) && !(m_video.enabled && m_video.frame.width > 0)) {
        return;
    }
    if (!m_activeSurface && !m_surfaces.empty()) {
        m_activeSurface = m_surfaces.begin()->second;
    }

    ++m_frameCount;
    const std::chrono::duration<float> fpsElapsed = std::chrono::steady_clock::now() - m_fpsStart;
    if (fpsElapsed >= std::chrono::milliseconds(500)) {
        const float fps = static_cast<float>(m_frameCount) / fpsElapsed.count();
        if (m_vertexCountDirty) {
            const auto countVertices = [this](const SubView& sv) {
                std::int64_t total = 0;
                for (const auto& [key, surface] : m_surfaces) {
                    if (!surface || !sv.shouldRenderSurface(key)) {
                        continue;
                    }
                    if (SubView::isBrainSurfaceKey(key) ? !sv.matchesSurfaceType(key) : !surface->isVisible()) {
                        continue;
                    }
                    total += static_cast<std::int64_t>(surface->vertexCount());
                }
                return total;
            };
            std::int64_t count = 0;
            if (m_viewMode == MultiView) {
                for (const int vp : enabledViewportIndices()) {
                    count += countVertices(m_subViews[static_cast<std::size_t>(vp)]);
                }
            } else {
                count = countVertices(m_singleView);
            }
            m_cachedVertexCount = count;
            m_vertexCountDirty = false;
        }
        m_overlay.set_text(BrainViewOverlay::Item::FpsLabel, std::format("FPS: {:.1f}\nVertices: {}", fps, m_cachedVertexCount));
        updateOverlayLayout();
        m_frameCount = 0;
        m_fpsStart = std::chrono::steady_clock::now();
    }

    BrainScene scene;
    scene.surfaces = &m_surfaces;
    scene.meg_field_key = m_fieldMapper.megSurfaceKey();
    scene.eeg_field_key = m_fieldMapper.eegSurfaceKey();
    for (const auto& [node, dipoles] : m_nodeDipoles) {
        scene.dipoles.push_back(dipoles.get());
    }
    if (m_dipoles) {
        scene.dipoles.push_back(m_dipoles.get());
    }
    scene.electrodes = m_electrodes;
    scene.network = m_network.get();
    scene.head_path = m_headPath.get();
    if (m_hasIntersection && m_pointerSurface) {
        scene.pointer = m_pointerSurface.get();
        scene.pointer_position = m_lastIntersectionPoint;
    }
    scene.lighting = m_lightingEnabled;
    for (std::size_t i = 0; i < m_slices.size(); ++i) {
        const MRISliceObject* slice = m_slices[i];
        if (slice && m_sliceVisible[i] && slice->hasImage()) {
            BrainSliceLayer layer;
            layer.image = {&slice->image(), slice->revision()};
            layer.quad = slice->quad();
            layer.opacity = slice->opacity();
            layer.window_center = slice->windowCenter();
            layer.window_width = slice->windowWidth();
            scene.slices.push_back(layer);
        }
    }
    if (m_video.enabled && m_video.frame.width > 0) {
        BrainVideoLayer video;
        video.frame = {&m_video.frame, m_video.frameRevision};
        if (m_video.depthEnabled && m_video.depth.width > 0) {
            video.depth = {&m_video.depth, m_video.depthRevision};
        }
        video.focus = m_video.focus;
        video.size = m_video.size;
        video.up_hint = m_video.upHint;
        video.opacity = m_video.opacity;
        video.depth_scale = m_video.depthScale;
        video.depth_steps = m_video.depthSteps;
        scene.video = video;
    }

    const std::vector<BrainScenePane> scenePanes = panes(pixelWidth, pixelHeight);
    const std::vector<std::vector<std::string>> drawn = m_composer.draw(scene, scenePanes);

    // Info label of each pane; laid out again only when it changed
    const std::vector<int> enabledViewports = enabledViewportIndices();
    for (std::size_t slot = 0; slot < scenePanes.size(); ++slot) {
        const SubView& sv = *scenePanes[slot].view;
        const std::vector<std::string>& keys = drawn[slot];
        std::string info = std::format("Shader: {}\nSurface: {}\nOverlay: {}\nDrawn: {}", shader_mode_name(sv.brainShader), sv.surfaceType,
                                       visualization_mode_name(sv.overlayMode), keys.empty() ? std::string("none") : mne::join(keys, ", "));
        const bool changed = (m_viewMode == MultiView) ? m_overlay.set_text(BrainViewOverlay::Item::ViewportInfoLabel, std::move(info), enabledViewports[slot])
                                                       : m_overlay.set_text(BrainViewOverlay::Item::SingleViewInfoLabel, std::move(info));
        if (changed) {
            updateOverlayLayout();
        }
    }
}

//=============================================================================================================
// Source estimates and sensor fields
//=============================================================================================================

bool BrainSceneView::loadSourceEstimate(const std::filesystem::path& lhPath, const std::filesystem::path& rhPath)
{
    return m_sourceSession.load(lhPath, rhPath, m_surfaces, m_activeSurfaceType);
}

//=============================================================================================================

mne::Expected<void> BrainSceneView::loadSourceEstimate(const mne::SourceEstimate& stc, const mne::SourceSpaces& src, const SurfaceSpread& spread)
{
    std::array<mne::SourceEstimate, 2> hemispheres;
    Eigen::Index first = 0;
    for (std::int32_t space = 0; space < src.size(); ++space) {
        const int hemi = src.hemiOf(space);
        const mne::SourceSpaceHemisphere* hemisphere = src.hemisphereAt(space);
        if (hemi < 0 || !hemisphere) {
            return mne::fail(mne::ErrorCode::InvalidArgument, "source space {} is not a surface hemisphere", space);
        }
        const Eigen::Index count = std::ssize(hemisphere->vertno);
        if (first + count > stc.data.rows()) {
            return mne::fail(mne::ErrorCode::InvalidArgument, "an estimate of {} sources on source spaces with more", stc.data.rows());
        }
        mne::SourceEstimate& part = hemispheres[static_cast<std::size_t>(hemi)];
        if (!part.empty()) {
            return mne::fail(mne::ErrorCode::InvalidArgument, "two source spaces of the {} hemisphere", hemi == 0 ? "left" : "right");
        }
        std::vector<mne::VertexIndex> vertices;
        vertices.reserve(static_cast<std::size_t>(count));
        for (Eigen::Index k = 0; k < count; ++k) {
            const auto vertex = hemisphere->sourceVertex(mne::SourceIndex(static_cast<int>(k)));
            if (!vertex) {
                return std::unexpected(vertex.error());
            }
            // An estimate that names its vertices has to be one of these source spaces
            const auto row = static_cast<std::size_t>(first + k);
            if (!stc.vertices.empty() && (row >= stc.vertices.size() || stc.vertices[row] != *vertex)) {
                return mne::fail(mne::ErrorCode::InvalidArgument, "{} row {} of the estimate is not on vertex {} of source {} of the {} source space",
                                 mne::placement_issue_tag(mne::PlacementIssue::VertexNotInSourceSpace), row, *vertex, k, hemi == 0 ? "left" : "right");
            }
            vertices.push_back(*vertex);
        }
        const auto surface = m_surfaces.find(std::string(hemi == 0 ? "lh_" : "rh_") + m_activeSurfaceType);
        if (surface != m_surfaces.end() && surface->second && std::cmp_not_equal(surface->second->vertexCount(), hemisphere->np)) {
            return mne::fail(mne::ErrorCode::InvalidArgument, "the {} surface has {} vertices, its source space {}", surface->first, surface->second->vertexCount(), hemisphere->np);
        }
        part.data = stc.data.middleRows(first, count);
        part.vertices = std::move(vertices);
        part.tmin = stc.tmin;
        part.tstep = stc.tstep;
        part.times = stc.times;
        first += count;
    }
    if (first != stc.data.rows()) {
        return mne::fail(mne::ErrorCode::InvalidArgument, "an estimate of {} sources on source spaces with {}", stc.data.rows(), first);
    }
    // Each hemisphere's matrix of map_source_values() on its surface as loaded, built on the loading thread
    const auto sources = std::make_shared<const mne::SourceSpaces>(src);
    const auto builder = [sources, spread](const SurfaceGeometry& geometry, int hemi) {
        return source_value_matrix(geometry.rr, geometry.tris, hemi, *sources, spread);
    };
    if (!m_sourceSession.load(hemispheres[0], hemispheres[1], m_surfaces, m_activeSurfaceType, builder)) {
        return mne::fail(mne::ErrorCode::NotFound, "no brain surface to show the source estimate on");
    }
    return {};
}

//=============================================================================================================

bool BrainSceneView::finishSourceEstimateLoading()
{
    return m_sourceSession.finishLoading();
}

//=============================================================================================================

void BrainSceneView::onSourceEstimateLoaded(int numTimePoints)
{
    setVisualizationMode("Source Estimate");
    // The first time point before the callback, so the callback can show another one
    setTimePoint(0);
    if (m_callbacks.source_estimate_loaded) {
        m_callbacks.source_estimate_loaded(numTimePoints);
    }
}

//=============================================================================================================

void BrainSceneView::setTimePoint(int index)
{
    m_sourceSession.setTimePoint(index, m_surfaces, m_singleView, m_subViews);
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setSourceColormap(const std::string& name)
{
    m_sourceSession.setColormap(name);
    setTimePoint(m_sourceSession.currentTimePoint());
}

//=============================================================================================================

void BrainSceneView::setSourceThresholds(float min, float mid, float max)
{
    m_sourceSession.setThresholds(min, mid, max);
    setTimePoint(m_sourceSession.currentTimePoint());
}

//=============================================================================================================

void BrainSceneView::startRealtimeStreaming()
{
    setVisualizationMode("Source Estimate");
    m_sourceSession.startStreaming(m_surfaces, m_singleView, m_subViews);
}

//=============================================================================================================

void BrainSceneView::stopRealtimeStreaming()
{
    m_sourceSession.stopStreaming();
}

//=============================================================================================================

bool BrainSceneView::isRealtimeStreaming() const
{
    return m_sourceSession.isStreaming();
}

//=============================================================================================================

void BrainSceneView::pushRealtimeSourceData(const Eigen::VectorXd& matData)
{
    m_sourceSession.pushData(matData);
}

//=============================================================================================================

void BrainSceneView::setRealtimeInterval(int msec)
{
    m_sourceSession.setInterval(msec);
}

//=============================================================================================================

void BrainSceneView::setRealtimeLooping(bool enabled)
{
    m_sourceSession.setLooping(enabled);
}

//=============================================================================================================

void BrainSceneView::onRealtimeColorsAvailable(const std::vector<uint32_t>& colorsLh, const std::vector<uint32_t>& colorsRh)
{
    // Colour the brain surfaces of every surface type a pane shows
    std::set<std::string> activeTypes{m_singleView.surfaceType};
    for (const SubView& subView : m_subViews) {
        activeTypes.insert(subView.surfaceType);
    }
    for (const auto& [key, surface] : m_surfaces) {
        if (!surface || surface->tissueType() != BrainSurface::TissueBrain) {
            continue;
        }
        for (const std::string& type : activeTypes) {
            if (key.ends_with(type)) {
                const std::vector<uint32_t>& colors = (surface->hemi() == 0) ? colorsLh : colorsRh;
                if (!colors.empty()) {
                    surface->applySourceEstimateColors(colors);
                }
                break;
            }
        }
    }
    requestUpdate();
}

//=============================================================================================================

bool BrainSceneView::loadSensorField(const std::filesystem::path& evokedPath, int aveIndex)
{
    mne::Evoked evoked = BrainDataLoader::loadEvoked(evokedPath, aveIndex);
    if (evoked.empty()) {
        return false;
    }
    // Sets of one file share the sensors: keep the mapping and the time point
    const int previousTimePoint = m_fieldMapper.timePoint();
    const bool canReuse = m_fieldMapper.hasMappingFor(evoked);
    m_fieldMapper.setEvoked(evoked);
    if (!canReuse) {
        if (!m_fieldMapper.buildMapping(m_surfaces, m_headToMriTrans, m_applySensorTrans)) {
            m_fieldMapper.setEvoked(mne::Evoked());
            return false;
        }
    } else {
        m_fieldMapper.computeNormRange();
    }
    const int numTimes = static_cast<int>(m_fieldMapper.evoked().times.size());
    const int timePoint = std::clamp(previousTimePoint, 0, std::max(0, numTimes - 1));
    if (m_callbacks.sensor_field_loaded) {
        m_callbacks.sensor_field_loaded(numTimes, timePoint);
    }
    setSensorFieldTimePoint(timePoint);
    return true;
}

//=============================================================================================================

std::vector<std::string> BrainSceneView::probeEvokedSets(const std::filesystem::path& evokedPath)
{
    return BrainDataLoader::probeEvokedSets(evokedPath);
}

//=============================================================================================================

void BrainSceneView::setSensorFieldTimePoint(int index)
{
    if (!m_fieldMapper.isLoaded() || m_fieldMapper.evoked().empty()) {
        return;
    }
    const int maxIdx = static_cast<int>(m_fieldMapper.evoked().times.size()) - 1;
    if (maxIdx < 0) {
        return;
    }
    m_fieldMapper.setTimePoint(std::clamp(index, 0, maxIdx));
    m_fieldMapper.apply(m_surfaces, m_singleView, m_subViews);
    if (m_callbacks.sensor_field_time_point_changed) {
        m_callbacks.sensor_field_time_point_changed(m_fieldMapper.timePoint(), m_fieldMapper.evoked().times(m_fieldMapper.timePoint()));
    }
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setSensorFieldVisible(const std::string& type, bool visible)
{
    ViewVisibilityProfile& profile = visibilityProfileForTarget(m_visualizationEditTarget);
    if (type == "MEG") {
        profile.megFieldMap = visible;
    } else if (type == "EEG") {
        profile.eegFieldMap = visible;
    } else {
        return;
    }
    saveMultiViewSettings();
    m_fieldMapper.apply(m_surfaces, m_singleView, m_subViews);
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setSensorFieldContourVisible(const std::string& type, bool visible)
{
    ViewVisibilityProfile& profile = visibilityProfileForTarget(m_visualizationEditTarget);
    if (type == "MEG") {
        profile.megFieldContours = visible;
    } else if (type == "EEG") {
        profile.eegFieldContours = visible;
    } else {
        return;
    }
    saveMultiViewSettings();
    m_fieldMapper.apply(m_surfaces, m_singleView, m_subViews);
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setMegFieldMapOnHead(bool useHead)
{
    ViewVisibilityProfile& profile = visibilityProfileForTarget(m_visualizationEditTarget);
    if (profile.megFieldMapOnHead == useHead && m_fieldMapper.megFieldMapOnHead() == useHead) {
        return;
    }
    profile.megFieldMapOnHead = useHead;
    m_fieldMapper.setMegFieldMapOnHead(useHead);
    saveMultiViewSettings();
    if (m_fieldMapper.isLoaded()) {
        m_fieldMapper.buildMapping(m_surfaces, m_headToMriTrans, m_applySensorTrans);
        m_fieldMapper.apply(m_surfaces, m_singleView, m_subViews);
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setSensorFieldColormap(const std::string& name)
{
    if (m_fieldMapper.colormap() == name) {
        return;
    }
    m_fieldMapper.setColormap(name);
    m_fieldMapper.apply(m_surfaces, m_singleView, m_subViews);
    requestUpdate();
}

//=============================================================================================================

float BrainSceneView::stcStep() const
{
    return m_sourceSession.tstep();
}

//=============================================================================================================

float BrainSceneView::stcTmin() const
{
    return m_sourceSession.tmin();
}

//=============================================================================================================

int BrainSceneView::stcNumTimePoints() const
{
    return m_sourceSession.numTimePoints();
}

//=============================================================================================================

int BrainSceneView::closestSensorFieldIndex(float timeSec) const
{
    const mne::Evoked& evoked = m_fieldMapper.evoked();
    if (!m_fieldMapper.isLoaded() || evoked.nave == -1 || evoked.times.size() == 0) {
        return -1;
    }
    Eigen::Index best = 0;
    (evoked.times.array() - timeSec).abs().minCoeff(&best);
    return static_cast<int>(best);
}

//=============================================================================================================

int BrainSceneView::closestStcIndex(float timeSec) const
{
    return m_sourceSession.closestIndex(timeSec);
}

//=============================================================================================================

bool BrainSceneView::sensorFieldTimeRange(float& tmin, float& tmax) const
{
    const mne::Evoked& evoked = m_fieldMapper.evoked();
    if (!m_fieldMapper.isLoaded() || evoked.nave == -1 || evoked.times.size() == 0) {
        return false;
    }
    tmin = evoked.times(0);
    tmax = evoked.times(evoked.times.size() - 1);
    return true;
}

//=============================================================================================================

void BrainSceneView::startRealtimeSensorStreaming(const std::string& modality)
{
    m_sensorSession.startStreaming(modality, m_fieldMapper, m_surfaces);
}

//=============================================================================================================

void BrainSceneView::stopRealtimeSensorStreaming()
{
    m_sensorSession.stopStreaming();
}

//=============================================================================================================

bool BrainSceneView::isRealtimeSensorStreaming() const
{
    return m_sensorSession.isStreaming();
}

//=============================================================================================================

void BrainSceneView::pushRealtimeSensorData(const Eigen::VectorXf& vecData)
{
    m_sensorSession.pushData(vecData);
}

//=============================================================================================================

void BrainSceneView::setRealtimeSensorInterval(int msec)
{
    m_sensorSession.setInterval(msec);
}

//=============================================================================================================

void BrainSceneView::setRealtimeSensorLooping(bool enabled)
{
    m_sensorSession.setLooping(enabled);
}

//=============================================================================================================

void BrainSceneView::setRealtimeSensorAverages(int numAvr)
{
    m_sensorSession.setAverages(numAvr);
}

//=============================================================================================================

void BrainSceneView::setRealtimeSensorColormap(const std::string& name)
{
    m_sensorSession.setColormap(name);
}

//=============================================================================================================

void BrainSceneView::onSensorStreamColorsAvailable(const std::string& surfaceKey, const std::vector<uint32_t>& colors)
{
    const auto it = m_surfaces.find(surfaceKey);
    if (surfaceKey.empty() || it == m_surfaces.end()) {
        return;
    }
    if (it->second && !colors.empty()) {
        it->second->applySourceEstimateColors(colors);
    }
    requestUpdate();
}

//=============================================================================================================
// Loading
//=============================================================================================================

bool BrainSceneView::loadSensors(const std::filesystem::path& fifPath)
{
    if (!m_tree) {
        return false;
    }
    BrainDataLoader::SensorLoadResult result = BrainDataLoader::loadSensors(fifPath, m_megHelmetOverridePath);
    if (!result.hasInfo && !result.hasDigitizer) {
        return false;
    }
    m_devHeadTrans = result.devHeadTrans;
    m_hasDevHead = result.hasDevHead;

    // MEG coils carry their orientation (plates and barbells), EEG electrodes are small spheres
    const auto toSensors = [](const std::vector<BrainDataLoader::SensorPlacement>& placements, Color color, float scale, bool oriented) {
        std::vector<BrainSceneTree::Sensor> sensors;
        sensors.reserve(placements.size());
        for (const BrainDataLoader::SensorPlacement& placement : placements) {
            BrainSceneTree::Sensor sensor;
            sensor.name = placement.name;
            sensor.color = color;
            sensor.data.position = placement.position;
            sensor.data.scale = scale;
            if (oriented) {
                sensor.data.orientation = placement.orientation;
            }
            sensors.push_back(std::move(sensor));
        }
        return sensors;
    };
    // Sensors in another frame than head coordinates (MEG without a device to head transform) are refused
    const auto addSensors = [this](const std::string& type, const std::vector<BrainSceneTree::Sensor>& sensors, std::int32_t frame) {
        if (const auto added = m_tree->addSensors(type, sensors, frame); !added) {
            mne::Log::warning("{}; they are not drawn", added.error().what());
        }
    };
    if (!result.megGrad.empty()) {
        addSensors("MEG/Grad", toSensors(result.megGrad, Color{100, 100, 100}, 0.01f, true), result.megFrame);
    }
    if (!result.megMag.empty()) {
        addSensors("MEG/Mag", toSensors(result.megMag, Color{100, 100, 100}, 0.01f, true), result.megFrame);
    }
    if (!result.eeg.empty()) {
        addSensors("EEG", toSensors(result.eeg, Color{0, 200, 220}, 0.002f, false), result.eegFrame);
    }
    if (result.helmetSurface) {
        m_surfaces["sens_surface_meg"] = result.helmetSurface;
    } else {
        mne::Log::warning("BrainSceneView::loadSensors: no helmet surface for {}", mne::utf8_from_path(fifPath));
    }
    if (!result.digitizerPoints.empty()) {
        if (const auto added = m_tree->addDigitizerData(result.digitizerPoints.points()); !added) {
            mne::Log::warning("{}; they are not drawn", added.error().what());
        }
    }
    m_cardinalDigPoints = result.digitizerPoints.pick_types({FIFFV_POINT_CARDINAL});
    // The helmet is in head coordinates; a head to MRI transform loaded before moves it to MRI as the sensors
    refreshSensorTransforms();
    updateSceneBounds();
    requestUpdate();
    return true;
}

//=============================================================================================================

std::map<int, mne::Position> BrainSceneView::cardinalFiducials() const
{
    std::map<int, mne::Position> result;
    // Cardinal points are in head coordinates; in MRI ones with the head to MRI transform
    const bool haveTrans = m_headToMriTrans.from == FIFFV_COORD_HEAD && m_headToMriTrans.to == FIFFV_COORD_MRI;
    for (const auto& point : m_cardinalDigPoints) {
        const mne::Position head(Eigen::Vector3f(point.r[0], point.r[1], point.r[2]), point.coord_frame);
        const auto inMri = haveTrans ? m_headToMriTrans.apply(head) : mne::Expected<mne::Position>(head);
        result[point.ident] = inMri ? *inMri : head;
    }
    return result;
}

//=============================================================================================================

bool BrainSceneView::bemTopVertexInMri(Eigen::Vector3f& pos) const
{
    const auto it = m_surfaces.find("bem_head");
    if (it == m_surfaces.end() || !it->second) {
        return false;
    }
    Eigen::Vector3f min;
    Eigen::Vector3f max;
    it->second->boundingBox(min, max);
    // The top of the head has the largest z in surface RAS
    pos = Eigen::Vector3f((min.x() + max.x()) * 0.5f, (min.y() + max.y()) * 0.5f, max.z());
    return true;
}

//=============================================================================================================

bool BrainSceneView::loadMegHelmetSurface(const std::filesystem::path& helmetFilePath)
{
    std::shared_ptr<BrainSurface> surface = BrainDataLoader::loadHelmetSurface(helmetFilePath, m_devHeadTrans, m_hasDevHead);
    if (!surface) {
        mne::Log::warning("BrainSceneView::loadMegHelmetSurface: cannot load {}", mne::utf8_from_path(helmetFilePath));
        return false;
    }
    m_surfaces["sens_surface_meg"] = surface;
    refreshSensorTransforms();
    updateSceneBounds();
    requestUpdate();
    return true;
}

//=============================================================================================================

void BrainSceneView::setMegHelmet(const mne::BEMSurface& helmet)
{
    if (helmet.rr.rows() == 0) {
        m_surfaces.erase("sens_surface_meg");
    } else {
        auto surface = std::make_shared<BrainSurface>();
        surface->fromBemSurface(helmet, Color{0, 0, 77, 200}, SensorFieldMapper::kMinFieldVertices);
        surface->setVisible(true);
        m_surfaces["sens_surface_meg"] = surface;
    }
    refreshSensorTransforms();
    updateSceneBounds();
    requestUpdate();
}

//=============================================================================================================

bool BrainSceneView::loadDipoles(const std::filesystem::path& dipPath)
{
    if (!m_tree) {
        return false;
    }
    const mne::Dipole set = BrainDataLoader::loadDipoles(dipPath);
    if (set.size() == 0) {
        return false;
    }
    m_tree->addDipoles(set);
    return true;
}

//=============================================================================================================

bool BrainSceneView::loadNetwork(const mne::ConnectivityNetwork& network, const std::string& name)
{
    if (network.nodes().empty()) {
        return false;
    }
    // The scene is in MRI coordinates; nodes in head coordinates move there like the sensors, with the head to MRI
    // transform when it is loaded and applied
    mne::ConnectivityNetwork drawn = network;
    if (network.frame() == FIFFV_COORD_HEAD && m_applySensorTrans && !m_headToMriTrans.empty()) {
        auto inMri = network.transformed(m_headToMriTrans);
        if (!inMri) {
            mne::Log::warning("{}; the network is not drawn", inMri.error().what());
            return false;
        }
        drawn = std::move(*inMri);
    } else if (network.frame() != FIFFV_COORD_MRI && network.frame() != FIFFV_COORD_HEAD) {
        mne::Log::warning("{}; the network is not drawn", mne::frame_mismatch("BrainSceneView::loadNetwork: network nodes", network.frame(), FIFFV_COORD_MRI).error().what());
        return false;
    }
    m_network = std::make_unique<NetworkObject>();
    m_network->load(drawn);
    m_network->setVisible(true);
    if (m_tree) {
        m_tree->addNetwork(network, name);
    }
    requestUpdate();
    return true;
}

//=============================================================================================================

void BrainSceneView::setNetworkVisible(bool visible)
{
    visibilityProfileForTarget(m_visualizationEditTarget).network = visible;
    m_networkVisible = visible;
    if (m_network) {
        m_network->setVisible(visible);
    }
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setNetworkThreshold(double threshold)
{
    if (m_network) {
        m_network->setThreshold(threshold);
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setNetworkColormap(const std::string& name)
{
    if (m_network) {
        m_network->setColormap(name);
        requestUpdate();
    }
}

//=============================================================================================================

bool BrainSceneView::loadSourceSpace(const std::filesystem::path& fwdPath)
{
    if (!m_tree) {
        return false;
    }
    const mne::SourceSpaces srcSpace = BrainDataLoader::loadSourceSpace(fwdPath);
    if (srcSpace.empty()) {
        return false;
    }
    m_tree->addSourceSpace(srcSpace);
    return true;
}

//=============================================================================================================

void BrainSceneView::setSourceSpaceVisible(bool visible)
{
    visibilityProfileForTarget(m_visualizationEditTarget).sourceSpace = visible;
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

bool BrainSceneView::loadTransformation(const std::filesystem::path& transPath)
{
    mne::Transform trans;
    if (!BrainDataLoader::loadHeadToMriTransform(transPath, trans)) {
        return false;
    }
    return setTransformation(trans);
}

//=============================================================================================================

bool BrainSceneView::setTransformation(const mne::Transform& headToMri)
{
    mne::Transform trans = headToMri;
    if (trans.from == FIFFV_COORD_MRI && trans.to == FIFFV_COORD_HEAD) {
        trans = trans.inverted();
    }
    if (trans.from != FIFFV_COORD_HEAD || trans.to != FIFFV_COORD_MRI) {
        return false;
    }
    m_headToMriTrans = trans;
    refreshSensorTransforms();
    requestUpdate();
    return true;
}

//=============================================================================================================

void BrainSceneView::refreshSensorTransforms()
{
    const Eigen::Matrix4f headToMri = (m_applySensorTrans && !m_headToMriTrans.empty()) ? Eigen::Matrix4f(m_headToMriTrans.trans) : Eigen::Matrix4f::Identity();
    // Markers, rays and the probe are in world coordinates already (BrainMarker): they stay where they are put
    const auto in_world = [](const std::string& key) {
        return key.starts_with("dig_static_") || key.starts_with("dig_live_") || key.starts_with("dig_ray_") || key.starts_with("dig_probe_");
    };
    for (const auto& [key, surface] : m_surfaces) {
        if ((key.starts_with("sens_") || key.starts_with("dig_")) && !in_world(key) && surface) {
            const int node = nodeForSurface(surface);
            surface->applyTransform(node >= 0 ? nodeTransform(node) : headToMri);
        }
    }
    for (const auto& [node, dipoles] : m_nodeDipoles) {
        dipoles->applyTransform(nodeTransform(node));
    }
    if (m_fieldMapper.isLoaded()) {
        m_fieldMapper.buildMapping(m_surfaces, m_headToMriTrans, m_applySensorTrans);
        m_fieldMapper.apply(m_surfaces, m_singleView, m_subViews);
    }
}

//=============================================================================================================
// Picking
//=============================================================================================================

void BrainSceneView::castRay(const Point& pos)
{
    // The camera and pane layout of the frames, in logical pixels
    const PixelSize outputSize = viewSize();
    const std::vector<int> enabledViewports = enabledViewportIndices();
    const int numEnabled = static_cast<int>(enabledViewports.size());

    int activeSlot = 0;
    PixelRect activePane{0, 0, outputSize.width, outputSize.height};
    bool hasValidPane = true;
    if (m_viewMode == MultiView && numEnabled > 1) {
        hasValidPane = false;
        for (int slot = 0; slot < numEnabled; ++slot) {
            const PixelRect pane = m_interaction.layout().slot_rect(slot, numEnabled, outputSize);
            if (pane.contains(pos)) {
                activeSlot = slot;
                activePane = pane;
                hasValidPane = true;
                break;
            }
        }
    }
    const bool multi = m_viewMode == MultiView;
    const SubView& sv = multi ? m_subViews[static_cast<std::size_t>(enabledViewports[static_cast<std::size_t>(activeSlot)])] : m_singleView;

    OrbitCamera camera = m_camera;
    camera.set_scene_center(m_cameraFocusOverride ? m_cameraFocusCenter : m_sceneCenter);
    camera.set_scene_size(m_cameraFocusOverride ? m_cameraFocusSize : m_sceneSize);
    const float aspect = static_cast<float>(std::max(1, activePane.width)) / static_cast<float>(std::max(1, activePane.height));
    const CameraMatrices matrices = multi ? camera.pane_view(sv, aspect) : camera.single_view(m_singleView.rotation, m_singleView.zoom, aspect);
    const std::optional<Ray> ray = ray_from_pixel(pos, activePane.to_rect(), matrices.pvm());
    if (!ray) {
        return;
    }
    const Eigen::Vector3f origin = ray->origin;
    const Eigen::Vector3f direction = ray->direction;

    // The nearest surface, dipole or MRI slice
    SceneHit hit;
    float closest = std::numeric_limits<float>::max();
    if (hasValidPane) {
        for (const auto& [key, surface] : m_surfaces) {
            if (!surface->isVisible() || !sv.shouldRenderSurface(key) || key.starts_with("srcsp_")) {
                continue;
            }
            // Brain surfaces only of the pane's surface type
            if (!key.starts_with("sens_") && !key.starts_with("bem_") && !key.starts_with("dig_") && !sv.matchesSurfaceType(key)) {
                continue;
            }
            float distance = 0.0f;
            int vertex = -1;
            if (surface->intersects(origin, direction, distance, vertex) && distance < closest) {
                closest = distance;
                hit = SceneHit{};
                hit.hit = true;
                hit.distance = distance;
                hit.point = origin + distance * direction;
                hit.vertexIndex = vertex;
                hit.surfaceKey = key;
                hit.node = nodeForSurface(surface);
                if (hit.node >= 0) {
                    hit.regionName = surface->getAnnotationLabel(vertex);
                    hit.regionId = surface->getAnnotationLabelId(vertex);
                }
            }
        }
        if (sv.visibility.dipoles) {
            for (const auto& [node, dipoles] : m_nodeDipoles) {
                if (!dipoles->isVisible()) {
                    continue;
                }
                float distance = 0.0f;
                const int index = dipoles->intersect(origin, direction, distance);
                if (index != -1 && distance < closest) {
                    closest = distance;
                    hit = SceneHit{};
                    hit.hit = true;
                    hit.distance = distance;
                    hit.point = origin + distance * direction;
                    hit.node = node;
                    hit.vertexIndex = index;
                    hit.isDipole = true;
                }
            }
        }
        if (sv.visibility.mriSlices) {
            for (std::size_t i = 0; i < m_slices.size(); ++i) {
                const MRISliceObject* slice = m_slices[i];
                if (!slice || !m_sliceVisible[i] || !slice->hasImage()) {
                    continue;
                }
                const std::optional<float> distance = slice->intersect(origin, direction);
                if (distance && *distance < closest) {
                    closest = *distance;
                    hit = SceneHit{};
                    hit.hit = true;
                    hit.distance = *distance;
                    hit.point = origin + *distance * direction;
                    hit.slice = static_cast<int>(i);
                }
            }
        }
    }
    m_hasIntersection = hit.hit;
    if (hit.hit) {
        m_lastIntersectionPoint = hit.point;
    }

    // Electrode contacts in front of everything else take the hover
    int hitContact = -1;
    if (hasValidPane && m_electrodes && m_electrodes->isVisible()) {
        float contactDistance = 0.0f;
        hitContact = m_electrodes->intersect(origin, direction, contactDistance);
        if (hitContact >= 0 && hit.hit && hit.distance < contactDistance) {
            hitContact = -1;
        }
        if (hitContact >= 0) {
            hit = SceneHit{};
            m_hasIntersection = true;
            m_lastIntersectionPoint = origin + contactDistance * direction;
        }
        m_electrodes->setHoveredContact(hitContact);
    }

    // What the pointer is on: its label and its pick
    PickResult pick;
    std::string label;
    const std::string& key = hit.surfaceKey;
    if (hitContact >= 0) {
        const mne::IEEGContact* contact = m_electrodes->contactAt(hitContact);
        label = m_electrodes->contactLabel(hitContact);
        pick.kind = PickKind::ElectrodeContact;
        pick.objectId = hitContact;
        pick.label = contact ? contact->name : label;
        pick.world = contact ? contact->position.cast<float>() : m_lastIntersectionPoint;
        pick.sourceId = "electrodes";
    } else if (hit.slice >= 0) {
        const MRISliceObject& slice = *m_slices[static_cast<std::size_t>(hit.slice)];
        static constexpr std::array<const char*, 3> kPlanes = {"Axial", "Coronal", "Sagittal"};
        const int orientation = static_cast<int>(slice.orientation());
        pick.kind = PickKind::MriVoxel;
        pick.world = hit.point;
        pick.voxel = slice.voxelAt(hit.point);
        pick.sliceOrientation = orientation;
        pick.value = slice.intensityAt(hit.point);
        pick.objectId = hit.slice;
        pick.sourceId = std::format("mri_{}", hit.slice);
        pick.label = std::format("MRI {} voxel ({:.0f}, {:.0f}, {:.0f})", kPlanes[static_cast<std::size_t>(std::clamp(orientation, 0, 2))], pick.voxel.x(),
                                 pick.voxel.y(), pick.voxel.z());
        label = pick.label;
    } else if (hit.hit) {
        const std::string nodeText = (hit.node >= 0 && m_tree && m_tree->contains(hit.node)) ? m_tree->text(hit.node) : std::string();
        pick.objectId = hit.vertexIndex;
        pick.sourceId = key;
        if (!hit.regionName.empty()) {
            label = key.starts_with("lh") ? std::format("Region: {} (lh)", hit.regionName)
                : key.starts_with("rh")   ? std::format("Region: {} (rh)", hit.regionName)
                                          : "Region: " + hit.regionName;
        } else if (hit.isDipole) {
            label = std::format("{} (Dipole {})", nodeText.empty() ? std::string("Dipole") : nodeText, hit.vertexIndex);
        } else if (key.starts_with("sens_surface_meg")) {
            label = "MEG Helmet";
        } else if (key.starts_with("sens_meg_")) {
            label = "MEG: " + (nodeText.empty() ? key : nodeText);
        } else if (key.starts_with("sens_eeg_")) {
            label = "EEG: " + (nodeText.empty() ? key : nodeText);
        } else if (key.starts_with("dig_")) {
            // A digitizer category is one batched mesh: the vertex gives the point
            std::string pointName;
            if (hit.node >= 0 && m_tree && m_tree->contains(hit.node) && hit.vertexIndex >= 0) {
                if (const auto* points = std::get_if<BrainSceneTree::PointData>(&m_tree->node(hit.node).payload)) {
                    const int pointIndex = hit.vertexIndex / MeshFactory::sphereVertexCount();
                    if (pointIndex >= 0 && pointIndex < std::ssize(points->names)) {
                        pointName = points->names[static_cast<std::size_t>(pointIndex)];
                    }
                }
            }
            const std::string category = capitalized(key.substr(4));
            label = pointName.empty() ? std::format("Digitizer ({})", category) : std::format("Digitizer: {} ({})", pointName, category);
        } else if (key.starts_with("bem_")) {
            std::string compartment = capitalized(key.substr(4));
            std::ranges::replace(compartment, '_', ' ');
            label = "BEM: " + compartment;
        } else if (key.starts_with("lh_")) {
            label = "Left Hemisphere";
        } else if (key.starts_with("rh_")) {
            label = "Right Hemisphere";
        }
        pick.world = hit.point;
        pick.label = label;
        if (hit.isDipole) {
            pick.kind = PickKind::Dipole;
        } else if (key.starts_with("lh_") || key.starts_with("rh_")) {
            pick.kind = PickKind::CorticalVertex;
            pick.hemisphere = key.starts_with("lh_") ? 0 : 1;
            pick.label = hit.regionName.empty() ? label : hit.regionName;
        } else if (key.starts_with("sens_")) {
            pick.kind = PickKind::Sensor;
        } else if (key.starts_with("bem_")) {
            pick.kind = PickKind::Bem;
        } else {
            pick.kind = PickKind::Custom;
        }
    }
    m_hoverPick = pick;

    if (label != m_hoveredRegion) {
        m_hoveredRegion = label;
        if (m_callbacks.hovered_region_changed) {
            m_callbacks.hovered_region_changed(m_hoveredRegion);
        }
        m_overlay.set_region(m_hoveredRegion);
        markOverlayDirty();
    }

    // Highlight what is under the pointer
    const int hitNode = hit.slice >= 0 ? -1 : hit.node;
    const int hitIndex = hit.vertexIndex;
    const std::string hoveredSurfaceKey = key.starts_with("sens_surface_meg") ? key : std::string();
    const auto highlight = [this](int node, int index, int regionId) {
        const auto surface = m_nodeSurfaces.find(node);
        if (surface == m_nodeSurfaces.end()) {
            return;
        }
        const bool isDigitizer = m_tree && m_tree->contains(node) && m_tree->node(node).kind == BrainSceneTree::Kind::Digitizer;
        if (isDigitizer && index >= 0) {
            // One sphere of the batched mesh
            const int verticesPerSphere = MeshFactory::sphereVertexCount();
            surface->second->setSelectedVertexRange((index / verticesPerSphere) * verticesPerSphere, verticesPerSphere);
        } else {
            surface->second->setSelectedRegion(regionId);
            surface->second->setSelected(true);
        }
    };
    if (hitNode != m_hoveredNode || hitIndex != m_hoveredIndex || hoveredSurfaceKey != m_hoveredSurfaceKey) {
        if (const auto surface = m_nodeSurfaces.find(m_hoveredNode); surface != m_nodeSurfaces.end()) {
            surface->second->setSelected(false);
            surface->second->setSelectedRegion(-1);
            surface->second->setSelectedVertexRange(-1, 0);
        } else if (const auto dipoles = m_nodeDipoles.find(m_hoveredNode); dipoles != m_nodeDipoles.end()) {
            dipoles->second->setSelected(m_hoveredIndex, false);
        }
        if (const auto hovered = m_surfaces.find(m_hoveredSurfaceKey); !m_hoveredSurfaceKey.empty() && hovered != m_surfaces.end()) {
            hovered->second->setSelected(false);
            hovered->second->setSelectedRegion(-1);
            hovered->second->setSelectedVertexRange(-1, 0);
        }
        m_hoveredNode = hitNode;
        m_hoveredIndex = hitIndex;
        m_hoveredSurfaceKey = hoveredSurfaceKey;
        if (m_nodeSurfaces.contains(m_hoveredNode)) {
            highlight(m_hoveredNode, m_hoveredIndex, hit.regionId);
        } else if (const auto dipoles = m_nodeDipoles.find(m_hoveredNode); dipoles != m_nodeDipoles.end()) {
            dipoles->second->setSelected(m_hoveredIndex, true);
        } else if (const auto hovered = m_surfaces.find(m_hoveredSurfaceKey); !m_hoveredSurfaceKey.empty() && hovered != m_surfaces.end()) {
            hovered->second->setSelected(true);
            hovered->second->setSelectedRegion(-1);
        }
    } else if (m_nodeSurfaces.contains(m_hoveredNode)) {
        highlight(m_hoveredNode, m_hoveredIndex, hit.regionId);
    } else if (const auto hovered = m_surfaces.find(m_hoveredSurfaceKey); !m_hoveredSurfaceKey.empty() && hovered != m_surfaces.end()) {
        hovered->second->setSelected(true);
    }
    requestUpdate();
}

//=============================================================================================================

bool BrainSceneView::intersectWorldRay(const Eigen::Vector3f& origin, const Eigen::Vector3f& direction, Eigen::Vector3f& hitPoint) const
{
    // The optical ray looks for the outermost shell: the BEM head first, even when hidden
    float closest = std::numeric_limits<float>::max();
    bool found = false;
    const auto test = [&](const BrainSurface& surface) {
        float distance = 0.0f;
        int vertex = -1;
        if (surface.intersects(origin, direction, distance, vertex) && distance < closest) {
            closest = distance;
            hitPoint = origin + distance * direction;
            found = true;
        }
    };
    if (const auto head = m_surfaces.find("bem_head"); head != m_surfaces.end() && head->second) {
        test(*head->second);
    }
    if (!found) {
        for (const auto& [key, surface] : m_surfaces) {
            if (surface && surface->isVisible()) {
                test(*surface);
            }
        }
    }
    return found;
}

//=============================================================================================================
// Removal
//=============================================================================================================

void BrainSceneView::removeSurfacesByPrefix(std::initializer_list<std::string_view> prefixes)
{
    const auto matches = [&prefixes](std::string_view key) {
        return std::ranges::any_of(prefixes, [key](std::string_view prefix) { return key.starts_with(prefix); });
    };
    // Tree nodes first: the view drops their surfaces when the tree reports the removal
    std::vector<int> nodes;
    for (const auto& [node, surface] : m_nodeSurfaces) {
        const auto entry = std::ranges::find_if(m_surfaces, [&surface](const auto& e) { return e.second == surface; });
        if (entry != m_surfaces.end() && matches(entry->first)) {
            nodes.push_back(node);
        }
    }
    for (const int node : nodes) {
        removeTreeNode(node);
    }
    for (auto it = m_surfaces.begin(); it != m_surfaces.end();) {
        it = matches(it->first) ? m_surfaces.erase(it) : std::next(it);
    }
    updateSceneBounds();
    m_vertexCountDirty = true;
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearSurfaces()
{
    m_activeSurface.reset();
    m_activeSurfaceType.clear();
    removeSurfacesByPrefix({"lh_", "rh_"});
}

//=============================================================================================================

void BrainSceneView::clearBem()
{
    removeSurfacesByPrefix({"bem_"});
}

//=============================================================================================================

void BrainSceneView::setElectrodeValues(const std::map<std::string, float>& values)
{
    if (!m_electrodes) {
        return;
    }
    m_electrodes->setContactValues(values);
    const auto surfaceOrNull = [this](const std::string& key) -> std::shared_ptr<BrainSurface> {
        const auto it = m_surfaces.find(key);
        return it == m_surfaces.end() ? nullptr : it->second;
    };
    // The values are painted onto the pial (or white) surface around the contacts
    for (const std::string hemi : {"lh", "rh"}) {
        std::shared_ptr<BrainSurface> anatomy = surfaceOrNull(hemi + "_pial");
        if (!anatomy) {
            anatomy = surfaceOrNull(hemi + "_white");
        }
        const std::vector<uint32_t> colors = anatomy ? m_electrodes->surfaceColors(anatomy->vertexPositions()) : std::vector<uint32_t>();
        for (const auto& [key, surface] : m_surfaces) {
            if (!key.starts_with(hemi + "_") || !surface || surface->tissueType() != BrainSurface::TissueBrain) {
                continue;
            }
            if (colors.size() == surface->vertexCount()) {
                surface->applySourceEstimateColors(colors);
            } else {
                surface->clearSourceEstimateColors();
            }
        }
    }
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearSourceEstimate()
{
    // An estimate still loading must not appear after it was cleared
    m_sourceSession.cancelLoading();
    m_sourceSession.stopStreaming();
    for (const auto& [key, surface] : m_surfaces) {
        if (key.starts_with("lh_") || key.starts_with("rh_")) {
            surface->clearSourceEstimateColors();
        }
    }
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearDipoles()
{
    m_dipoles.reset();
    std::vector<int> nodes;
    nodes.reserve(m_nodeDipoles.size());
    for (const auto& [node, dipoles] : m_nodeDipoles) {
        nodes.push_back(node);
    }
    for (const int node : nodes) {
        removeTreeNode(node);
    }
    m_nodeDipoles.clear();
    updateSceneBounds();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearSourceSpace()
{
    removeSurfacesByPrefix({"srcsp_"});
}

//=============================================================================================================

void BrainSceneView::setLiveMarkers(const std::vector<BrainMarker>& markers)
{
    for (auto it = m_surfaces.begin(); it != m_surfaces.end();) {
        it = it->first.starts_with("dig_live_") ? m_surfaces.erase(it) : std::next(it);
    }
    for (std::size_t i = 0; i < markers.size(); ++i) {
        auto surface = MeshFactory::createBatchedSpheres({markers[i].position}, markers[i].radius, markers[i].color);
        surface->setVisible(true);
        m_surfaces[std::format("{}{}", markers[i].transparent ? "dig_live_t_" : "dig_live_", i)] = surface;
    }
    // The camera stays where it is: no new scene bounds
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearLiveMarkers()
{
    if (std::erase_if(m_surfaces, [](const auto& entry) { return entry.first.starts_with("dig_live_"); }) > 0) {
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setLiveRay(const Eigen::Vector3f& from, const Eigen::Vector3f& to, Color color, float radius)
{
    auto surface = MeshFactory::createCylinder(from, to, radius, color);
    surface->setVisible(true);
    m_surfaces["dig_ray_0"] = surface;
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearLiveRay()
{
    if (m_surfaces.erase("dig_ray_0") > 0) {
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setProbeVisualization(const Eigen::Vector3f& tip, const Eigen::Vector3f& direction, float length, Color color, Color glowColor,
                                           const std::optional<Eigen::Quaternionf>& orientation)
{
    for (const char* key : kProbeKeys) {
        m_surfaces.erase(key);
    }
    const auto add = [this](const char* key, std::shared_ptr<BrainSurface> surface) {
        surface->setVisible(true);
        m_surfaces[key] = std::move(surface);
    };
    if (length > 0.0f && !direction.isZero()) {
        constexpr float kShaftRadius = 0.0015f;
        add("dig_probe_shaft", MeshFactory::createCylinder(tip, tip - direction * length, kShaftRadius, color));
    }
    // The tip is 1 mm, its glow 3 mm
    add("dig_probe_tip", MeshFactory::createBatchedSpheres({tip}, 0.0010f, color));
    if (glowColor.a > 0) {
        add("dig_probe_tipglow", MeshFactory::createBatchedSpheres({tip}, 0.003f, glowColor));
    }
    if (orientation) {
        const std::array<Eigen::Vector3f, 3> axes = {(*orientation * Eigen::Vector3f::UnitX()).normalized(), (*orientation * Eigen::Vector3f::UnitY()).normalized(),
                                                     (*orientation * Eigen::Vector3f::UnitZ()).normalized()};
        // Crosshair of hair-thin 8 mm arms and an axis frame of 12 mm arms, x red, y green, z blue
        static constexpr std::array<Color, 3> kAxisColors = {Color{255, 50, 50}, Color{50, 220, 50}, Color{80, 140, 255}};
        static constexpr std::array<const char*, 3> kCrossKeys = {"dig_probe_cross_x", "dig_probe_cross_y", "dig_probe_cross_z"};
        static constexpr std::array<const char*, 3> kAxisKeys = {"dig_probe_axis_x", "dig_probe_axis_y", "dig_probe_axis_z"};
        static constexpr std::array<const char*, 3> kPositiveKeys = {"dig_probe_axis_x_tip", "dig_probe_axis_y_tip", "dig_probe_axis_z_tip"};
        static constexpr std::array<const char*, 3> kNegativeKeys = {"dig_probe_axis_xn_tip", "dig_probe_axis_yn_tip", "dig_probe_axis_zn_tip"};
        constexpr float kCrossLength = 0.008f;
        constexpr float kCrossRadius = 0.0002f;
        constexpr float kAxisLength = 0.012f;
        constexpr float kAxisRadius = 0.0004f;
        for (std::size_t i = 0; i < axes.size(); ++i) {
            Color translucent = kAxisColors[i];
            translucent.a = 160;
            add(kCrossKeys[i], MeshFactory::createCylinder(tip - axes[i] * kCrossLength, tip + axes[i] * kCrossLength, kCrossRadius, translucent));
            const Eigen::Vector3f positiveEnd = tip + axes[i] * kAxisLength;
            const Eigen::Vector3f negativeEnd = tip - axes[i] * kAxisLength;
            add(kAxisKeys[i], MeshFactory::createCylinder(negativeEnd, positiveEnd, kAxisRadius, kAxisColors[i]));
            add(kPositiveKeys[i], MeshFactory::createBatchedSpheres({positiveEnd}, 0.0012f, kAxisColors[i]));
            Color dim = kAxisColors[i];
            dim.a = 120;
            add(kNegativeKeys[i], MeshFactory::createBatchedSpheres({negativeEnd}, 0.0006f, dim));
        }
    }
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearProbeVisualization()
{
    std::size_t removed = 0;
    for (const char* key : kProbeKeys) {
        removed += m_surfaces.erase(key);
    }
    if (removed > 0) {
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setStaticMarkers(const std::vector<BrainMarker>& markers)
{
    std::erase_if(m_surfaces, [](const auto& entry) { return entry.first.starts_with("dig_static_"); });
    for (std::size_t i = 0; i < markers.size(); ++i) {
        auto surface = MeshFactory::createBatchedSpheres({markers[i].position}, markers[i].radius, markers[i].color);
        surface->setVisible(true);
        m_surfaces[std::format("{}{}", markers[i].transparent ? "dig_static_t_" : "dig_static_", i)] = surface;
    }
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearStaticMarkers()
{
    if (std::erase_if(m_surfaces, [](const auto& entry) { return entry.first.starts_with("dig_static_"); }) > 0) {
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setLegend(std::vector<BrainViewOverlay::LegendEntry> entries)
{
    if (m_overlay.set_legend(std::move(entries))) {
        markOverlayDirty();
        requestUpdate();
    }
}

//=============================================================================================================

std::optional<Point> BrainSceneView::projectToPixel(const Eigen::Vector3f& position, int pixelWidth, int pixelHeight) const
{
    const std::vector<BrainScenePane> all = panes(pixelWidth, pixelHeight);
    if (all.empty()) {
        return std::nullopt;
    }
    const GPURect& viewport = all.front().viewport;
    return pixel_from_model(position, Rect{static_cast<double>(viewport.x), static_cast<double>(viewport.y), static_cast<double>(viewport.width), static_cast<double>(viewport.height)},
                            all.front().camera.pvm());
}

//=============================================================================================================

void BrainSceneView::setCameraFocusOverride(const Eigen::Vector3f& center, float size)
{
    m_cameraFocusOverride = true;
    m_cameraFocusCenter = center;
    m_cameraFocusSize = size;
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearCameraFocusOverride()
{
    if (!m_cameraFocusOverride) {
        return;
    }
    m_cameraFocusOverride = false;
    updateSceneBounds();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearSensors()
{
    m_devHeadTrans = Eigen::Matrix4f::Identity();
    m_hasDevHead = false;
    removeSurfacesByPrefix({"sens_", "dig_"});
}

//=============================================================================================================

void BrainSceneView::clearEvoked()
{
    m_fieldMapper.setEvoked(mne::Evoked());
    m_sensorSession.stopStreaming();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearTransformation()
{
    m_headToMriTrans = mne::Transform();
    refreshSensorTransforms();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::clearNetwork()
{
    m_network.reset();
    m_networkVisible = false;
    if (m_tree) {
        std::vector<int> networks;
        for (const int root : m_tree->children(-1)) {
            if (m_tree->node(root).kind == BrainSceneTree::Kind::Network) {
                networks.push_back(root);
            }
        }
        for (const int node : networks) {
            m_tree->remove(node);
        }
    }
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::stopAllStreaming()
{
    m_sourceSession.cancelLoading();
    m_sourceSession.stopStreaming();
    m_sensorSession.stopStreaming();
}

//=============================================================================================================
// Video overlay
//=============================================================================================================

void BrainSceneView::setVideoOverlayEnabled(bool enabled)
{
    if (m_video.enabled != enabled) {
        m_video.enabled = enabled;
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setVideoOverlayFocusPosition(const Eigen::Vector3f& position)
{
    m_video.focus = position;
    if (m_video.enabled) {
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setVideoOverlayUpHint(const Eigen::Vector3f& dir)
{
    m_video.upHint = dir;
    if (m_video.enabled) {
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setVideoOverlaySize(float meters)
{
    m_video.size = std::max(0.001f, meters);
    if (m_video.enabled) {
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setVideoOverlayOpacity(float opacity)
{
    m_video.opacity = std::clamp(opacity, 0.0f, 1.0f);
    if (m_video.enabled) {
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::pushVideoOverlayFrame(Image frame)
{
    if (frame.width <= 0 || frame.height <= 0) {
        return;
    }
    m_video.frame = std::move(frame);
    ++m_video.frameRevision;
    if (m_video.enabled) {
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setVideoDepthEnabled(bool enabled)
{
    m_video.depthEnabled = enabled;
    if (m_video.enabled) {
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setVideoDepthScale(float scale)
{
    m_video.depthScale = std::clamp(scale, 0.0f, 1.0f);
    if (m_video.enabled) {
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::setVideoDepthSteps(int steps)
{
    m_video.depthSteps = std::clamp(steps, 8, 64);
    if (m_video.enabled) {
        requestUpdate();
    }
}

//=============================================================================================================

void BrainSceneView::pushVideoDepthFrame(Image depthFrame)
{
    if (depthFrame.width <= 0 || depthFrame.height <= 0) {
        return;
    }
    m_video.depth = std::move(depthFrame);
    ++m_video.depthRevision;
    if (m_video.enabled && m_video.depthEnabled) {
        requestUpdate();
    }
}

//=============================================================================================================
// MRI slices and electrodes
//=============================================================================================================

void BrainSceneView::setSlice(int slotIndex, const MRISliceObject* slice)
{
    if (slotIndex < 0 || slotIndex >= kMaxSliceSlots) {
        return;
    }
    m_slices[static_cast<std::size_t>(slotIndex)] = slice;
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setSliceVisible(int slotIndex, bool visible)
{
    if (slotIndex < 0 || slotIndex >= kMaxSliceSlots) {
        return;
    }
    m_sliceVisible[static_cast<std::size_t>(slotIndex)] = visible;
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setMriSlicesVisible(bool visible)
{
    visibilityProfileForTarget(m_visualizationEditTarget).mriSlices = visible;
    saveMultiViewSettings();
    requestUpdate();
}

//=============================================================================================================

void BrainSceneView::setElectrodes(ElectrodeObject* electrodes)
{
    if (m_electrodes) {
        m_electrodes->setHoveredContact(-1);
    }
    m_electrodes = electrodes;
    requestUpdate();
}

//=============================================================================================================
// Overlay state
//=============================================================================================================

std::string BrainSceneView::overlayText(OverlayItem item, int viewport) const
{
    if (item == VerticalSeparator || item == HorizontalSeparator) {
        return {};
    }
    const BrainViewOverlay::Label* label = m_overlay.item(to_overlay_item(item), viewport);
    return label ? label->text : std::string();
}

//=============================================================================================================

PixelRect BrainSceneView::overlayGeometry(OverlayItem item, int viewport) const
{
    const BrainViewOverlay::Label* label = m_overlay.item(to_overlay_item(item), viewport);
    return label ? label->geometry : PixelRect{};
}

//=============================================================================================================

bool BrainSceneView::isOverlayItemVisible(OverlayItem item, int viewport) const
{
    const BrainViewOverlay::Label* label = m_overlay.item(to_overlay_item(item), viewport);
    return label && label->visible;
}
