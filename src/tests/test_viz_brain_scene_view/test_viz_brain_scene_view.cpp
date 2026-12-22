//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_brain_scene_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of the toolkit-free brain scene: BrainSceneTree (objects and their actions), MRISliceObject (slices
 *           of a volume, voxel lookup), BrainSceneView (tree objects, per-pane state and its persistence,
 *           frames, snapshots, picking of surfaces and MRI voxels, video overlay, markers, overlay labels), and
 *           the loading of source estimates while the surfaces move.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/brain/brain_scene_tree.h>
#include <mne/viz/brain/brain_scene_view.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/geometryinfo.h>
#include <mne/viz/brain/mesh_interpolation.h>
#include <mne/viz/brain/meshfactory.h>
#include <mne/viz/brain/mri_slice_object.h>
#include <mne/viz/brain/sourceestimateoverlay.h>
#include <mne/viz/brain/sourceestimatesession.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/host/settings_store.h>
#include <mne/connectivity/network/connectivity_network.h>
#include <mne/core/dig_point.h>
#include <mne/core/transform.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/inv/source_estimate.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/mri/mri_types.h>
#include <mne/mri/mri_volume.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Geometry>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <numbers>
#include <random>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

int g_failures = 0;

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

bool near(double a, double b, double tolerance = 1e-4)
{
    return std::abs(a - b) <= tolerance;
}

/** A folder of its own for the files of this run, removed at the end. */
class ScratchFolder
{
public:
    ScratchFolder()
    {
        std::random_device device;
        m_path = std::filesystem::temp_directory_path() / ("mne_test_brain_scene_view_" + std::to_string(device()));
        std::filesystem::create_directories(m_path);
    }
    ~ScratchFolder()
    {
        std::error_code error;
        std::filesystem::remove_all(m_path, error);
    }
    ScratchFolder(const ScratchFolder&) = delete;
    ScratchFolder& operator=(const ScratchFolder&) = delete;
    const std::filesystem::path& path() const
    {
        return m_path;
    }

private:
    std::filesystem::path m_path;
};

void put_be32(std::ofstream& out, std::uint32_t value)
{
    const std::array<char, 4> bytes = {static_cast<char>(value >> 24), static_cast<char>(value >> 16), static_cast<char>(value >> 8), static_cast<char>(value)};
    out.write(bytes.data(), bytes.size());
}

/** An octahedron of radius 50 mm around the origin as a FreeSurfer triangle file. */
mne::FreeSurferSurface octahedron(const std::filesystem::path& file)
{
    const std::array<Eigen::Vector3f, 6> vertices = {Eigen::Vector3f(50, 0, 0), Eigen::Vector3f(-50, 0, 0), Eigen::Vector3f(0, 50, 0),
                                                     Eigen::Vector3f(0, -50, 0), Eigen::Vector3f(0, 0, 50), Eigen::Vector3f(0, 0, -50)};
    const std::array<std::array<std::uint32_t, 3>, 8> faces = {{{0, 2, 4}, {2, 1, 4}, {1, 3, 4}, {3, 0, 4}, {2, 0, 5}, {1, 2, 5}, {3, 1, 5}, {0, 3, 5}}};
    {
        std::ofstream out(file, std::ios::binary);
        const std::array<char, 3> magic = {static_cast<char>(0xFF), static_cast<char>(0xFF), static_cast<char>(0xFE)};
        out.write(magic.data(), magic.size());
        out.write("created by test\n\n", 17);
        put_be32(out, static_cast<std::uint32_t>(vertices.size()));
        put_be32(out, static_cast<std::uint32_t>(faces.size()));
        for (const Eigen::Vector3f& v : vertices) {
            for (int i = 0; i < 3; ++i) {
                put_be32(out, std::bit_cast<std::uint32_t>(v[i]));
            }
        }
        for (const auto& face : faces) {
            for (const std::uint32_t index : face) {
                put_be32(out, index);
            }
        }
    }
    mne::FreeSurferSurface surface;
    mne::FreeSurferSurface::read(file, surface, false);
    return surface;
}

/** A 16^3 volume of 10 mm voxels centred at the origin whose grey values grow with x. */
mne::MRIVolume volume()
{
    constexpr int kSize = 16;
    mne::MRIVolume vol;
    vol.version = mne::MRI_MGH_VERSION;
    vol.width = kSize;
    vol.height = kSize;
    vol.depth = kSize;
    vol.nframes = 1;
    vol.xsize = 10.0f;
    vol.ysize = 10.0f;
    vol.zsize = 10.0f;
    vol.slices.resize(kSize);
    for (mne::MRISlice& slice : vol.slices) {
        slice.width = kSize;
        slice.height = kSize;
        slice.pixelFormat = FIFFV_MRI_PIXEL_BYTE;
        slice.pixels.resize(static_cast<std::size_t>(kSize) * static_cast<std::size_t>(kSize));
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                slice.pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(kSize) + static_cast<std::size_t>(x)] = static_cast<unsigned char>(x * 16);
            }
        }
    }
    return vol;
}

int draw_count(const GPUFrame& frame)
{
    int count = 0;
    for (const GPUPass& pass : frame.passes) {
        count += static_cast<int>(pass.draws.size());
    }
    return count;
}

bool any_lit(const Image& image)
{
    for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4) {
        if (image.rgba[i] > 20 || image.rgba[i + 1] > 20 || image.rgba[i + 2] > 20) {
            return true;
        }
    }
    return false;
}

PointerEvent pointer(PointerEvent::Type type, double x, double y)
{
    PointerEvent event;
    event.type = type;
    event.x = x;
    event.y = y;
    event.button = type == PointerEvent::Type::Move ? MouseButton::None : MouseButton::Left;
    event.buttons = type == PointerEvent::Type::Press ? MouseButtons::Left : MouseButtons::None;
    return event;
}

void click(BrainSceneView& view, double x, double y)
{
    view.handle_pointer(pointer(PointerEvent::Type::Press, x, y));
    view.handle_pointer(pointer(PointerEvent::Type::Release, x, y));
}

RenderSurfaceSize size_of(int width, int height)
{
    RenderSurfaceSize size;
    size.width = width;
    size.height = height;
    size.pixel_width = width;
    size.pixel_height = height;
    return size;
}

GPUFrameTarget target_of(int width, int height)
{
    GPUFrameTarget target;
    target.pixel_width = width;
    target.pixel_height = height;
    return target;
}


/** Tasks handed over from a loading thread, run when the test pumps them, as a host's event loop does. */
class TaskQueue
{
public:
    Dispatcher dispatcher()
    {
        return [this](std::function<void()> task) {
            const std::scoped_lock lock(m_mutex);
            m_tasks.push_back(std::move(task));
        };
    }

    /** Runs the queued tasks; returns whether there were any. */
    bool pump()
    {
        std::vector<std::function<void()>> tasks;
        {
            const std::scoped_lock lock(m_mutex);
            tasks.swap(m_tasks);
        }
        for (std::function<void()>& task : tasks) {
            task();
        }
        return !tasks.empty();
    }

private:
    std::mutex m_mutex;
    std::vector<std::function<void()>> m_tasks;
};

/** A rotation about z by @p degrees followed by a translation by @p shift, a display transform of a surface. */
Eigen::Matrix4f rigid_transform(float degrees, const Eigen::Vector3f& shift)
{
    Eigen::Matrix4f transform = Eigen::Matrix4f::Identity();
    transform.topLeftCorner<3, 3>() = Eigen::AngleAxisf(degrees * std::numbers::pi_v<float> / 180.0f, Eigen::Vector3f::UnitZ()).toRotationMatrix();
    transform.topRightCorner<3, 1>() = shift;
    return transform;
}

/**
 * The interpolation matrix of the left hemisphere a session computes for the estimate in @p stc on @p surface, which
 * @p move moves on this thread while the loading thread maps the estimate.
 */
std::shared_ptr<Eigen::SparseMatrix<float>> loaded_interpolation(const std::filesystem::path& stc, const std::shared_ptr<BrainSurface>& surface,
                                                                 const std::function<void(BrainSurface&, int)>& move)
{
    TaskQueue queue;
    SourceEstimateSession session(queue.dispatcher());
    const std::map<std::string, std::shared_ptr<BrainSurface>> surfaces = {{"lh_inflated", surface}};
    CHECK(session.load(stc, {}, surfaces, "inflated"));
    for (int step = 0; step < 40; ++step) {
        move(*surface, step);
    }
    CHECK(session.finishLoading());
    // The result the loading thread handed over is of an older load now and changes nothing
    queue.pump();
    CHECK(session.isLoaded() && !session.isLoading());
    return session.overlay() ? session.overlay()->interpolationMatLh() : nullptr;
}

//=============================================================================================================

void test_mri_slice_object()
{
    const mne::MRIVolume vol = volume();
    std::vector<MRISliceObject> slices = MRISliceObject::orthogonal(vol, Eigen::Vector3f::Zero());
    CHECK(slices.size() == 3);
    if (slices.size() != 3) {
        return;
    }
    CHECK(slices[0].orientation() == mne::SliceOrientation::Axial);
    CHECK(slices[1].orientation() == mne::SliceOrientation::Coronal);
    CHECK(slices[2].orientation() == mne::SliceOrientation::Sagittal);
    for (const MRISliceObject& slice : slices) {
        CHECK(slice.hasImage());
        CHECK(slice.revision() != 0);
        // The volume's centre voxel lies at the crosshair
        const Eigen::Vector3f voxel = slice.voxelAt(Eigen::Vector3f::Zero());
        CHECK(near(voxel.x(), 8.0) && near(voxel.y(), 8.0) && near(voxel.z(), 8.0));
    }
    CHECK(slices[0].revision() != slices[1].revision());

    // A ray along -z from above hits the axial slice at the origin
    const std::optional<float> distance = slices[0].intersect(Eigen::Vector3f(0.0f, 0.0f, 1.0f), Eigen::Vector3f(0.0f, 0.0f, -1.0f));
    CHECK(distance.has_value() && near(*distance, 1.0f, 1e-3));
    // ... misses it beyond its corners, and a ray along the plane misses too
    CHECK(!slices[0].intersect(Eigen::Vector3f(1.0f, 0.0f, 1.0f), Eigen::Vector3f(0.0f, 0.0f, -1.0f)).has_value());
    CHECK(!slices[0].intersect(Eigen::Vector3f(-1.0f, 0.0f, 0.0f), Eigen::Vector3f(1.0f, 0.0f, 0.0f)).has_value());
    const Eigen::Vector2f uv = slices[0].textureCoordinates(Eigen::Vector3f::Zero());
    CHECK(near(uv.x(), 0.5, 0.05) && near(uv.y(), 0.5, 0.05));
    CHECK(std::isnan(slices[0].intensityAt(Eigen::Vector3f(1.0f, 1.0f, 0.0f))));
    CHECK(slices[0].intensityAt(Eigen::Vector3f::Zero()) >= 0.0f);

    // Window, opacity and the unit-square transform
    MRISliceObject& axial = slices[0];
    axial.setWindowLevel(0.4f, 0.2f);
    CHECK(near(axial.windowCenter(), 0.4) && near(axial.windowWidth(), 0.2));
    axial.setOpacity(3.0f);
    CHECK(near(axial.opacity(), 1.0));
    const Eigen::Matrix4f toWorld = axial.sliceToWorld();
    const std::array<float, 20> quad = axial.quad();
    CHECK(near(toWorld(0, 3), quad[0]) && near(toWorld(1, 3), quad[1]) && near(toWorld(2, 3), quad[2]));
    CHECK(quad[3] == 0.0f && quad[8] == 1.0f && quad[14] == 1.0f && quad[19] == 1.0f);

    // A slice placed by its voxel indices
    MRISliceObject placed;
    CHECK(!placed.hasImage());
    placed.setSlice(Image::transparent(4, 2), mne::SliceOrientation::Coronal, 3, Eigen::Matrix4d::Identity());
    const std::array<float, 20> placedQuad = placed.quad();
    CHECK(placedQuad[1] == 3.0f && placedQuad[5] == 4.0f && placedQuad[12] == 2.0f);
    CHECK(placed.sliceIndex() == 3);
    CHECK(near(placed.voxelAt(Eigen::Vector3f(1.0f, 2.0f, 3.0f)).y(), 2.0));

    const mne::MRIVolume invalid;
    CHECK(MRISliceObject::orthogonal(invalid, Eigen::Vector3f::Zero()).empty());
}

//=============================================================================================================

void test_scene_tree(const ScratchFolder& folder)
{
    BrainSceneTree tree;
    std::vector<BrainSceneTree::Change> changes;
    const int listener = tree.addListener([&changes](const BrainSceneTree::Change& change) { changes.push_back(change); });

    const mne::FreeSurferSurface surface = octahedron(folder.path() / "lh.white");
    const int lhWhite = tree.addSurface("sample", "lh", "white", surface);
    const int rhWhite = tree.addSurface("sample", "rh", "white", surface);
    CHECK(tree.find({"sample", "lh", "white"}) == lhWhite);
    CHECK(tree.find({"sample", "rh", "white"}) == rhWhite);
    CHECK(tree.find({"sample", "lh", "pial"}) == -1);
    CHECK(tree.node(lhWhite).kind == BrainSceneTree::Kind::Surface);
    CHECK(tree.text(tree.parent(lhWhite)) == "lh");
    CHECK(tree.children(-1).size() == 1);
    // Subject, hemisphere and surface on the left, hemisphere and surface on the right
    CHECK(std::ranges::count_if(changes, [](const auto& c) { return c.type == BrainSceneTree::Change::Type::Inserted; }) == 5);
    CHECK(!tree.addAnnotation("sample", "xh", mne::FreeSurferAnnotation()));

    mne::BEMSurface head;
    head.id = 4;
    const int bem = tree.addBemSurface("sample", "head", head);
    CHECK(tree.node(bem).kind == BrainSceneTree::Kind::BEM);
    CHECK(tree.node(bem).color.r == 128 && tree.node(bem).color.g == 77);

    std::array<BrainSceneTree::Sensor, 2> sensors;
    sensors[0].name = "EEG 001";
    sensors[0].data.position = Eigen::Vector3f(0.0f, 0.0f, 0.1f);
    sensors[1].name = "EEG 002";
    sensors[1].data.position = Eigen::Vector3f(0.0f, 0.1f, 0.0f);
    const int eeg = tree.addSensors("EEG", sensors, FIFFV_COORD_HEAD).value_or(-1);
    CHECK(tree.children(eeg).size() == 2);

    std::vector<mne::DigPoint> points(4);
    points[0].kind = FIFFV_POINT_CARDINAL;
    points[0].ident = FIFFV_POINT_NASION;
    points[1].kind = FIFFV_POINT_HPI;
    points[2].kind = FIFFV_POINT_EXTRA;
    points[3].kind = FIFFV_POINT_EXTRA;
    for (mne::DigPoint& point : points) {
        point.coord_frame = FIFFV_COORD_HEAD;
    }
    const int digitizer = tree.addDigitizerData(points).value_or(-1);
    CHECK(tree.children(digitizer).size() == 3);
    const int cardinal = tree.find({"Digitizer", "Cardinal"});
    CHECK(cardinal >= 0);
    if (cardinal >= 0) {
        const auto& data = std::get<BrainSceneTree::PointData>(tree.node(cardinal).payload);
        CHECK(data.names.size() == 1 && data.names[0] == "Nasion");
        CHECK(data.kind == BrainSceneTree::DigitizerKind::Cardinal);
    }
    const int extra = tree.find({"Digitizer", "Extra"});
    CHECK(extra >= 0 && std::get<BrainSceneTree::PointData>(tree.node(extra).payload).positions.size() == 2);
    CHECK(tree.addDigitizerData({}) == -1);

    const int network = tree.addNetwork(mne::ConnectivityNetwork(), "My Network");
    CHECK(std::get<std::string>(tree.node(network).payload) == "net_my_network");

    // Actions: a group hides what it holds; colour and opacity combine
    changes.clear();
    tree.setVisible(digitizer, false);
    CHECK(!tree.node(cardinal).visible && !tree.node(digitizer).visible);
    CHECK(changes.size() == 4);
    tree.setColor(bem, Color{10, 20, 30, 200});
    tree.setAlpha(bem, 0.5f);
    const Color effective = tree.effectiveColor(bem);
    CHECK(effective.r == 10 && effective.a == 100);
    tree.setAlpha(bem, 7.0f);
    CHECK(tree.node(bem).alpha == 1.0f);
    Eigen::Matrix4f shift = Eigen::Matrix4f::Identity();
    shift(0, 3) = 0.01f;
    tree.setTransform(lhWhite, shift);
    CHECK(tree.node(lhWhite).transform(0, 3) == 0.01f);
    CHECK(changes.back().property == BrainSceneTree::Property::Transform);

    // The item tree shows the same structure
    CHECK(tree.items().count() == tree.count());
    CHECK(tree.items().node(lhWhite).text == "white");
    const std::vector<int> order = tree.nodes();
    CHECK(static_cast<int>(order.size()) == tree.count() && order.front() == tree.children(-1).front());

    const int before = tree.count();
    tree.remove(eeg);
    CHECK(tree.count() == before - 3);
    CHECK(!tree.contains(eeg));
    tree.removeListener(listener);
    changes.clear();
    tree.clear();
    CHECK(tree.count() == 0 && changes.empty());
}

//=============================================================================================================

void test_view_follows_tree(const ScratchFolder& folder)
{
    BrainSceneTree tree;
    BrainSceneView view;
    view.setTree(&tree);
    const mne::FreeSurferSurface surface = octahedron(folder.path() / "lh.pial");
    const int lh = tree.addSurface("sample", "lh", "pial", surface);
    tree.addSurface("sample", "rh", "pial", surface);
    std::array<BrainSceneTree::Sensor, 1> sensors;
    sensors[0].name = "EEG 001";
    const int eeg = tree.addSensors("EEG", sensors, FIFFV_COORD_HEAD).value_or(-1);
    CHECK(view.surfaces().contains("lh_pial") && view.surfaces().contains("rh_pial"));
    CHECK(std::ranges::any_of(view.surfaces(), [](const auto& entry) { return entry.first.starts_with("sens_eeg_"); }));
    CHECK(view.surfaces().at("lh_pial")->hemi() == 0);

    tree.setVisible(lh, false);
    CHECK(!view.surfaces().at("lh_pial")->isVisible());
    tree.setVisible(lh, true);
    CHECK(view.surfaces().at("lh_pial")->isVisible());

    tree.remove(eeg);
    CHECK(std::ranges::none_of(view.surfaces(), [](const auto& entry) { return entry.first.starts_with("sens_"); }));

    // Clearing goes through the tree; empty groups go with it
    view.clearSurfaces();
    CHECK(!view.surfaces().contains("lh_pial"));
    CHECK(tree.count() == 0);

    // A tree attached later shows what it already holds; detaching removes it from the view
    BrainSceneTree filled;
    filled.addSurface("sample", "lh", "pial", surface);
    view.setTree(&filled);
    CHECK(view.surfaces().contains("lh_pial"));
    view.setTree(nullptr);
    CHECK(view.surfaces().empty());
    CHECK(filled.count() == 3);
}

//=============================================================================================================

void test_panes_and_settings()
{
    MemorySettingsStore store;
    {
        BrainSceneView view(immediate_dispatcher(), &store);
        int counted = 0;
        int targetSeen = -2;
        view.callbacks().view_count_changed = [&counted](int count) {
            counted = count;
        };
        view.callbacks().visualization_edit_target_changed = [&targetSeen](int target) {
            targetSeen = target;
        };
        CHECK(view.viewMode() == BrainSceneView::SingleView);
        view.setViewCount(3);
        CHECK(counted == 3);
        CHECK(view.viewMode() == BrainSceneView::MultiView);
        CHECK(view.visualizationEditTarget() == 0 && targetSeen == 0);
        CHECK(view.isViewportEnabled(2) && !view.isViewportEnabled(3));

        // Each pane keeps its own render state
        const std::string paneZeroShader = view.shaderModeForTarget(0);
        view.setVisualizationEditTarget(1);
        view.setShaderMode("Holographic");
        view.setHemiVisible(0, false);
        view.setActiveSurface("inflated");
        CHECK(view.shaderModeForTarget(1) == "Holographic");
        CHECK(view.shaderModeForTarget(0) == paneZeroShader && paneZeroShader != "Holographic");
        CHECK(!view.objectVisibleForTarget("lh", 1) && view.objectVisibleForTarget("lh", 0));
        CHECK(view.activeSurfaceForTarget(1) == "inflated");
        view.setViewportCameraPreset(2, 5);
        CHECK(view.viewportCameraPreset(2) == 5);
        CHECK(view.viewportCameraPreset(9) == -1);
        view.syncBemShadersToBrainShaders();
        CHECK(view.bemShaderModeForTarget(1) == "Holographic");
        view.setInfoPanelVisible(false);
    }
    // ... and gets it back from the store
    BrainSceneView restored(immediate_dispatcher(), &store);
    CHECK(restored.viewCount() == 3);
    CHECK(restored.viewMode() == BrainSceneView::MultiView);
    CHECK(restored.shaderModeForTarget(1) == "Holographic");
    CHECK(restored.viewportCameraPreset(2) == 5);
    CHECK(!restored.isInfoPanelVisible());
    restored.resetAllSubViewState();
    CHECK(restored.shaderModeForTarget(1) != "Holographic");
    restored.setViewCount(1);
    CHECK(restored.viewMode() == BrainSceneView::SingleView && restored.visualizationEditTarget() == -1);
}

//=============================================================================================================

void test_preset_menu()
{
    // Without a callback a click on a pane's name opens the view's own menu of the camera presets, drawn over the
    // scene, so it looks and works the same in every host
    BrainSceneView view;
    view.resize(size_of(800, 600));
    view.setViewCount(4);
    SoftwareRenderer renderer;
    const GPUFrameTarget target = target_of(800, 600);
    const Image closed = renderer.render(view.frame(target), view.resources());
    // The label follows the name of the pane's preset
    const auto clickName = [&view] {
        const PixelRect name = view.overlayGeometry(BrainSceneView::ViewportNameLabel, 1);
        click(view, name.x + name.width / 2.0, name.y + name.height / 2.0);
    };
    clickName();
    CHECK(view.isPresetMenuOpen());
    const Image open = renderer.render(view.frame(target), view.resources());
    CHECK(open.rgba != closed.rgba);

    // Escape closes it and keeps the preset; Home and Return choose the first preset, Top
    const int preset = view.viewportCameraPreset(1);
    CHECK(preset != 0);
    KeyEvent key;
    key.key = Key::Escape;
    view.handle_key(key);
    CHECK(!view.isPresetMenuOpen() && view.viewportCameraPreset(1) == preset);
    clickName();
    key.key = Key::Home;
    view.handle_key(key);
    key.key = Key::Return;
    view.handle_key(key);
    CHECK(!view.isPresetMenuOpen() && view.viewportCameraPreset(1) == 0);

    // A press outside the menu closes it without reaching the panes
    clickName();
    const int edited = view.visualizationEditTarget();
    CHECK(view.isPresetMenuOpen());
    click(view, 700.0, 500.0);
    CHECK(!view.isPresetMenuOpen() && view.visualizationEditTarget() == edited);

    // An application with its own menu takes the request instead
    int requested = -1;
    view.callbacks().preset_menu_requested = [&requested](int viewport, Point) {
        requested = viewport;
    };
    clickName();
    CHECK(requested == 1 && !view.isPresetMenuOpen());
}

//=============================================================================================================

void test_frames_picking_and_overlay(const ScratchFolder& folder)
{
    BrainSceneTree tree;
    BrainSceneView view;
    view.setTree(&tree);
    view.resize(size_of(320, 240));

    // An empty view draws its overlay only
    CHECK(draw_count(view.frame(target_of(320, 240))) <= 1);

    const mne::FreeSurferSurface surface = octahedron(folder.path() / "lh.white");
    const int lh = tree.addSurface("sample", "lh", "white", surface);
    view.setActiveSurface("white");
    const int withSurface = draw_count(view.frame(target_of(320, 240)));
    CHECK(withSurface >= 2);
    CHECK(any_lit(view.snapshot(160, 120)));

    // Hovering the centre names the hemisphere; a click picks a cortical vertex
    std::vector<PickResult> picks;
    view.callbacks().picked = [&picks](const PickResult& pick) {
        picks.push_back(pick);
    };
    std::string hovered;
    view.callbacks().hovered_region_changed = [&hovered](const std::string& name) {
        hovered = name;
    };
    view.handle_pointer(pointer(PointerEvent::Type::Move, 160, 120));
    CHECK(hovered == "Left Hemisphere");
    CHECK(view.overlayText(BrainSceneView::RegionLabel) == "Left Hemisphere");
    click(view, 160, 120);
    CHECK(picks.size() == 1 && picks.back().kind == PickKind::CorticalVertex && picks.back().hemisphere == 0);

    // Behind the hidden surface lie the MRI slices: the click picks a voxel
    const mne::MRIVolume vol = volume();
    const std::vector<MRISliceObject> slices = MRISliceObject::orthogonal(vol, Eigen::Vector3f::Zero());
    for (int i = 0; i < 3; ++i) {
        view.setSlice(i, &slices[static_cast<std::size_t>(i)]);
    }
    CHECK(draw_count(view.frame(target_of(320, 240))) >= withSurface + 3);
    tree.setVisible(lh, false);
    click(view, 160, 120);
    CHECK(!picks.empty() && picks.back().kind == PickKind::MriVoxel);
    if (!picks.empty() && picks.back().kind == PickKind::MriVoxel) {
        const Eigen::Vector3f voxel = picks.back().voxel;
        CHECK(near(voxel.x(), 8.0, 0.6) && near(voxel.y(), 8.0, 0.6) && near(voxel.z(), 8.0, 0.6));
        CHECK(picks.back().sliceOrientation >= 0 && picks.back().label.starts_with("MRI "));
        CHECK(view.lastPick().kind == PickKind::MriVoxel);
        CHECK(picks.back().world.norm() < 0.02f);
    }
    // Slices hidden in the pane are not picked
    view.setMriSlicesVisible(false);
    click(view, 160, 120);
    CHECK(picks.back().kind == PickKind::None);
    view.setMriSlicesVisible(true);
    for (int i = 0; i < 3; ++i) {
        view.setSliceVisible(i, false);
        view.setSlice(i, nullptr);
    }

    // The video overlay draws once enabled and fed, and clamps its settings
    tree.setVisible(lh, true);
    const int beforeVideo = draw_count(view.frame(target_of(320, 240)));
    view.setVideoOverlayEnabled(true);
    CHECK(view.isVideoOverlayEnabled());
    CHECK(draw_count(view.frame(target_of(320, 240))) == beforeVideo);
    Image frame = Image::transparent(8, 8);
    std::ranges::fill(frame.rgba, std::uint8_t{200});
    view.pushVideoOverlayFrame(frame);
    view.pushVideoOverlayFrame(Image{});
    view.setVideoOverlaySize(-1.0f);
    view.setVideoOverlayOpacity(3.0f);
    view.setVideoDepthScale(-1.0f);
    view.setVideoDepthSteps(1000);
    view.setVideoOverlayFocusPosition(Eigen::Vector3f(0.0f, 0.0f, 0.06f));
    view.setVideoOverlayUpHint(Eigen::Vector3f::UnitY());
    CHECK(draw_count(view.frame(target_of(320, 240))) == beforeVideo + 1);
    view.setVideoDepthEnabled(true);
    view.pushVideoDepthFrame(frame);
    CHECK(draw_count(view.frame(target_of(320, 240))) == beforeVideo + 1);
    view.setVideoOverlayEnabled(false);

    // Markers, probe and ray are surfaces of their own and leave with their clear
    view.setLiveMarkers({BrainMarker{Eigen::Vector3f(0.0f, 0.0f, 0.06f), Color{255, 0, 0}, 0.003f, false}, BrainMarker{}});
    view.setStaticMarkers({BrainMarker{}});
    view.setLiveRay(Eigen::Vector3f::Zero(), Eigen::Vector3f::UnitZ() * 0.1f, Color::white());
    view.setProbeVisualization(Eigen::Vector3f::Zero(), Eigen::Vector3f::UnitZ(), 0.05f, Color::white(), Color{0, 255, 255, 80}, Eigen::Quaternionf::Identity());
    CHECK(view.surfaces().contains("dig_live_0") && view.surfaces().contains("dig_static_0") && view.surfaces().contains("dig_ray_0"));
    CHECK(view.surfaces().contains("dig_probe_axis_z_tip") && view.surfaces().contains("dig_probe_tipglow"));
    view.clearLiveMarkers();
    view.clearStaticMarkers();
    view.clearLiveRay();
    view.clearProbeVisualization();
    CHECK(std::ranges::none_of(view.surfaces(), [](const auto& entry) { return entry.first.starts_with("dig_"); }));

    // Static markers are in world coordinates: a head to MRI transform set after them does not move them, and the
    // camera framing them projects their centre to the centre of a frame
    const Eigen::Vector3f markerAt(0.01f, 0.02f, 0.06f);
    view.setStaticMarkers({BrainMarker{markerAt, Color{40, 180, 70}, 0.005f, false}});
    view.setTransformation(mne::Transform(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, Eigen::Matrix3f::Identity(), Eigen::Vector3f(0.0f, 0.03f, 0.0f)));
    Eigen::Vector3f low;
    Eigen::Vector3f high;
    view.surfaces().at("dig_static_0")->boundingBox(low, high);
    CHECK(((low + high) * 0.5f - markerAt).norm() < 1e-6f);
    view.clearTransformation();
    view.setCameraFocusOverride(markerAt, 0.1f);
    const std::optional<Point> projected = view.projectToPixel(markerAt, 320, 240);
    CHECK(projected && std::abs(projected->x - 160.0) < 0.5 && std::abs(projected->y - 120.0) < 0.5);
    view.clearCameraFocusOverride();
    view.clearStaticMarkers();
    // The legend goes to the overlay; an empty one removes it
    view.setLegend({{"nasion, digitized", Color{40, 180, 70}, false, 0.8}, {"MRI fiducials (glass)", Color{220, 220, 220}, true, 1.0}});
    CHECK(view.legend().size() == 2 && view.legend()[1].ring);
    view.setLegend({});
    CHECK(view.legend().empty());

    // The automated rotation turns the single view's camera while the host ticks
    const Eigen::Quaternionf before = view.cameraRotation();
    view.setAutomatedRotation(true);
    CHECK(view.tick(1000) && view.tick(1033));
    CHECK(!before.isApprox(view.cameraRotation()));
    view.setAutomatedRotation(false);
    CHECK(!view.tick(1066) && !view.automatedRotation());
    view.setCameraFocusOverride(Eigen::Vector3f::Zero(), 0.05f);
    view.clearCameraFocusOverride();

    // Snapshots on disk
    CHECK(view.savePng(folder.path() / "shots" / "brain.png", 120, 90, "white"));
    CHECK(std::filesystem::exists(folder.path() / "shots" / "brain.png") && std::filesystem::file_size(folder.path() / "shots" / "brain.png") > 100);
    view.resize(size_of(100, 80));
    CHECK(view.takeScreenshot(folder.path() / "screenshot.png"));

    // The world ray of an optical tracker hits the visible surface
    Eigen::Vector3f hit = Eigen::Vector3f::Zero();
    CHECK(view.intersectWorldRay(Eigen::Vector3f(0.0f, 0.0f, 1.0f), Eigen::Vector3f(0.0f, 0.0f, -1.0f), hit));
    CHECK(near(hit.z(), 0.05, 1e-3));
    CHECK(!view.intersectWorldRay(Eigen::Vector3f(0.0f, 0.0f, 1.0f), Eigen::Vector3f(0.0f, 0.0f, 1.0f), hit));
}

//=============================================================================================================

void test_overlay_labels()
{
    BrainSceneView view;
    view.resize(size_of(400, 300));
    view.setViewCount(4);
    CHECK(view.isOverlayItemVisible(BrainSceneView::ViewportNameLabel, 0));
    CHECK(view.isOverlayItemVisible(BrainSceneView::VerticalSeparator) && view.isOverlayItemVisible(BrainSceneView::HorizontalSeparator));
    CHECK(view.overlayText(BrainSceneView::VerticalSeparator).empty());
    const PixelRect name = view.overlayGeometry(BrainSceneView::ViewportNameLabel, 1);
    CHECK(name.width > 0 && name.height > 0);

    // A click on a pane's name opens the view's menu of presets; with a callback it asks the application
    const double x = name.x + name.width / 2.0;
    const double y = name.y + name.height / 2.0;
    click(view, x, y);
    CHECK(view.isPresetMenuOpen());
    KeyEvent escape;
    escape.key = Key::Escape;
    view.handle_key(escape);
    CHECK(!view.isPresetMenuOpen());
    int menuPane = -1;
    view.callbacks().preset_menu_requested = [&menuPane](int viewport, Point) {
        menuPane = viewport;
    };
    click(view, x, y);
    CHECK(menuPane == 1);

    view.showSingleView();
    CHECK(!view.isOverlayItemVisible(BrainSceneView::VerticalSeparator));
    view.showMultiView();
    view.resetMultiViewLayout();
    view.resetViewportCameraState(0);
    view.resetSingleViewCameraState();
    view.setViewportEnabled(3, false);
    CHECK(!view.isViewportEnabled(3));
}

//=============================================================================================================

void test_source_estimate_while_surfaces_move(const ScratchFolder& folder)
{
    // An estimate of three sources on a sphere of 642 vertices and 50 mm radius
    const std::filesystem::path stc = folder.path() / "moving-lh.stc";
    Eigen::MatrixXd data(3, 2);
    data << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0;
    const std::vector<mne::VertexIndex> vertices{mne::VertexIndex(0), mne::VertexIndex(40), mne::VertexIndex(300)};
    CHECK(mne::SourceEstimate(data, vertices, 0.0f, 0.01f).write(stc).has_value());
    const auto sphere = [] {
        return MeshFactory::createSphere(Eigen::Vector3f::Zero(), 0.05f, Color{200, 200, 200, 255}, 3);
    };

    // The geodesic interpolation on the surface as loaded
    const std::shared_ptr<BrainSurface> still = sphere();
    const auto reference = loaded_interpolation(stc, still, [](BrainSurface&, int) {});
    CHECK(reference && reference->rows() == 642 && reference->cols() == 3);
    if (!reference) {
        return;
    }
    CHECK(std::abs(reference->coeff(40, 1) - 1.0f) < 1e-6f);
    // ... equal to the matrix computed directly from the surface as loaded, as the session did before it copied it
    const auto direct = GeometryInfo::scdcInterpolationMat(still->verticesAsMatrix(), still->computeNeighbors(), vertices, MeshInterpolation::cubic, 0.05);
    CHECK(direct && Eigen::SparseMatrix<float>(*direct - *reference).norm() == 0.0f);

    // Display transforms before and during the loading, as the view moves the inflated hemispheres apart and a node
    // of the scene tree moves: the estimate is mapped on the surface as loaded all the same
    const std::shared_ptr<BrainSurface> moving = sphere();
    moving->applyTransform(rigid_transform(30.0f, Eigen::Vector3f(0.02f, -0.01f, 0.005f)));
    moving->translateX(-0.0025f - moving->maxX());
    const auto moved = loaded_interpolation(stc, moving, [](BrainSurface& surface, int step) {
        surface.applyTransform(rigid_transform(static_cast<float>(step), Eigen::Vector3f(0.001f * static_cast<float>(step), 0.0f, 0.0f)));
        surface.translateX(0.0025f - surface.minX());
    });
    CHECK(moved && moved->rows() == reference->rows() && moved->cols() == reference->cols());
    if (moved) {
        const Eigen::SparseMatrix<float> difference = *moved - *reference;
        CHECK(difference.norm() == 0.0f);
    }
}

//=============================================================================================================

void test_view_loads_while_hemispheres_move(const ScratchFolder& folder)
{
    // Both hemispheres as pial and inflated surfaces; the view moves the inflated ones apart when it shows them
    BrainSceneTree tree;
    TaskQueue queue;
    BrainSceneView view(queue.dispatcher());
    view.setTree(&tree);
    const mne::FreeSurferSurface surface = octahedron(folder.path() / "lh.inflated");
    CHECK(surface.rr().rows() == 6);
    const int lhInflated = tree.addSurface("sample", "lh", "inflated", surface);
    tree.addSurface("sample", "rh", "inflated", surface);
    tree.addSurface("sample", "lh", "pial", surface);
    tree.addSurface("sample", "rh", "pial", surface);
    view.setActiveSurface("inflated");
    const auto& left = view.surfaces().at("lh_inflated");
    const auto& right = view.surfaces().at("rh_inflated");
    const auto generation = left->geometryStream().generation;
    view.setActiveSurface("inflated");
    const int white = tree.addSurface("sample", "lh", "white", surface);
    tree.setTransform(white, rigid_transform(30.0f, Eigen::Vector3f::Zero()));
    CHECK(left->geometryStream().generation == generation);
    CHECK(std::abs(left->maxX() + 0.0025f) < 1e-6f && std::abs(right->minX() - 0.0025f) < 1e-6f);

    const std::filesystem::path lhStc = folder.path() / "octahedron-lh.stc";
    const std::filesystem::path rhStc = folder.path() / "octahedron-rh.stc";
    Eigen::MatrixXd data(2, 3);
    data << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0;
    CHECK(mne::SourceEstimate(data, {mne::VertexIndex(0), mne::VertexIndex(4)}, 0.0f, 0.01f).write(lhStc).has_value());
    CHECK(mne::SourceEstimate(data, {mne::VertexIndex(1), mne::VertexIndex(5)}, 0.0f, 0.01f).write(rhStc).has_value());
    int loaded = -1;
    view.callbacks().source_estimate_loaded = [&loaded](int numTimePoints) {
        loaded = numTimePoints;
    };
    CHECK(view.loadSourceEstimate(lhStc, rhStc));
    for (int step = 0; step < 20; ++step) {
        view.setActiveSurface(step % 2 == 0 ? "pial" : "inflated");
        tree.setTransform(lhInflated, rigid_transform(static_cast<float>(step), Eigen::Vector3f::Zero()));
    }
    CHECK(view.finishSourceEstimateLoading());
    queue.pump();
    CHECK(loaded == 3);
    CHECK(view.stcNumTimePoints() == 3);
}

//=============================================================================================================

void test_view_shows_the_estimate_asked_for_last(const ScratchFolder& folder)
{
    // A subject opened while an estimate is shown loads it; an estimate opened right after must replace that loading
    BrainSceneTree tree;
    TaskQueue queue;
    BrainSceneView view(queue.dispatcher());
    view.setTree(&tree);
    const mne::FreeSurferSurface surface = octahedron(folder.path() / "lh.pial");
    tree.addSurface("sample", "lh", "pial", surface);
    tree.addSurface("sample", "rh", "pial", surface);
    view.setActiveSurface("pial");
    const auto write = [&folder](const std::string& stem, Eigen::Index samples) {
        const Eigen::MatrixXd data = Eigen::MatrixXd::Constant(2, samples, 1.0);
        CHECK(mne::SourceEstimate(data, {mne::VertexIndex(0), mne::VertexIndex(4)}, 0.0f, 0.01f).write(folder.path() / (stem + "-lh.stc")).has_value());
        CHECK(mne::SourceEstimate(data, {mne::VertexIndex(1), mne::VertexIndex(5)}, 0.0f, 0.01f).write(folder.path() / (stem + "-rh.stc")).has_value());
    };
    write("first", 3);
    write("last", 5);
    int loaded = -1;
    view.callbacks().source_estimate_loaded = [&loaded](int numTimePoints) {
        loaded = numTimePoints;
    };
    CHECK(view.loadSourceEstimate(folder.path() / "first-lh.stc", folder.path() / "first-rh.stc"));
    CHECK(view.loadSourceEstimate(folder.path() / "last-lh.stc", folder.path() / "last-rh.stc"));
    CHECK(view.finishSourceEstimateLoading());
    queue.pump();
    CHECK(loaded == 5);
    CHECK(view.stcNumTimePoints() == 5);
    // An estimate cleared while it loads does not appear afterwards
    loaded = -1;
    CHECK(view.loadSourceEstimate(folder.path() / "first-lh.stc", folder.path() / "first-rh.stc"));
    view.clearSourceEstimate();
    static_cast<void>(view.finishSourceEstimateLoading());
    queue.pump();
    CHECK(loaded == -1);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const ScratchFolder folder;
    test_mri_slice_object();
    test_scene_tree(folder);
    test_view_follows_tree(folder);
    test_panes_and_settings();
    test_preset_menu();
    test_frames_picking_and_overlay(folder);
    test_overlay_labels();
    test_source_estimate_while_surfaces_move(folder);
    test_view_loads_while_hemispheres_move(folder);
    test_view_shows_the_estimate_asked_for_last(folder);
    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All brain scene view tests passed\n");
    return 0;
}
