//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_brain_scene_integration.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Tests of the brain scene of mne_viz with the sample data: BrainSceneView and BrainSceneTree (loading,
 *           transforms, picking, panes, live overlays, streaming), the source estimate and sensor stream sessions,
 *           the interpolation and data workers, BrainSurface, DipoleObject, NetworkObject, SourceEstimateOverlay
 *           and PolylineObject. Everything runs on the CPU; a task queue on the test thread stands in for the event
 *           loop the worker results are delivered through.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/call_recorder.h"
#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/channels/ieeg/ieeg_implantation.h>
#include <mne/connectivity/network/connectivity_network.h>
#include <mne/core/dig_point.h>
#include <mne/core/evoked.h>
#include <mne/core/transform_set.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/fs/label.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/fwd/field_map.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/inv/dipole_fit/dipole.h>
#include <mne/inv/dipole_fit/ecd.h>
#include <mne/inv/source_estimate.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/viz/brain/brain_scene_tree.h>
#include <mne/viz/brain/brain_scene_view.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/dipoleobject.h>
#include <mne/viz/brain/meshfactory.h>
#include <mne/viz/brain/electrodeobject.h>
#include <mne/viz/brain/networkobject.h>
#include <mne/viz/brain/polylineobject.h>
#include <mne/viz/brain/sensorfieldmapper.h>
#include <mne/viz/brain/sourceestimateoverlay.h>
#include <mne/viz/brain/sourceestimatesession.h>
#include <mne/viz/brain/streams/sensor_data_worker.h>
#include <mne/viz/brain/streams/sensor_interpolation_matrix_worker.h>
#include <mne/viz/brain/streams/sensor_stream.h>
#include <mne/viz/brain/streams/sensorstreamsession.h>
#include <mne/viz/brain/streams/source_data_worker.h>
#include <mne/viz/brain/streams/source_interpolation_matrix_worker.h>
#include <mne/viz/brain/streams/source_stream.h>
#include <mne/viz/brain/streams/stc_loading_worker.h>
#include <mne/viz/brain/viewstate.h>
#include <mne/viz/figures/colormap.h>
#include <mne/viz/figures/source_colormap.h>
#include <mne/viz/host/settings_store.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <format>
#include <numbers>
#include <numeric>
#include <utility>
#include <cstdint>
#include <system_error>
#include <array>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne;

namespace
{

constexpr Color kGray{128, 128, 128, 255};

/** Runs worker results on the test thread when it processes @p receiver, as qt::queued_dispatcher does through the
 *  event loop. */
Dispatcher queuedOn(mne::test::TaskQueue& receiver)
{
    return receiver.dispatcher();
}

std::filesystem::path dataPath(const std::string& relative)
{
    return mne::executable_dir() / ".." / "resources" / "data" / "mne-cpp-test-data" / mne::path_from_utf8(relative);
}

RenderSurfaceSize sizeOf(int width, int height)
{
    RenderSurfaceSize size;
    size.width = width;
    size.height = height;
    size.pixel_width = width;
    size.pixel_height = height;
    return size;
}

PointerEvent pointer(PointerEvent::Type type, double x, double y, MouseButtons buttons)
{
    PointerEvent event;
    event.type = type;
    event.x = x;
    event.y = y;
    event.button = type == PointerEvent::Type::Move ? MouseButton::None : MouseButton::Left;
    event.buttons = buttons;
    return event;
}

/** A press and a release of the left button at (@p x, @p y). */
void click(BrainSceneView& view, double x, double y)
{
    view.handle_pointer(pointer(PointerEvent::Type::Press, x, y, MouseButtons::Left));
    view.handle_pointer(pointer(PointerEvent::Type::Release, x, y, MouseButtons::None));
}

/** The node ids of @p kind in @p tree. */
std::vector<int> nodesOf(const BrainSceneTree& tree, BrainSceneTree::Kind kind)
{
    std::vector<int> ids;
    for (const int id : tree.nodes()) {
        if (tree.node(id).kind == kind) {
            ids.push_back(id);
        }
    }
    return ids;
}

/** An image of @p width x @p height filled with @p color. */
Image solid(int width, int height, Color color)
{
    Image image = Image::transparent(width, height);
    for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4) {
        image.rgba[i] = color.r;
        image.rgba[i + 1] = color.g;
        image.rgba[i + 2] = color.b;
        image.rgba[i + 3] = color.a;
    }
    return image;
}

/** A closed axis-aligned box of half-width @p half around the origin as a BEM surface. */
mne::BEMSurface boxBem(int id, float half)
{
    mne::BEMSurface bem;
    bem.id = id;
    bem.rr.resize(8, 3);
    for (int i = 0; i < 8; ++i) {
        bem.rr.row(i) << ((i & 1) ? half : -half), ((i & 2) ? half : -half), ((i & 4) ? half : -half);
    }
    bem.itris.resize(12, 3);
    bem.itris << 0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4, 2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5;
    return bem;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestVizBrainSceneIntegration
 *
 * @brief Tests the brain scene of mne_viz headlessly with the sample data.
 */
class TestVizBrainSceneIntegration
{
public:
    //=========================================================================================================
    /**
     * The view's setters and queries work without a host; loaders need a tree; dipoles, sensors and fiducials
     * follow the head <-> MRI transform and the transforms of their tree nodes.
     */
    void brainView_constructAndSetters();

    //=========================================================================================================
    /**
     * Panes: the count, enabled panes, presets, and a splitter drag that moves the pane boundary and persists.
     */
    void brainView_multiViewApi();

    //=========================================================================================================
    /**
     * Shader, surface, visibility and lighting setters; screenshots render on the CPU and create missing folders.
     */
    void brainView_appearanceSetters();

    //=========================================================================================================
    /**
     * The tree groups digitizer points, sensors, BEM surfaces, dipoles, source spaces and networks.
     */
    void brainSceneTree_objects();

    //=========================================================================================================
    /**
     * Hovering names BEM compartments; hidden or removed surfaces are not picked.
     */
    void brainView_pickLabels();

    //=========================================================================================================
    /**
     * Live ray, live and static markers and the probe are pickable; video overlay settings are kept.
     */
    void brainView_liveOverlays();

    //=========================================================================================================
    /**
     * Streaming API without data, and a sensor field on a scalp that streams, is picked and is cleared.
     */
    void brainView_streamingApi();

    //=========================================================================================================
    /**
     * Each clear* removes exactly its objects and tree nodes; loading again works.
     */
    void brainView_clearRemovesObjectsAndRows();

    //=========================================================================================================
    /**
     * A left click reports the surface point under the pointer; releasing after a drag does not; the tree's
     * visibility and transforms apply; electrode values paint the surface; the wheel zoom persists.
     */
    void brainView_clickVersusDrag();

    //=========================================================================================================
    /**
     * The HPI head movement path accepts positions, ignores degenerate input and can be cleared.
     */
    void brainView_headMovementPath();

    void rtSourceInterpolationMatWorker_basics();
    void rtSensorInterpolationMatWorker_basics();
    void sourceEstimateSession_basics();
    void sensorStreamSession_basics();
    void stcLoadingWorker_basics();
    void brainSurface_advanced();
    void dipoleObject_basics();
    void rtWorkers_extended();
    void rtDataWorkers_basics();
    void dipoleObject_extended();
    void dipoleObject_deterministicColors();
    void networkObject_thresholdAndInstances();
    void sourceEstimateOverlay_colorsSurface();
    void polylineObject_segments();
};

//=============================================================================================================

void TestVizBrainSceneIntegration::brainView_constructAndSetters()
{
    BrainSceneView view;
    view.resize(sizeOf(800, 600));

    MNE_VERIFY(view.viewCount() > 0);
    MNE_VERIFY(view.isInfoPanelVisible());
    view.setInitialCameraRotation(Eigen::Quaternionf(Eigen::AngleAxisf(static_cast<float>(std::numbers::pi / 2.0), Eigen::Vector3f::UnitY())));
    view.setVisualizationEditTarget(0);
    view.setInfoPanelVisible(false);
    MNE_VERIFY(!view.isInfoPanelVisible());
    view.setInfoPanelVisible(true);
    MNE_VERIFY(view.isInfoPanelVisible());

    // Without surfaces the per-pane queries still answer
    MNE_VERIFY(!view.activeSurfaceForTarget(0).empty());
    MNE_VERIFY(!view.shaderModeForTarget(0).empty());
    MNE_VERIFY(!view.bemShaderModeForTarget(0).empty());
    MNE_VERIFY(!view.overlayModeForTarget(0).empty());
    MNE_VERIFY(!view.megFieldMapOnHeadForTarget(0));

    // A missing file and a FIFF file without averages hold no evoked sets
    MNE_VERIFY(BrainSceneView::probeEvokedSets("/nonexistent/path.fif").empty());
    MNE_VERIFY(BrainSceneView::probeEvokedSets(dataPath(std::string("subjects/sample/bem/sample-oct-6-src.fif"))).empty());
    view.setMegHelmetOverride("");

    // Loaders register their data in the tree: without a tree they refuse, a network still renders
    mne::TemporaryDirectory dir;
    mne::ECD ecd;
    ecd.valid = true;
    ecd.time = 0.1f;
    ecd.rd = Eigen::Vector3f(0.0f, 0.0f, 0.05f);
    ecd.Q = Eigen::Vector3f(1e-8f, 0.0f, 0.0f);
    ecd.good = 0.9f;
    mne::Dipole dipoles;
    dipoles.push_back(ecd);
    const std::filesystem::path dipPath(dir.file_path("one.dip"));
    MNE_VERIFY(dipoles.save_dipoles_dip(dipPath));
    mne::ConnectivityNetwork network("Coherence");
    network.add_node(Eigen::Vector3f::Zero());
    network.add_node(Eigen::Vector3f::Constant(0.01f));
    network.add_edge(mne::NetworkEdge(0, 1, Eigen::MatrixXd::Constant(1, 1, 0.5)));
    // Nodes of an unknown frame are not drawn; these stand on the surfaces, in MRI coordinates
    MNE_VERIFY(!view.loadNetwork(network, "Coherence"));
    network.set_frame(FIFFV_COORD_MRI);
    const std::filesystem::path avePath = dataPath(std::string("MEG/sample/sample_audvis-ave.fif"));
    const std::filesystem::path fwdPath = dataPath(std::string("Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif"));
    const std::filesystem::path transPath = dataPath(std::string("MEG/sample/all-trans.fif"));
    MNE_VERIFY(!view.loadSensors(avePath));
    MNE_VERIFY(!view.loadDipoles(dipPath));
    MNE_VERIFY(!view.loadSourceSpace(fwdPath));
    MNE_VERIFY(view.loadNetwork(network, "Coherence"));

    // Dipoles alone frame the camera: the view centre looks at an off-axis dipole
    {
        mne::ECD offAxis = ecd;
        offAxis.rd = Eigen::Vector3f(0.08f, 0.06f, 0.05f);
        mne::Dipole offAxisSet;
        offAxisSet.push_back(offAxis);
        const std::filesystem::path offAxisPath(dir.file_path("off-axis.dip"));
        MNE_VERIFY(offAxisSet.save_dipoles_dip(offAxisPath));
        BrainSceneTree dipTree;
        BrainSceneView dipView;
        dipView.setTree(&dipTree);
        dipView.resize(sizeOf(800, 600));
        dipView.showSingleView();
        dipView.setDipoleVisible(true);
        MNE_VERIFY(dipView.loadDipoles(offAxisPath));
        std::string hovered;
        dipView.callbacks().hovered_region_changed = [&](const std::string& name) {
            hovered = name;
        };
        dipView.castRay(Point{400, 300});
        MNE_VERIFY(!hovered.empty());
    }

    BrainSceneTree tree;
    BrainSceneView modelView;
    modelView.setTree(&tree);
    modelView.resize(sizeOf(800, 600));
    MNE_VERIFY(modelView.loadDipoles(dipPath));
    MNE_VERIFY(modelView.loadSensors(avePath));
    MNE_VERIFY(modelView.loadNetwork(network, "Coherence"));
    MNE_VERIFY(tree.children(-1).size() >= 3);

    // Cardinal fiducials come in head coordinates, in MRI ones once the head <-> MRI transform is loaded
    // (MNE-Python: apply_trans(invert_transform(mri_head_t), dig[k]["r"]))
    std::map<int, mne::Position> fiducials = modelView.cardinalFiducials();
    MNE_COMPARE(fiducials.size(), std::size_t(3));
    MNE_VERIFY(std::fabs(fiducials[FIFFV_POINT_LPA].r().x() + 0.07137661f) < 1e-6f);
    MNE_COMPARE(fiducials[FIFFV_POINT_LPA].frame(), FIFFV_COORD_HEAD);
    MNE_VERIFY(!modelView.loadTransformation(std::filesystem::path(dir.file_path("missing-trans.fif"))));
    MNE_VERIFY(modelView.loadTransformation(transPath));
    // The helmet follows the transform in either order of loading, into MRI coordinates
    {
        BrainSceneTree laterTree;
        BrainSceneView later;
        later.setTree(&laterTree);
        MNE_VERIFY(later.loadTransformation(transPath));
        MNE_VERIFY(later.loadSensors(avePath));
        const Eigen::MatrixX3f before = modelView.surfaces().at("sens_surface_meg")->vertexPositions();
        const Eigen::MatrixX3f after = later.surfaces().at("sens_surface_meg")->vertexPositions();
        MNE_COMPARE(after.rows(), before.rows());
        MNE_VERIFY((after - before).cwiseAbs().maxCoeff() < 1e-6f);
        later.clearTransformation();
        MNE_VERIFY((later.surfaces().at("sens_surface_meg")->vertexPositions() - before).rowwise().norm().mean() > 0.01f);
    }
    // The dipole (head coordinates) follows the transform like the sensors: a ray through the view centre
    // picks it only where MNE-Python's apply_trans puts head (0, 0, 50) mm, 41 mm from the untransformed spot
    modelView.showSingleView();
    modelView.setDipoleVisible(true);
    std::string hovered;
    modelView.callbacks().hovered_region_changed = [&](const std::string& name) {
        hovered = name;
    };
    const auto dipoleHitAt = [&](const Eigen::Vector3f& centre) {
        modelView.setCameraFocusOverride(centre, 0.05f);
        modelView.castRay(Point{400, 300});
        return hovered.starts_with("Dipoles");
    };
    MNE_VERIFY(dipoleHitAt(Eigen::Vector3f(0.00381462f, -0.01784828f, 0.0130306f)));
    MNE_VERIFY(!dipoleHitAt(Eigen::Vector3f(0.0f, 0.0f, 0.05f)));
    modelView.clearTransformation();
    MNE_VERIFY(dipoleHitAt(Eigen::Vector3f(0.0f, 0.0f, 0.05f)));
    // Hiding the dipole set in the tree hides it
    const std::vector<int> dipoleNodes = nodesOf(tree, BrainSceneTree::Kind::Dipoles);
    MNE_COMPARE(dipoleNodes.size(), std::size_t(1));
    const int dipoleNode = dipoleNodes.front();
    MNE_VERIFY(!dipoleHitAt(Eigen::Vector3f(0.00381462f, -0.01784828f, 0.0130306f)));
    tree.setVisible(dipoleNode, false);
    MNE_VERIFY(!dipoleHitAt(Eigen::Vector3f(0.0f, 0.0f, 0.05f)));
    tree.setVisible(dipoleNode, true);
    MNE_VERIFY(dipoleHitAt(Eigen::Vector3f(0.0f, 0.0f, 0.05f)));
    // The node transform moves the dipoles in head coordinates, before head -> MRI:
    // MNE-Python apply_trans puts head (0, 0, 150) mm at MRI (7.3, -76.1, 94.2) mm
    Eigen::Matrix4f shift = Eigen::Matrix4f::Identity();
    shift(2, 3) = 0.1f;
    tree.setTransform(dipoleNode, shift);
    MNE_VERIFY(!dipoleHitAt(Eigen::Vector3f(0.0f, 0.0f, 0.05f)));
    MNE_VERIFY(dipoleHitAt(Eigen::Vector3f(0.0f, 0.0f, 0.15f)));
    MNE_VERIFY(modelView.loadTransformation(transPath));
    MNE_VERIFY(!dipoleHitAt(Eigen::Vector3f(0.00381462f, -0.01784828f, 0.0130306f)));
    MNE_VERIFY(dipoleHitAt(Eigen::Vector3f(0.00730404f, -0.07614912f, 0.09420224f)));
    tree.setTransform(dipoleNode, Eigen::Matrix4f::Identity());
    MNE_VERIFY(dipoleHitAt(Eigen::Vector3f(0.00381462f, -0.01784828f, 0.0130306f)));
    modelView.clearCameraFocusOverride();

    fiducials = modelView.cardinalFiducials();
    const std::map<int, Eigen::Vector3f> expected{{FIFFV_POINT_LPA, Eigen::Vector3f(-0.06925742f, 0.01058946f, -0.02500086f)},
                                                  {FIFFV_POINT_NASION, Eigen::Vector3f(0.00337909f, 0.09465942f, 0.03225918f)},
                                                  {FIFFV_POINT_RPA, Eigen::Vector3f(0.07728562f, 0.01205367f, -0.03024882f)}};
    for (const auto& [kind, position] : expected) {
        MNE_VERIFY2((fiducials[kind].r() - position).norm() < 1e-6f && fiducials[kind].frame() == FIFFV_COORD_MRI, std::format("{}", kind));
    }
    modelView.clearTransformation();
    MNE_VERIFY(std::fabs(modelView.cardinalFiducials()[FIFFV_POINT_LPA].r().x() + 0.07137661f) < 1e-6f);

    // The head <-> MRI transform is found wherever it sits in the file; a file without one is refused
    mne::TransformSet allTrans;
    MNE_VERIFY(read_trans_chain(transPath, allTrans) > 0);
    const mne::Transform devHead(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Eigen::Matrix3f::Identity(), Eigen::Vector3f(0.0f, 0.0f, 0.04f));
    const std::string reordered = mne::utf8_from_path(dir.file_path("mri-head-first-trans.fif"));
    const std::string devOnly = mne::utf8_from_path(dir.file_path("dev-head-trans.fif"));
    for (const std::string& path : {reordered, devOnly}) {
        auto stream = mne::FIFFStream::start_file(path);
        MNE_VERIFY(stream);
        if (path == reordered) {
            stream->write_coord_trans(allTrans.head_surf_RAS_t.inverted());
        }
        stream->write_coord_trans(devHead);
        stream->end_file();
    }
    MNE_VERIFY(modelView.loadTransformation(std::filesystem::path(reordered)));
    fiducials = modelView.cardinalFiducials();
    for (const auto& [kind, position] : expected) {
        MNE_VERIFY2((fiducials[kind].r() - position).norm() < 1e-6f && fiducials[kind].frame() == FIFFV_COORD_MRI, std::format("{}", kind));
    }
    MNE_VERIFY(!modelView.loadTransformation(std::filesystem::path(devOnly)));
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainView_multiViewApi()
{
    MemorySettingsStore settings;
    BrainSceneView view(immediate_dispatcher(), &settings);
    view.resize(sizeOf(800, 600));
    view.showSingleView();
    view.showMultiView();
    view.setViewCount(1);
    view.setViewCount(2);
    view.setViewCount(4);
    MNE_COMPARE(view.viewCount(), 4);
    view.resetMultiViewLayout();

    view.setViewportEnabled(0, true);
    view.setViewportEnabled(0, false);
    MNE_VERIFY(!view.isViewportEnabled(0));
    view.setViewportCameraPreset(0, 1);
    MNE_COMPARE(view.viewportCameraPreset(0), 1);

    // Dragging the vertical splitter of the 2x2 layout from the centre to 500 px moves the pane boundary:
    // x = 450 then lies in the first pane instead of the second, also in a view opened afterwards
    view.setViewportEnabled(0, true);
    view.resetMultiViewLayout();
    view.setViewCount(4);
    const auto paneAt = [](BrainSceneView& target, double x, double y) {
        click(target, x, y);
        return target.visualizationEditTarget();
    };
    MNE_COMPARE(paneAt(view, 450, 100), 1);
    int clicked = 0;
    view.callbacks().surface_point_clicked = [&](const Eigen::Vector3f&) {
        ++clicked;
    };
    view.handle_pointer(pointer(PointerEvent::Type::Press, 400, 100, MouseButtons::Left));
    view.handle_pointer(pointer(PointerEvent::Type::Move, 500, 100, MouseButtons::Left));
    view.handle_pointer(pointer(PointerEvent::Type::Release, 500, 100, MouseButtons::None));
    MNE_COMPARE(clicked, 0);
    BrainSceneView reopened(immediate_dispatcher(), &settings);
    reopened.resize(sizeOf(800, 600));
    MNE_COMPARE(paneAt(reopened, 450, 100), 0);
    MNE_COMPARE(paneAt(view, 450, 100), 0);
    view.resetMultiViewLayout();
    MNE_COMPARE(paneAt(view, 450, 100), 1);
    view.showSingleView();
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainView_appearanceSetters()
{
    BrainSceneView view;
    view.resize(sizeOf(320, 240));
    std::vector<std::string> shaders;
    view.callbacks().shader_mode_changed = [&](const std::string& mode) {
        shaders.push_back(mode);
    };

    view.setShaderMode("Holographic");
    view.setShaderMode("Standard");
    MNE_COMPARE(shaders.size(), std::size_t(2));
    MNE_COMPARE(view.shaderModeForTarget(-1), std::string("Standard"));
    view.setBemShaderMode("Holographic");
    view.syncBemShadersToBrainShaders();
    MNE_COMPARE(view.bemShaderModeForTarget(-1), std::string("Standard"));

    view.setActiveSurface("inflated");
    MNE_COMPARE(view.activeSurfaceForTarget(-1), std::string("inflated"));
    view.setActiveSurface("orig");
    view.setVisualizationMode("Annotation");
    view.setVisualizationMode("Surface");
    MNE_COMPARE(view.overlayModeForTarget(-1), std::string("Surface"));

    view.setHemiVisible(0, true);
    view.setHemiVisible(1, false);
    view.setBemVisible("BEM", true);
    view.setBemHighContrast(false);
    view.setSensorVisible("MEG", true);
    view.setSensorTransEnabled(false);
    view.setDipoleVisible(false);
    view.setNetworkVisible(false);
    MNE_VERIFY(!view.objectVisibleForTarget("network", -1));
    view.setNetworkThreshold(0.5);
    view.setNetworkColormap("jet");
    view.setLightingEnabled(true);
    view.setLightingEnabled(false);

    // Screenshots render on the CPU, so they are written without a GPU, creating missing folders
    mne::TemporaryDirectory shots;
    const std::filesystem::path shot = shots.file_path("sub/view.png");
    MNE_VERIFY(view.takeScreenshot(shot));
    MNE_VERIFY(std::filesystem::exists(shot));
    std::error_code removed;
    std::filesystem::remove_all(shots.file_path("sub"), removed);
    const std::filesystem::path cwd = std::filesystem::current_path();
    std::filesystem::current_path(shots.path());
    MNE_VERIFY(view.saveSnapshot());
    MNE_VERIFY(!std::filesystem::is_empty(shots.path()));
    std::filesystem::current_path(cwd);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainSceneTree_objects()
{
    BrainSceneTree tree;
    MNE_COMPARE(tree.count(), 0);

    // Empty input adds nothing
    MNE_COMPARE(tree.addDigitizerData({}).value(), -1);
    MNE_COMPARE(tree.count(), 0);

    // One point of each kind: a category node each, the points counted together
    const auto point = [](int kind, int ident, float x, float y, float z) {
        mne::DigPoint dig;
        dig.kind = kind;
        dig.ident = ident;
        dig.coord_frame = FIFFV_COORD_HEAD;
        dig.r[0] = x;
        dig.r[1] = y;
        dig.r[2] = z;
        return dig;
    };
    const auto nasion = point(FIFFV_POINT_CARDINAL, FIFFV_POINT_NASION, 0.0f, 0.08f, 0.0f);
    const auto lpa = point(FIFFV_POINT_CARDINAL, FIFFV_POINT_LPA, -0.07f, 0.0f, 0.0f);
    const auto hpi = point(FIFFV_POINT_HPI, 1, 0.01f, 0.01f, 0.06f);
    const auto eeg = point(FIFFV_POINT_EEG, 1, 0.02f, 0.02f, 0.07f);
    const auto extra = point(FIFFV_POINT_EXTRA, 1, 0.03f, 0.03f, 0.05f);
    const std::vector<mne::DigPoint> points{nasion, lpa, hpi, eeg, extra};
    // Points of another frame than head or MRI, or of two frames, are not placed
    auto mriPoint = extra;
    mriPoint.coord_frame = FIFFV_COORD_MRI;
    MNE_VERIFY(!tree.addDigitizerData({nasion, lpa, hpi, eeg, mriPoint}).has_value());
    auto devicePoint = nasion;
    devicePoint.coord_frame = FIFFV_COORD_DEVICE;
    MNE_VERIFY(!tree.addDigitizerData({devicePoint}).has_value());
    MNE_COMPARE(tree.count(), 0);
    MNE_VERIFY(tree.addDigitizerData(points).value() >= 0);
    const std::vector<int> categories = nodesOf(tree, BrainSceneTree::Kind::Digitizer);
    MNE_COMPARE(categories.size(), std::size_t(4));
    std::size_t total = 0;
    for (const int id : categories) {
        const auto* data = std::get_if<BrainSceneTree::PointData>(&tree.node(id).payload);
        MNE_VERIFY(data);
        total += data->positions.size();
    }
    MNE_COMPARE(total, std::size_t(5));

    // Sensors group under their type; an empty list adds only the group
    const int megGroup = tree.addSensors("MEG", {}, FIFFV_COORD_HEAD).value();
    MNE_VERIFY(megGroup >= 0);
    MNE_VERIFY(tree.children(megGroup).empty());
    BrainSceneTree::Sensor sensor;
    sensor.name = "Sensor1";
    MNE_VERIFY(!tree.addSensors("MEG", std::vector<BrainSceneTree::Sensor>{sensor}, FIFFV_COORD_DEVICE).has_value());
    const int eegGroup = tree.addSensors("EEG", std::vector<BrainSceneTree::Sensor>{sensor}, FIFFV_COORD_HEAD).value();
    MNE_COMPARE(tree.children(eegGroup).size(), std::size_t(1));
    MNE_COMPARE(tree.text(tree.children(eegGroup).front()), std::string("Sensor1"));
    MNE_COMPARE(nodesOf(tree, BrainSceneTree::Kind::Sensor).size(), std::size_t(1));

    // BEM surfaces group under their subject
    mne::BEMSurface head;
    head.id = 4;
    const int headNode = tree.addBemSurface("SubjectA", "head", head);
    MNE_VERIFY(headNode >= 0);
    MNE_COMPARE(tree.text(headNode), std::string("head"));
    mne::BEMSurface outer;
    outer.id = 3;
    tree.addBemSurface("SubjectA", "outer_skull", outer);
    mne::BEMSurface unknown;
    unknown.id = 99;
    tree.addBemSurface("SubjectB", "unknown_bem", unknown);
    MNE_COMPARE(nodesOf(tree, BrainSceneTree::Kind::BEM).size(), std::size_t(3));
    MNE_COMPARE(tree.parent(headNode), tree.find({"SubjectA"}));

    // Networks keep their name, or a default one
    mne::ConnectivityNetwork coherence("Coherence");
    const int netNode = tree.addNetwork(coherence, "TestNet");
    MNE_VERIFY(netNode >= 0);
    MNE_COMPARE(tree.text(netNode), std::string("TestNet"));
    MNE_VERIFY(tree.addNetwork(mne::ConnectivityNetwork("PLV"), "") >= 0);

    // Empty dipole sets and source spaces are accepted without objects to show
    tree.addDipoles(mne::Dipole());
    tree.addSourceSpace(mne::SourceSpaces());

    // Visibility cascades to the children; removal takes the subtree
    const int subject = tree.find({"SubjectA"});
    tree.setVisible(subject, false);
    MNE_VERIFY(!tree.node(headNode).visible);
    tree.remove(subject);
    MNE_VERIFY(!tree.contains(headNode));
    MNE_COMPARE(nodesOf(tree, BrainSceneTree::Kind::BEM).size(), std::size_t(1));
    tree.clear();
    MNE_COMPARE(tree.count(), 0);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainView_pickLabels()
{
    // Two nested BEM boxes around the origin: a ray through the view centre enters the outer one first
    BrainSceneTree tree;
    BrainSceneView view;
    view.setTree(&tree);
    view.resize(sizeOf(800, 600));
    view.showSingleView();
    std::string hovered;
    view.callbacks().hovered_region_changed = [&](const std::string& name) {
        hovered = name;
    };
    // Named alike, as a BEM file is often added; each compartment is known by its BEM id and keeps its own surface
    const int outer = tree.addBemSurface("sample", "BEM", boxBem(FIFFV_BEM_SURF_ID_HEAD, 0.08f));
    tree.addBemSurface("sample", "BEM", boxBem(FIFFV_BEM_SURF_ID_BRAIN, 0.04f));
    view.setCameraFocusOverride(Eigen::Vector3f::Zero(), 0.2f);
    click(view, 400, 300);
    MNE_COMPARE(hovered, std::string("BEM: Head"));
    MNE_COMPARE(view.lastPick().kind, PickKind::Bem);
    MNE_COMPARE(view.lastPick().label, std::string("BEM: Head"));

    // Hidden surfaces are not picked; a ray beside the boxes misses
    tree.setVisible(outer, false);
    view.castRay(Point{400, 300});
    MNE_COMPARE(hovered, std::string("BEM: Inner skull"));
    // The compartment name reaches the head whatever the node is called
    tree.setVisible(outer, true);
    view.setBemVisible("head", false);
    view.castRay(Point{400, 300});
    MNE_COMPARE(hovered, std::string("BEM: Inner skull"));
    view.setBemVisible("head", true);
    tree.setVisible(outer, false);
    view.castRay(Point{2, 2});
    MNE_VERIFY(hovered.empty());

    // The geometry answers world rays directly, from the head even when it is hidden: the outer box face at z = 0.08
    Eigen::Vector3f hit;
    MNE_VERIFY(view.intersectWorldRay(Eigen::Vector3f(0.01f, 0.01f, 1.0f), Eigen::Vector3f(0.0f, 0.0f, -1.0f), hit));
    MNE_VERIFY((hit - Eigen::Vector3f(0.01f, 0.01f, 0.08f)).norm() < 1e-5f);
    view.clearBem();
    view.castRay(Point{400, 300});
    MNE_VERIFY(hovered.empty());
    MNE_VERIFY(!view.intersectWorldRay(Eigen::Vector3f(0.01f, 0.01f, 1.0f), Eigen::Vector3f(0.0f, 0.0f, -1.0f), hit));
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainView_liveOverlays()
{
    // Live ray, probe and markers are pickable scene surfaces; each clear call removes exactly its own kind
    BrainSceneView view;
    const auto hitAtZ = [&](float z) {
        Eigen::Vector3f hit;
        return view.intersectWorldRay(Eigen::Vector3f(-1.0f, 0.0f, z), Eigen::Vector3f(1.0f, 0.0f, 0.0f), hit) && std::fabs(hit.z() - z) < 1e-3f;
    };
    const Color yellow{255, 255, 0, 255};
    MNE_VERIFY(!hitAtZ(0.15f));
    view.setLiveRay(Eigen::Vector3f(0.0f, 0.0f, 0.1f), Eigen::Vector3f(0.0f, 0.0f, 0.2f), yellow, 0.002f);
    MNE_VERIFY(hitAtZ(0.15f));
    view.setLiveRay(Eigen::Vector3f(0.0f, 0.0f, 0.3f), Eigen::Vector3f(0.0f, 0.0f, 0.4f), yellow, 0.002f);
    MNE_VERIFY(!hitAtZ(0.15f));
    MNE_VERIFY(hitAtZ(0.35f));
    view.clearLiveRay();
    MNE_VERIFY(!hitAtZ(0.35f));

    BrainMarker marker;
    marker.position = Eigen::Vector3f(0.0f, 0.0f, 0.5f);
    marker.color = Color{255, 0, 0, 255};
    marker.radius = 0.01f;
    view.setLiveMarkers({marker});
    marker.position = Eigen::Vector3f(0.0f, 0.0f, 0.6f);
    view.setStaticMarkers({marker});
    MNE_VERIFY(hitAtZ(0.5f) && hitAtZ(0.6f));
    view.clearLiveMarkers();
    MNE_VERIFY(!hitAtZ(0.5f) && hitAtZ(0.6f));
    view.clearStaticMarkers();
    MNE_VERIFY(!hitAtZ(0.6f));

    view.setProbeVisualization(Eigen::Vector3f(0.0f, 0.0f, 0.7f), Eigen::Vector3f(0.0f, 0.0f, 1.0f), 0.05f, Color{0, 0, 255, 255},
                               Color{0, 255, 255, 255}, Eigen::Quaternionf::Identity());
    MNE_VERIFY(hitAtZ(0.68f)); // the shaft runs back from the tip against the direction
    view.clearProbeVisualization();
    MNE_VERIFY(!hitAtZ(0.68f));

    // Video overlay settings are clamped to sane ranges and take effect when enabled
    MNE_VERIFY(!view.isVideoOverlayEnabled());
    view.setVideoOverlayEnabled(true);
    MNE_VERIFY(view.isVideoOverlayEnabled());
    view.setVideoOverlaySize(-1.0f);
    view.setVideoOverlayOpacity(2.0f);
    view.setVideoDepthScale(-0.5f);
    view.setVideoDepthSteps(1000);
    view.setVideoDepthEnabled(true);
    view.setVideoOverlayFocusPosition(Eigen::Vector3f(0.0f, 0.0f, 0.1f));
    view.setVideoOverlayUpHint(Eigen::Vector3f(0.0f, 1.0f, 0.0f));
    view.pushVideoOverlayFrame(solid(8, 4, Color{0, 255, 0, 255}));
    view.pushVideoDepthFrame(solid(8, 4, Color{128, 128, 128, 255}));
    view.resize(sizeOf(160, 120));
    MNE_VERIFY(!view.snapshot(160, 120).rgba.empty());
    view.setVideoOverlayEnabled(false);
    MNE_VERIFY(!view.isVideoOverlayEnabled());
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainView_streamingApi()
{
    BrainSceneView view;

    // Source estimate queries return defaults when no estimate is loaded
    MNE_COMPARE(view.stcNumTimePoints(), 0);
    MNE_COMPARE(view.closestStcIndex(0.0f), -1);
    view.setTimePoint(0);
    view.setSourceColormap("jet");
    view.setSourceColormap("hot");
    view.setSourceThresholds(0.1f, 0.5f, 1.0f);

    // Real-time source streaming needs a loaded estimate
    MNE_VERIFY(!view.isRealtimeStreaming());
    view.startRealtimeStreaming();
    MNE_VERIFY(!view.isRealtimeStreaming());
    view.stopRealtimeStreaming();
    view.pushRealtimeSourceData(Eigen::VectorXd(0));
    view.setRealtimeInterval(50);
    view.setRealtimeLooping(false);
    view.setRealtimeLooping(true);

    // Real-time sensor streaming needs a sensor field
    MNE_VERIFY(!view.isRealtimeSensorStreaming());
    view.startRealtimeSensorStreaming("MEG");
    MNE_VERIFY(!view.isRealtimeSensorStreaming());
    view.stopRealtimeSensorStreaming();
    view.pushRealtimeSensorData(Eigen::VectorXf());
    view.setRealtimeSensorInterval(50);
    view.setRealtimeSensorLooping(false);
    view.setRealtimeSensorAverages(3);
    view.setRealtimeSensorColormap("hot");

    for (const char* type : {"MEG", "EEG", "INVALID"}) {
        view.setSensorFieldVisible(type, true);
        view.setSensorFieldVisible(type, false);
        view.setSensorFieldContourVisible(type, false);
    }
    view.setMegFieldMapOnHead(false);
    view.setMegFieldMapOnHead(true);
    view.setSensorFieldColormap("jet");
    MNE_COMPARE(view.closestSensorFieldIndex(0.0f), -1);
    float tmin = 0.0f;
    float tmax = 0.0f;
    MNE_VERIFY(!view.sensorFieldTimeRange(tmin, tmax));
    view.setSourceSpaceVisible(true);
    view.setSourceSpaceVisible(false);
    view.setViewCount(3);
    MNE_COMPARE(view.viewCount(), 3);

    // With a scalp in the tree the sample EEG field maps onto it and streams live
    mne::test::TaskQueue receiver;
    BrainSceneTree tree;
    BrainSceneView fieldView(queuedOn(receiver));
    fieldView.setTree(&tree);
    mne::BEMSurface scalp;
    scalp.id = FIFFV_BEM_SURF_ID_HEAD;
    scalp.rr.resize(6, 3);
    scalp.rr << 0.09f, 0.0f, 0.04f, -0.09f, 0.0f, 0.04f, 0.0f, 0.09f, 0.04f, 0.0f, -0.09f, 0.04f, 0.0f, 0.0f, 0.13f, 0.05f, 0.05f, 0.1f;
    scalp.itris.resize(4, 3);
    scalp.itris << 0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4;
    tree.addBemSurface("sample", "head", scalp);
    const std::filesystem::path avePath = dataPath(std::string("MEG/sample/sample_audvis-ave.fif"));
    MNE_COMPARE(BrainSceneView::probeEvokedSets(avePath).size(), std::size_t(4));
    std::vector<mne::test::Call> loaded;
    fieldView.callbacks().sensor_field_loaded = mne::test::record_into(loaded);
    MNE_VERIFY(fieldView.loadSensorField(avePath, 0));
    MNE_COMPARE(loaded.size(), 1);
    MNE_VERIFY(fieldView.sensorFieldTimeRange(tmin, tmax));
    MNE_VERIFY(tmin < 0.0f && tmax > 0.0f);
    fieldView.startRealtimeSensorStreaming("EEG");
    MNE_VERIFY(fieldView.isRealtimeSensorStreaming());
    fieldView.stopRealtimeSensorStreaming();
    MNE_VERIFY(!fieldView.isRealtimeSensorStreaming());

    // The scalp's top is the centre of its bounding box at maximal z; rays hit its faces
    Eigen::Vector3f top;
    MNE_VERIFY(fieldView.bemTopVertexInMri(top));
    MNE_VERIFY((top - Eigen::Vector3f(0.0f, 0.0f, 0.13f)).norm() < 1e-6f);
    Eigen::Vector3f hit;
    MNE_VERIFY(fieldView.intersectWorldRay(Eigen::Vector3f(0.01f, 0.01f, 1.0f), Eigen::Vector3f(0.0f, 0.0f, -1.0f), hit));
    MNE_VERIFY((hit - Eigen::Vector3f(0.01f, 0.01f, 0.11f)).norm() < 1e-5f);

    // Clearing the evoked stops streaming; clearing the BEM removes the scalp from the tree and the scene
    fieldView.startRealtimeSensorStreaming("EEG");
    fieldView.clearEvoked();
    MNE_VERIFY(!fieldView.isRealtimeSensorStreaming());
    MNE_VERIFY(!fieldView.sensorFieldTimeRange(tmin, tmax));
    fieldView.clearBem();
    MNE_VERIFY(!fieldView.bemTopVertexInMri(top));
    MNE_VERIFY(!fieldView.intersectWorldRay(Eigen::Vector3f(0.01f, 0.01f, 1.0f), Eigen::Vector3f(0.0f, 0.0f, -1.0f), hit));
    MNE_VERIFY(nodesOf(tree, BrainSceneTree::Kind::BEM).empty());
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainView_clearRemovesObjectsAndRows()
{
    BrainSceneTree tree;
    BrainSceneView view;
    view.setTree(&tree);
    view.resize(sizeOf(800, 600));
    view.showSingleView();

    const auto count = [&tree](BrainSceneTree::Kind kind) {
        return static_cast<int>(nodesOf(tree, kind).size());
    };
    const auto loadAll = [&] {
        for (const std::string hemi : {"lh", "rh"}) {
            tree.addSurface("sample", hemi, "white", mne::FreeSurferSurface(dataPath("subjects/sample/surf/" + hemi + ".white")));
        }
        mne::BEMSurfaceSet bem(dataPath(std::string("subjects/sample/bem/sample-5120-bem.fif")));
        MNE_VERIFY(bem.size() > 0);
        tree.addBemSurface("sample", "inner_skull", bem[0]);
        MNE_VERIFY(view.loadSensors(dataPath(std::string("MEG/sample/sample_audvis-ave.fif"))));
        MNE_VERIFY(view.loadSourceSpace(dataPath(std::string("Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif"))));
    };
    loadAll();
    const int sensors = count(BrainSceneTree::Kind::Sensor);
    const int sourceSpaces = count(BrainSceneTree::Kind::SourceSpace);
    MNE_COMPARE(count(BrainSceneTree::Kind::Surface), 2);
    MNE_COMPARE(count(BrainSceneTree::Kind::BEM), 1);
    MNE_VERIFY(sensors > 0 && sourceSpaces > 0);

    view.clearSurfaces();
    MNE_COMPARE(count(BrainSceneTree::Kind::Surface), 0);
    MNE_COMPARE(count(BrainSceneTree::Kind::BEM), 1);
    view.clearBem();
    MNE_COMPARE(count(BrainSceneTree::Kind::BEM), 0);
    MNE_COMPARE(count(BrainSceneTree::Kind::Sensor), sensors);
    view.clearSensors();
    MNE_COMPARE(count(BrainSceneTree::Kind::Sensor), 0);
    MNE_COMPARE(count(BrainSceneTree::Kind::SourceSpace), sourceSpaces);
    view.clearSourceSpace();
    MNE_COMPARE(count(BrainSceneTree::Kind::SourceSpace), 0);

    // Nothing is left to pick, and the same data loads again
    std::string hovered;
    view.callbacks().hovered_region_changed = [&](const std::string& name) {
        hovered = name;
    };
    view.castRay(Point{400, 300});
    MNE_VERIFY(hovered.empty());
    loadAll();
    MNE_COMPARE(count(BrainSceneTree::Kind::Surface), 2);
    MNE_COMPARE(count(BrainSceneTree::Kind::Sensor), sensors);
    MNE_COMPARE(count(BrainSceneTree::Kind::SourceSpace), sourceSpaces);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainView_clickVersusDrag()
{
    MemorySettingsStore settings;
    BrainSceneTree tree;
    BrainSceneView view(immediate_dispatcher(), &settings);
    view.setTree(&tree);
    view.resize(sizeOf(800, 600));
    view.resetAllSubViewState();
    view.resetMultiViewLayout();
    view.setViewCount(4);
    const mne::FreeSurferSurface lh(dataPath(std::string("subjects/sample/surf/lh.white")));
    const int lhNode = tree.addSurface("sample", "lh", "white", lh);
    MNE_VERIFY(lhNode >= 0);
    // Aim the view centre at the hemisphere, not at the gap between hemispheres
    const Eigen::Vector3f centroid = lh.rr().colwise().mean();
    view.setCameraFocusOverride(centroid, 0.1f);
    std::vector<Eigen::Vector3f> clicked;
    view.callbacks().surface_point_clicked = [&](const Eigen::Vector3f& position) {
        clicked.push_back(position);
    };
    double cx = 0.0;
    double cy = 0.0;
    const auto dragAndRelease = [&](bool drag) {
        view.handle_pointer(pointer(PointerEvent::Type::Press, cx, cy, MouseButtons::Left));
        if (drag) {
            view.handle_pointer(pointer(PointerEvent::Type::Move, cx + 40, cy, MouseButtons::Left));
            view.handle_pointer(pointer(PointerEvent::Type::Move, cx, cy, MouseButtons::Left));
        }
        view.handle_pointer(pointer(PointerEvent::Type::Release, cx, cy, MouseButtons::None));
    };

    // Single view (edit target -1), then the planar top-left pane (preset Top) and the perspective
    // top-right pane of the default 2x2 layout
    for (const int pane : {-1, 0, 1}) {
        if (pane < 0) {
            view.showSingleView();
        } else {
            view.showMultiView();
        }
        view.setVisualizationEditTarget(pane);
        view.setActiveSurface("white");
        view.setHemiVisible(0, true);
        cx = pane < 0 ? 400.0 : 800.0 * (1 + 2 * pane) / 4.0;
        cy = pane < 0 ? 300.0 : 150.0;
        clicked.clear();
        dragAndRelease(false);
        MNE_COMPARE(clicked.size(), std::size_t(1));
        clicked.clear();
        dragAndRelease(true);
        MNE_VERIFY2(clicked.empty(), std::format("{}", pane));
    }

    // Hiding the surface in the tree hides it from picking
    tree.setVisible(lhNode, false);
    clicked.clear();
    dragAndRelease(false);
    MNE_VERIFY(clicked.empty());
    tree.setVisible(lhNode, true);
    dragAndRelease(false);
    MNE_COMPARE(clicked.size(), std::size_t(1));

    // Moving the surface through its node transform moves it away from the ray, and back
    Eigen::Matrix4f away = Eigen::Matrix4f::Identity();
    away(0, 3) = 0.5f;
    tree.setTransform(lhNode, away);
    clicked.clear();
    dragAndRelease(false);
    MNE_VERIFY(clicked.empty());
    tree.setTransform(lhNode, Eigen::Matrix4f::Identity());
    dragAndRelease(false);
    MNE_COMPARE(clicked.size(), std::size_t(1));

    // A double click on the surface reports its point; off the surface it reports nothing
    std::vector<Eigen::Vector3f> doubleClicked;
    view.callbacks().surface_point_double_clicked = [&](const Eigen::Vector3f& position) {
        doubleClicked.push_back(position);
    };
    view.handle_pointer(pointer(PointerEvent::Type::DoubleClick, cx, cy, MouseButtons::Left));
    MNE_COMPARE(doubleClicked.size(), std::size_t(1));
    MNE_VERIFY((doubleClicked.front() - clicked.back()).norm() < 1e-6f);
    view.handle_pointer(pointer(PointerEvent::Type::DoubleClick, 2, 2, MouseButtons::Left));
    MNE_COMPARE(doubleClicked.size(), std::size_t(1));

    // Contact values paint the white surface of their hemisphere; an empty map clears them
    std::vector<mne::IEEGContact> grid(1);
    grid[0].name = "G1";
    grid[0].position = lh.rr().row(0).transpose();
    ElectrodeObject electrodes;
    electrodes.setImplantation(mne::IEEGImplantation(grid));
    view.setElectrodeValues({{"G1", 1.0f}}); // no electrodes yet: ignored
    view.setElectrodes(&electrodes);
    view.setElectrodeValues({{"G1", 1.0f}});
    MNE_VERIFY(!electrodes.surfaceColors(lh.rr()).empty());
    view.setElectrodeValues({});
    MNE_VERIFY(electrodes.surfaceColors(lh.rr()).empty());
    view.setElectrodes(nullptr);

    view.showSingleView();
    view.setVisualizationEditTarget(-1);

    // Switching trees drops the old tree's objects and stops following it; switching back shows them again
    cx = 400.0;
    cy = 300.0;
    BrainSceneTree emptyTree;
    view.setTree(&emptyTree);
    tree.setVisible(lhNode, false);
    tree.setVisible(lhNode, true);
    clicked.clear();
    dragAndRelease(false);
    MNE_VERIFY(clicked.empty());
    view.setTree(&tree);
    dragAndRelease(false);
    MNE_COMPARE(clicked.size(), std::size_t(1));

    // The single view chosen with four panes configured opens again as the single view, and multi view as multi
    MNE_COMPARE(BrainSceneView(immediate_dispatcher(), &settings).viewMode(), BrainSceneView::SingleView);
    MNE_COMPARE(BrainSceneView(immediate_dispatcher(), &settings).viewCount(), 4);
    view.showMultiView();
    MNE_COMPARE(BrainSceneView(immediate_dispatcher(), &settings).viewMode(), BrainSceneView::MultiView);
    view.showSingleView();

    // Wheel zoom in the single view: zooming out moves the hemisphere's right edge towards the centre,
    // and the zoom is restored like the rotation when the view is opened again
    const auto rightEdge = [](BrainSceneView& target) {
        int hits = 0;
        auto previous = target.callbacks().surface_point_clicked;
        target.callbacks().surface_point_clicked = [&hits](const Eigen::Vector3f&) {
            ++hits;
        };
        int edge = 800;
        for (int x = 400; x < 800; x += 2) {
            hits = 0;
            click(target, x, 300);
            if (hits == 0) {
                edge = x;
                break;
            }
        }
        target.callbacks().surface_point_clicked = previous;
        return edge;
    };
    const int edgeBefore = rightEdge(view);
    WheelEvent zoomOut;
    zoomOut.x = 400;
    zoomOut.y = 300;
    zoomOut.angle_delta_y = -720;
    view.handle_wheel(zoomOut);
    const int edgeAfter = rightEdge(view);
    MNE_VERIFY2(edgeAfter < edgeBefore - 20, std::format("{} -> {}", edgeBefore, edgeAfter));

    BrainSceneView reopened(immediate_dispatcher(), &settings);
    reopened.setTree(&tree);
    reopened.resize(sizeOf(800, 600));
    reopened.setCameraFocusOverride(centroid, 0.1f);
    MNE_COMPARE(rightEdge(reopened), edgeAfter);
    view.resetSingleViewCameraState();
    MNE_COMPARE(rightEdge(view), edgeBefore);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainView_headMovementPath()
{
    BrainSceneView view;

    // A path needs at least one segment: no or one position clear it instead of building a degenerate one
    view.setHeadMovementPath({});
    view.setHeadMovementPath({Eigen::Vector3f(0.0f, 0.0f, 0.0f)});
    Eigen::Vector3f hit;
    MNE_VERIFY(!view.intersectWorldRay(Eigen::Vector3f(-1.0f, 0.0f, 0.0f), Eigen::Vector3f(1.0f, 0.0f, 0.0f), hit));

    // A short drift of a few millimetres over several fits; replacing and clearing twice are safe
    std::vector<Eigen::Vector3f> vecPositions;
    vecPositions.reserve(8);
    for (int i = 0; i < 8; ++i) {
        vecPositions.push_back(Eigen::Vector3f(0.001f * static_cast<float>(i), 0.002f * static_cast<float>(i), 0.05f + 0.001f * static_cast<float>(i)));
    }
    view.setHeadMovementPath(vecPositions);
    view.setHeadMovementPath(vecPositions);
    view.clearHeadMovementPath();
    view.clearHeadMovementPath();
}

//=============================================================================================================

void TestVizBrainSceneIntegration::rtSourceInterpolationMatWorker_basics()
{
    SourceInterpolationMatrixWorker worker;

    // Safe setters that don't trigger heavy computation (no surface data set)
    worker.setInterpolationFunction("linear");
    worker.setInterpolationFunction("gaussian");
    worker.setCancelDistance(0.05);
    worker.setVisualizationType(0);
    worker.setVisualizationType(1);

    std::shared_ptr<Eigen::SparseMatrix<float>> lhMat;
    int nLh = 0;
    worker.setNewInterpolationMatrixLeftAvailableCallback(
        [&](const std::shared_ptr<Eigen::SparseMatrix<float>>& mat) {
            lhMat = mat;
            ++nLh;
        });

    // Annotation mode: 6 vertices in labels 10 (vertices 0-2) and 20 (3-5), sources at vertices 0, 1 and 4.
    // Every vertex shows the mean of its label's sources.
    Eigen::VectorXi labelIds(6);
    labelIds << 10, 10, 10, 20, 20, 20;
    mne::Label a;
    a.label_id = 10;
    a.vertices = Eigen::VectorXi::LinSpaced(3, 0, 2);
    mne::Label b;
    b.label_id = 20;
    b.vertices = Eigen::VectorXi::LinSpaced(3, 3, 5);
    const std::vector<mne::VertexIndex> sources{mne::VertexIndex(0), mne::VertexIndex(1), mne::VertexIndex(4)};
    worker.setAnnotationInfoLeft(labelIds, {a, b}, sources);
    worker.setVisualizationType(SourceInterpolationMatrixWorker::AnnotationBased);
    worker.computeInterpolationMatrix();
    MNE_COMPARE(nLh, 1);
    MNE_VERIFY(lhMat);
    MNE_COMPARE(lhMat->rows(), Eigen::Index(6));
    MNE_COMPARE(lhMat->cols(), Eigen::Index(3));
    const Eigen::VectorXf values = *lhMat * Eigen::Vector3f(2.0f, 4.0f, 7.0f);
    for (int v = 0; v < 3; ++v) {
        MNE_VERIFY(std::fabs(values(v) - 3.0f) < 1e-6f);
        MNE_VERIFY(std::fabs(values(v + 3) - 7.0f) < 1e-6f);
    }

    // Labels need not cover the surface (e.g. an unlabelled medial wall): one row per surface vertex
    // regardless, unlabelled vertices stay at zero
    b.vertices = Eigen::VectorXi::LinSpaced(2, 4, 5);
    labelIds(3) = 0;
    worker.setAnnotationInfoLeft(labelIds, {a, b}, sources);
    worker.computeInterpolationMatrix();
    MNE_COMPARE(lhMat->rows(), Eigen::Index(6));
    const Eigen::VectorXf partial = *lhMat * Eigen::Vector3f(2.0f, 4.0f, 7.0f);
    MNE_COMPARE(partial(3), 0.0f);
    MNE_VERIFY(std::fabs(partial(5) - 7.0f) < 1e-6f);

    // Interpolation mode on a line of 3 vertices with sources at both ends
    Eigen::MatrixX3f rr(3, 3);
    rr << 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f, 0.02f, 0.0f, 0.0f;
    std::vector<Eigen::VectorXi> neighbors(3);
    neighbors[0] = (Eigen::VectorXi(1) << 1).finished();
    neighbors[1] = (Eigen::VectorXi(2) << 0, 2).finished();
    neighbors[2] = (Eigen::VectorXi(1) << 1).finished();
    const std::vector<mne::VertexIndex> ends{mne::VertexIndex(0), mne::VertexIndex(2)};
    worker.setInterpolationInfoLeft(rr, neighbors, ends);
    worker.setVisualizationType(SourceInterpolationMatrixWorker::InterpolationBased);
    worker.setInterpolationFunction("linear");
    const int nBefore = nLh;
    worker.computeInterpolationMatrix();
    MNE_COMPARE(nLh, nBefore + 1);
    MNE_COMPARE(lhMat->rows(), Eigen::Index(3));
    MNE_COMPARE(lhMat->cols(), Eigen::Index(2));
    // Source vertices keep their own value; the middle one lies between both
    const Eigen::VectorXf line = *lhMat * Eigen::Vector2f(1.0f, 3.0f);
    MNE_VERIFY(std::fabs(line(0) - 1.0f) < 1e-6f);
    MNE_VERIFY(std::fabs(line(2) - 3.0f) < 1e-6f);
    MNE_VERIFY(line(1) > 1.0f && line(1) < 3.0f);

    // The stream computes the matrices on its worker thread and streams one colour per vertex of each hemisphere;
    // its callbacks run on its threads and hand the results over to this thread
    int nCtrlLh = 0;
    int nCtrlRh = 0;
    std::vector<uint32_t> colorsLh;
    std::vector<uint32_t> colorsRh;
    Eigen::VectorXd rawLh;
    mne::test::TaskQueue receiver;
    SourceStream controller;
    controller.setNewInterpolationMatrixLeftAvailableCallback([&](const std::shared_ptr<Eigen::SparseMatrix<float>>&) {
        receiver.post([&] { ++nCtrlLh; });
    });
    controller.setNewInterpolationMatrixRightAvailableCallback([&](const std::shared_ptr<Eigen::SparseMatrix<float>>&) {
        receiver.post([&] { ++nCtrlRh; });
    });
    controller.setNewSmoothedDataAvailableCallback([&](const std::vector<uint32_t>& lh, const std::vector<uint32_t>& rh) {
        receiver.post([&, lh, rh] {
            colorsLh = lh;
            colorsRh = rh; });
    });
    controller.setNewRawDataAvailableCallback([&](const Eigen::VectorXd& lh, const Eigen::VectorXd&) {
        receiver.post([&, lh] { rawLh = lh; });
    });
    b.vertices = Eigen::VectorXi::LinSpaced(3, 3, 5);
    labelIds(3) = 20;
    controller.setVisualizationType(SourceInterpolationMatrixWorker::AnnotationBased);
    controller.setAnnotationInfoLeft(labelIds, {a, b}, sources);
    controller.setAnnotationInfoRight(labelIds, {a, b}, sources);
    controller.recomputeInterpolation();
    MNE_TRY_COMPARE((receiver.process(), nCtrlLh), 1);
    MNE_TRY_COMPARE((receiver.process(), nCtrlRh), 1);
    controller.setThresholds(0.0, 0.5, 1.0);
    controller.setTimeInterval(10);
    Eigen::VectorXd data(6);
    data << 0.0, 0.2, 1.0, 0.0, 0.2, 1.0;
    controller.addData(data);
    controller.setStreamingState(true);
    MNE_TRY_COMPARE((receiver.process(), colorsLh.size()), std::size_t(6));
    MNE_COMPARE(colorsRh.size(), std::size_t(6));
    // Vertices of one label share its mean, so they share a colour; the two labels differ
    MNE_COMPARE(colorsLh[1], colorsLh[0]);
    MNE_COMPARE(colorsLh[5], colorsLh[3]);
    MNE_VERIFY(colorsLh[0] != colorsLh[3]);
    MNE_COMPARE(colorsRh, colorsLh);
    controller.setStreamSmoothedData(false);
    controller.addData(data);
    MNE_TRY_COMPARE((receiver.process(), rawLh.size()), Eigen::Index(3));
    MNE_COMPARE(rawLh(2), 1.0);
    controller.setStreamingState(false);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::rtSensorInterpolationMatWorker_basics()
{
    SensorInterpolationMatrixWorker worker;

    // Safe setters
    worker.setMegFieldMapOnHead(true);
    worker.setMegFieldMapOnHead(false);
    worker.setBadChannels({"MEG 0111", "MEG 0112"});
    worker.setBadChannels({});

    int eegCount = 0;
    std::string eegKey;
    std::shared_ptr<Eigen::MatrixXf> mapping;
    std::vector<int> pick;
    worker.setNewEegMappingAvailableCallback(
        [&](const std::string& key, std::shared_ptr<Eigen::MatrixXf> mat, const std::vector<int>& picked) {
            ++eegCount;
            eegKey = key;
            mapping = std::move(mat);
            pick = picked;
        });

    // Without evoked data nothing is computed
    worker.computeMapping();
    MNE_COMPARE(eegCount, 0);

    // EEG of the sample data onto a small scalp patch: one mapping row per vertex, one column per picked EEG channel
    const mne::Evoked evoked = read_evoked((mne::utf8_from_path(mne::executable_dir()) + std::string("/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif")), 0).value();
    MNE_VERIFY(!evoked.empty());
    Eigen::MatrixX3f scalp(6, 3);
    scalp << 0.09f, 0.0f, 0.04f, -0.09f, 0.0f, 0.04f, 0.0f, 0.09f, 0.04f, 0.0f, -0.09f, 0.04f, 0.0f, 0.0f, 0.13f, 0.05f, 0.05f, 0.1f;
    worker.setEvoked(evoked);
    worker.setTransform(mne::Transform(), false);
    worker.setEegSurface("bem_head", scalp);
    worker.computeMapping();
    MNE_COMPARE(eegCount, 1);
    MNE_COMPARE(eegKey, std::string("bem_head"));
    MNE_VERIFY(mapping && mapping->rows() == scalp.rows() && mapping->cols() == std::ssize(pick));
    // The file's own bad channels (EEG 053) are left out, as in SensorFieldMapper and MNE-Python
    MNE_VERIFY(!evoked.info.bads.empty());
    for (int k : pick) {
        MNE_COMPARE(evoked.info.chs[k].kind, FIFFV_EEG_CH);
        MNE_VERIFY(!std::ranges::contains(evoked.info.bads, evoked.info.chs[k].ch_name));
    }

    // Same mapping as FieldMap with the origin fitted to the head shape (MNE-Python's make_field_map origin="auto")
    std::vector<mne::ChannelInfo> eegChs;
    eegChs.reserve(pick.size());
    for (int k : pick) {
        eegChs.push_back(evoked.info.chs[k]);
    }
    auto coils = mne::SensorCoilSet::create_eeg_els(eegChs, static_cast<int>(eegChs.size()), mne::Transform());
    const auto expected = mne::FieldMap::computeEegMapping(*coils, scalp, SensorFieldMapper::fitSphereOrigin(evoked.info), 0.06f, 1e-3f);
    MNE_VERIFY((*mapping - *expected).cwiseAbs().maxCoeff() <= 1e-5f * expected->cwiseAbs().maxCoeff());

    const int nEeg = static_cast<int>(pick.size());

    // Channels passed as bad are left out
    const std::string firstEeg = evoked.info.chs[pick.front()].ch_name;
    worker.setBadChannels({firstEeg});
    worker.computeMapping();
    MNE_COMPARE(eegCount, 2);
    for (int k : pick) {
        MNE_VERIFY(evoked.info.chs[k].ch_name != firstEeg);
    }
    worker.setBadChannels({});

    // The stream computes the same mapping on its worker thread and streams colours onto that surface; its
    // callbacks run on its threads and hand the results over to this thread
    std::string controllerKey;
    int controllerPicks = 0;
    std::string colorKey;
    std::vector<uint32_t> colors;
    Eigen::VectorXf raw;
    mne::test::TaskQueue receiver;
    SensorStream controller;
    controller.setNewEegMappingAvailableCallback([&](const std::string& key, const std::shared_ptr<Eigen::MatrixXf>&, const std::vector<int>& picked) {
        receiver.post([&, key, count = static_cast<int>(picked.size())] {
            controllerKey = key;
            controllerPicks = count; });
    });
    controller.setNewSensorColorsAvailableCallback([&](const std::string& key, const std::vector<uint32_t>& vertexColors) {
        receiver.post([&, key, vertexColors] {
            colorKey = key;
            colors = vertexColors; });
    });
    controller.setNewRawSensorDataAvailableCallback([&](const Eigen::VectorXf& values) {
        receiver.post([&, values] { raw = values; });
    });
    controller.setEvoked(evoked);
    controller.setTransform(mne::Transform(), false);
    controller.setEegSurface("bem_head", scalp);
    controller.recomputeMapping();
    MNE_TRY_COMPARE((receiver.process(), controllerKey), std::string("bem_head"));
    MNE_COMPARE(controllerPicks, nEeg);
    controller.setTimeInterval(10);
    controller.addData(Eigen::VectorXf::Constant(nEeg, 1e-6f));
    controller.setStreamingState(true);
    MNE_TRY_COMPARE((receiver.process(), colors.size()), static_cast<std::size_t>(scalp.rows()));
    MNE_COMPARE(colorKey, std::string("bem_head"));
    controller.setStreamSmoothedData(false);
    controller.addData(Eigen::VectorXf::Constant(nEeg, 1e-6f));
    MNE_TRY_COMPARE((receiver.process(), raw.size()), static_cast<Eigen::Index>(nEeg));
    controller.setStreamingState(false);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::stcLoadingWorker_basics()
{
    // BrainSurface has a default constructor; STCLoadingWorker constructor
    // only stores its arguments — no file I/O or GPU calls happen here.
    BrainSurface lhSurface, rhSurface;

    STCLoadingWorker worker("/nonexistent/lh.stc",
                            "/nonexistent/rh.stc",
                            lhSurface.loadedGeometry(),
                            rhSurface.loadedGeometry(),
                            0.05);

    // Accessors must not crash and return sensible defaults
    MNE_VERIFY(!worker.hasLh());
    MNE_VERIFY(!worker.hasRh());
    MNE_VERIFY(!worker.interpolationMatLh());
    MNE_VERIFY(!worker.interpolationMatRh());

    // Neither file exists: two read errors, then failure
    std::vector<mne::test::Call> errorSpy;
    worker.setErrorCallback(mne::test::record_into(errorSpy));
    std::vector<mne::test::Call> finishedSpy;
    worker.setFinishedCallback(mne::test::record_into(finishedSpy));
    worker.process();
    MNE_COMPARE(errorSpy.size(), 3);
    MNE_COMPARE(finishedSpy.size(), 1);
    MNE_VERIFY(!finishedSpy.at(0).at<bool>(0));

    // A left-hemisphere STC with sources at two vertices of a 4-vertex surface; the right one is missing
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string lhPath = mne::utf8_from_path(dir.file_path("test-lh.stc"));
    Eigen::MatrixXd data(2, 3);
    data << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0;
    const std::vector<mne::VertexIndex> vertices{mne::VertexIndex(0), mne::VertexIndex(3)};
    {
        MNE_VERIFY(mne::SourceEstimate(data, vertices, 0.0f, 0.001f).write(lhPath));
    }
    Eigen::MatrixX3f rr(4, 3);
    rr << 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.01f, 0.01f, 0.0f;
    Eigen::MatrixX3i tris(2, 3);
    tris << 0, 1, 2, 1, 3, 2;
    lhSurface.createFromData(rr, tris, kGray);
    STCLoadingWorker loader(lhPath, {}, lhSurface.loadedGeometry(), rhSurface.loadedGeometry(), 0.05);
    std::vector<mne::test::Call> loadedSpy;
    loader.setFinishedCallback(mne::test::record_into(loadedSpy));
    std::vector<mne::test::Call> progressSpy;
    loader.setProgressCallback(mne::test::record_into(progressSpy));
    loader.process();
    MNE_COMPARE(loadedSpy.size(), 1);
    MNE_VERIFY(loadedSpy.at(0).at<bool>(0));
    MNE_VERIFY(loader.hasLh());
    MNE_VERIFY(!loader.hasRh());
    MNE_COMPARE(loader.stcLh().data, data);
    // One row per surface vertex, one column per source; each source vertex takes its own value
    const auto mat = loader.interpolationMatLh();
    MNE_VERIFY(mat);
    MNE_COMPARE(mat->rows(), Eigen::Index(4));
    MNE_COMPARE(mat->cols(), Eigen::Index(2));
    MNE_VERIFY(std::fabs(mat->coeff(0, 0) - 1.0f) < 1e-6f);
    MNE_VERIFY(std::fabs(mat->coeff(3, 1) - 1.0f) < 1e-6f);
    MNE_VERIFY(progressSpy.size() > 2);
    MNE_COMPARE(progressSpy.back().at<int>(0), 100);

    // The Qt-free session loads in the background and, with the immediate dispatcher, reports on the loading thread
    {
        auto lhPial = std::make_shared<BrainSurface>();
        lhPial->createFromData(rr, tris, kGray);
        const std::map<std::string, std::shared_ptr<BrainSurface>> surfaces = {{"lh_pial", lhPial}};
        SourceEstimateSession session;
        std::atomic<int> loadedPoints{-1};
        session.setLoadedCallback([&](int numTimePoints) { loadedPoints = numTimePoints; });
        MNE_VERIFY(session.load(lhPath, {}, surfaces, "pial"));
        MNE_TRY_VERIFY(loadedPoints.load() >= 0);
        MNE_COMPARE(loadedPoints.load(), 3);
        MNE_COMPARE(session.numTimePoints(), 3);
        MNE_COMPARE(session.closestIndex(0.0015f), 2);
    }

    // Cancelled before it starts: no matrix, failure
    STCLoadingWorker cancelled(lhPath, {}, lhSurface.loadedGeometry(), rhSurface.loadedGeometry(), 0.05);
    std::vector<mne::test::Call> cancelledSpy;
    cancelled.setFinishedCallback(mne::test::record_into(cancelledSpy));
    cancelled.requestCancel();
    MNE_VERIFY(cancelled.isCancelled());
    cancelled.process();
    MNE_COMPARE(cancelledSpy.size(), 1);
    MNE_VERIFY(!cancelledSpy.at(0).at<bool>(0));
    MNE_VERIFY(!cancelled.interpolationMatLh());
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainSurface_advanced()
{
    BrainSurface surf;

    // Default state — no vertices
    MNE_VERIFY(surf.vertexPositions().rows() == 0);
    MNE_VERIFY(surf.vertexNormals().rows() == 0);
    MNE_COMPARE(surf.geometryStream().bytes, 0u);
    MNE_COMPARE(surf.indexStream().bytes, 0u);

    // createFromData with a single triangle (3 vertices)
    Eigen::MatrixX3f verts(3, 3);
    verts << 0.0f, 0.0f, 0.0f,
        0.01f, 0.0f, 0.0f,
        0.0f, 0.01f, 0.0f;
    Eigen::MatrixX3i tris(1, 3);
    tris << 0, 1, 2;
    surf.createFromData(verts, tris, Color{200, 200, 200, 255});

    MNE_COMPARE(surf.vertexPositions().rows(), 3);
    MNE_COMPARE(surf.vertexNormals().rows(), 3);

    // CPU-only setters
    surf.setVisible(false);
    surf.setVisible(true);
    surf.setSelected(true);
    surf.setSelected(false);
    surf.setSelectedRegion(0);
    surf.setSelectedRegion(-1);
    surf.setUseDefaultColor(true);
    surf.setUseDefaultColor(false);
    MNE_COMPARE(surf.colorsRef()[1], pack_abgr(255, 255, 255, 255));
    surf.setColor(Color{10, 20, 30, 128});
    MNE_COMPARE(surf.colorsRef()[1], pack_abgr(10, 20, 30, 128));
    surf.setUseDefaultColor(true);
    MNE_COMPARE(surf.colorsRef()[1], pack_abgr(10, 20, 30, 128));
    // Placing the surface keeps its colours
    Eigen::Matrix4f shift = Eigen::Matrix4f::Identity();
    shift(2, 3) = 0.01f;
    surf.applyTransform(shift);
    MNE_VERIFY((surf.vertexDataRef()[1].pos - Eigen::Vector3f(0.01f, 0.0f, 0.01f)).norm() < 1e-6f);
    MNE_COMPARE(surf.colorsRef()[1], pack_abgr(10, 20, 30, 128));
    surf.applyTransform(Eigen::Matrix4f::Identity());
    MNE_VERIFY((surf.vertexDataRef()[1].pos - Eigen::Vector3f(0.01f, 0.0f, 0.0f)).norm() < 1e-6f);
    MNE_COMPARE(surf.colorsRef()[1], pack_abgr(10, 20, 30, 128));
    surf.setVisualizationMode(mne::viz::ModeSurface);
    surf.setVisualizationMode(mne::viz::ModeScientific);
    surf.setVisualizationMode(mne::viz::ModeSourceEstimate);
    surf.setVisualizationMode(mne::viz::ModeAnnotation);

    // applySourceEstimateColors
    std::vector<uint32_t> colors(3, 0xFF808080u);
    surf.applySourceEstimateColors(colors);

    // verticesAsMatrix
    auto vm = surf.verticesAsMatrix();
    MNE_COMPARE(vm.rows(), 3);

    // boundingBox
    Eigen::Vector3f bMin, bMax;
    surf.boundingBox(bMin, bMax);
    MNE_VERIFY(bMax.x() >= bMin.x());

    // translateX
    surf.translateX(0.005f);
    surf.translateX(-0.005f);

    // intersects — ray passing through the triangle plane
    float dist = 0.0f;
    int vIdx = -1;
    surf.intersects(Eigen::Vector3f(0.002f, 0.002f, 1.0f), Eigen::Vector3f(0, 0, -1), dist, vIdx);

    // getAnnotation* without loaded annotation
    surf.getAnnotationLabel(0);
    surf.getAnnotationLabelId(0);
    surf.getAnnotationLabel(-1);

    // computeNeighbors on a single triangle
    auto neighbors = surf.computeNeighbors();
    MNE_COMPARE((int)neighbors.size(), 3);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::dipoleObject_basics()
{
    DipoleObject obj;

    // No instances before load
    MNE_COMPARE(obj.streams().instanceCount, 0);
    MNE_COMPARE(obj.streams().instances.bytes, 0u);

    // intersect on empty instance data — returns -1 immediately
    float dist = 0.0f;
    int idx = obj.intersect(Eigen::Vector3f(0, 0, 1), Eigen::Vector3f(0, 0, -1), dist);
    MNE_COMPARE(idx, -1);

    // setSelected with out-of-range indices — must not crash
    obj.setSelected(-1, true);
    obj.setSelected(0, false);

    Eigen::Vector3f bMin;
    Eigen::Vector3f bMax;
    MNE_VERIFY(!obj.boundingBox(bMin, bMax));
}

//=============================================================================================================

void TestVizBrainSceneIntegration::rtWorkers_extended()
{
    // SourceInterpolationMatrixWorker: additional setters
    {
        SourceInterpolationMatrixWorker worker;
        worker.setInterpolationFunction("linear");
        worker.setInterpolationFunction("cubic");
        worker.setInterpolationFunction("gaussian");
        worker.setInterpolationFunction("square");
        worker.setCancelDistance(0.03);
        worker.setVisualizationType(0);
        worker.setVisualizationType(1);
        worker.setVisualizationType(2);

        Eigen::MatrixX3f emptyVerts;
        std::vector<Eigen::VectorXi> emptyNeighbors;
        const std::vector<mne::VertexIndex> emptyVtx;
        worker.setInterpolationInfoLeft(emptyVerts, emptyNeighbors, emptyVtx);
        worker.setInterpolationInfoRight(emptyVerts, emptyNeighbors, emptyVtx);

        Eigen::VectorXi emptyLabelIds;
        std::vector<mne::Label> emptyLabels;
        worker.setAnnotationInfoLeft(emptyLabelIds, emptyLabels, emptyVtx);
        worker.setAnnotationInfoRight(emptyLabelIds, emptyLabels, emptyVtx);
    }

    // SensorInterpolationMatrixWorker: additional setters
    {
        SensorInterpolationMatrixWorker worker;
        worker.setMegFieldMapOnHead(true);
        worker.setMegFieldMapOnHead(false);
        worker.setBadChannels({"MEG 0111"});
        worker.setBadChannels({});

        mne::Transform emptyTrans;
        worker.setTransform(emptyTrans, false);
        worker.setTransform(emptyTrans, true);

        Eigen::MatrixX3f emptyV, emptyN;
        Eigen::MatrixX3i emptyT;
        worker.setMegSurface("helmet", emptyV, emptyN, emptyT);
        worker.setEegSurface("head", emptyV);
    }

    // SourceEstimateSession: additional getters/setters
    {
        SourceEstimateSession manager;
        MNE_VERIFY(std::abs(manager.tstep()) < 1e-6f);
        MNE_VERIFY(std::abs(manager.tmin()) < 1e-6f);
        MNE_COMPARE(manager.closestIndex(0.0f), -1);
        MNE_VERIFY(manager.overlay() == nullptr);
        manager.stopStreaming();
        manager.setInterval(50);
        manager.setLooping(true);
        manager.setLooping(false);
        Eigen::VectorXd emptyData;
        manager.pushData(emptyData);
        MNE_VERIFY(!manager.isLoading());
    }

    // SensorStreamSession: additional setters
    {
        SensorStreamSession manager;
        manager.setInterval(50);
        manager.setLooping(true);
        manager.setLooping(false);
        manager.setAverages(3);
        manager.setColormap("hot");
        manager.setColormap("jet");
        manager.pushData(Eigen::VectorXf());
    }
}

//=============================================================================================================

void TestVizBrainSceneIntegration::rtDataWorkers_basics()
{
    // SourceDataWorker
    {
        SourceDataWorker worker;

        worker.setNumberAverages(4);
        worker.setColormapType("hot");
        worker.setColormapType("jet");
        worker.setThresholds(0.1, 0.5, 1.0);
        worker.setLoopState(true);
        worker.setLoopState(false);
        worker.setSFreq(600.0);
        worker.setStreamSmoothedData(true);
        worker.setStreamSmoothedData(false);
        worker.setSurfaceColor({}, {});

        // addData + clear
        Eigen::VectorXd dVec(5);
        dVec << 1.0, 2.0, 3.0, 4.0, 5.0;
        worker.addData(dVec);
        worker.addData(dVec);
        worker.clear();

        // setInterpolationMatrix* with null (safe - just stores null pointer)
        std::shared_ptr<Eigen::SparseMatrix<float>> nullMat;
        worker.setInterpolationMatrixLeft(nullMat);
        worker.setInterpolationMatrixRight(nullMat);
    }

    // SensorDataWorker
    {
        SensorDataWorker worker;

        worker.setNumberAverages(4);
        worker.setColormapType("hot");
        worker.setColormapType("jet");
        worker.setThresholds(0.1, 1.0);
        worker.setLoopState(true);
        worker.setLoopState(false);
        worker.setSFreq(600.0);
        worker.setStreamSmoothedData(true);
        worker.setStreamSmoothedData(false);

        // addData + clear
        Eigen::VectorXf fVec(5);
        fVec << 1.0f, 2.0f, 3.0f, 4.0f, 5.0f;
        worker.addData(fVec);
        worker.addData(fVec);
        worker.clear();

        // setMappingMatrix with null
        std::shared_ptr<Eigen::MatrixXf> nullMap;
        worker.setMappingMatrix({}, nullMap);
    }
}

//=============================================================================================================

void TestVizBrainSceneIntegration::dipoleObject_deterministicColors()
{
    // Three dipoles around a sphere, which the figures of the RAP-MUSIC examples draw over the cortex
    mne::Dipole ecdSet;
    const std::array<Eigen::Vector3f, 3> positions{Eigen::Vector3f(0.0f, 0.0f, 0.06f), Eigen::Vector3f(0.06f, 0.0f, 0.0f), Eigen::Vector3f(-0.06f, 0.0f, 0.0f)};
    for (const Eigen::Vector3f& position : positions) {
        mne::ECD ecd;
        ecd.valid = true;
        ecd.rd = position;
        ecd.Q = 1e-8f * position.normalized();
        ecdSet.push_back(ecd);
    }

    // Without colours of their own, the dipoles take the palette by index, the same on every load
    DipoleObject first;
    DipoleObject second;
    first.load(ecdSet);
    second.load(ecdSet);
    for (int i = 0; i < ecdSet.size(); ++i) {
        MNE_COMPARE(first.color(i), DipoleObject::paletteColor(static_cast<std::size_t>(i)));
        MNE_COMPARE(second.color(i), first.color(i));
    }
    MNE_VERIFY(first.color(0) != first.color(1) && first.color(1) != first.color(2));
    MNE_COMPARE(DipoleObject::paletteColor(10), DipoleObject::paletteColor(0));

    // Colours of their own, one per dipole, as a figure's legend gives them; a wrong count falls back to the palette
    const std::vector<Color> pairs{{200, 30, 30, 255}, {200, 30, 30, 255}, {20, 80, 160, 255}};
    DipoleObject coloured;
    coloured.load(ecdSet, pairs);
    for (int i = 0; i < ecdSet.size(); ++i) {
        MNE_COMPARE(coloured.color(i), pairs[static_cast<std::size_t>(i)]);
    }
    DipoleObject fallback;
    fallback.load(ecdSet, {pairs.front()});
    MNE_COMPARE(fallback.color(2), DipoleObject::paletteColor(2));
    MNE_COMPARE(fallback.color(3), (Color{0, 0, 0, 255}));

    // A figure of the dipoles rendered twice, each time from a new DipoleObject, is the same pixel for pixel
    const auto render = [&ecdSet, &pairs] {
        DipoleObject arrows;
        arrows.load(ecdSet, pairs);
        BrainSnapshot snapshot;
        snapshot.set_surface("lh_white", MeshFactory::createSphere(Eigen::Vector3f::Zero(), 0.05f, Color{220, 220, 220, 255}, 2));
        snapshot.scene().dipoles.push_back(&arrows);
        snapshot.view().surfaceType = "white";
        snapshot.set_background(Color::white());
        return snapshot.render(240, 180);
    };
    const Image once = render();
    const Image twice = render();
    MNE_VERIFY(!once.rgba.empty());
    MNE_VERIFY(once.rgba == twice.rgba);
    // The arrows are drawn in their colours: the third one, beside the sphere, in the blue of the second pair
    int blue = 0;
    for (std::size_t p = 0; p + 3 < once.rgba.size(); p += 4) {
        blue += once.rgba[p + 2] > once.rgba[p] + 60 ? 1 : 0;
    }
    MNE_VERIFY(blue > 20);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::dipoleObject_extended()
{
    // Build a real Dipole with 2 dipoles
    mne::Dipole ecdSet;
    {
        mne::ECD d1;
        d1.valid = true;
        d1.time = 0.05f;
        d1.rd = Eigen::Vector3f(0.01f, 0.02f, 0.03f);
        d1.Q = Eigen::Vector3f(1e-9f, 0.0f, 0.0f);
        d1.good = 0.9f;
        d1.khi2 = 0.1f;
        d1.nfree = 3;
        d1.neval = 10;
        ecdSet.push_back(d1);

        mne::ECD d2 = d1;
        d2.rd = Eigen::Vector3f(-0.01f, 0.01f, 0.04f);
        d2.Q = Eigen::Vector3f(0.0f, 1e-9f, 0.0f);
        ecdSet.push_back(d2);
    }
    MNE_COMPARE(ecdSet.size(), (std::int32_t)2);

    DipoleObject obj;

    // load() — pure CPU: createGeometry() + instance data setup
    obj.load(ecdSet);
    MNE_VERIFY(obj.instanceCount() > 0);

    // The bounds span the dipole positions
    Eigen::Vector3f pos;
    Eigen::Vector3f bMax;
    MNE_VERIFY(obj.boundingBox(pos, bMax));
    MNE_VERIFY((pos - Eigen::Vector3f(-0.01f, 0.01f, 0.03f)).norm() < 1e-7f);
    MNE_VERIFY((bMax - Eigen::Vector3f(0.01f, 0.02f, 0.04f)).norm() < 1e-7f);

    // applyTransform places the loaded dipoles; it replaces the previous transform instead of stacking on it,
    // so a transform can be re-applied whenever it changes
    const auto minCorner = [&obj] {
        Eigen::Vector3f lo;
        Eigen::Vector3f hi;
        obj.boundingBox(lo, hi);
        return lo;
    };
    const Eigen::Matrix4f identity = Eigen::Matrix4f::Identity();
    obj.applyTransform(identity);
    MNE_VERIFY(minCorner() == pos);

    Eigen::Matrix4f translate = Eigen::Matrix4f::Identity();
    translate(0, 3) = 0.01f;
    obj.applyTransform(translate);
    obj.applyTransform(translate);
    MNE_VERIFY((minCorner() - (pos + Eigen::Vector3f(0.01f, 0.0f, 0.0f))).norm() < 1e-7f);
    obj.applyTransform(identity);
    MNE_VERIFY((minCorner() - pos).norm() < 1e-7f);

    // intersect — ray casting against cone geometry
    float dist = 0.0f;
    int hitIdx = obj.intersect(Eigen::Vector3f(0, 10, 0), Eigen::Vector3f(0, -1, 0), dist);
    static_cast<void>(hitIdx);
    static_cast<void>(dist);

    // setSelected — no GPU involved
    obj.setSelected(0, true);
    obj.setSelected(0, false);
    obj.setSelected(-1, true);  // invalid index — safe
    obj.setSelected(99, false); // out-of-range — safe
}

//=============================================================================================================

void TestVizBrainSceneIntegration::networkObject_thresholdAndInstances()
{
    NetworkObject obj;
    MNE_VERIFY(!obj.hasData());
    MNE_COMPARE(obj.nodeInstanceCount(), 0);
    MNE_COMPARE(obj.edgeInstanceCount(), 0);

    // Chain 0 -- 1 -- 2 -- 3 with weights 0.2, 0.5, 1.0 and an isolated node 4
    mne::ConnectivityNetwork network("Coherence");
    for (int i = 0; i < 5; ++i) {
        network.add_node(Eigen::Vector3f(0.01f * static_cast<float>(i), 0.0f, 0.05f));
    }
    const double weights[] = {0.2, 0.5, 1.0};
    for (int i = 0; i < 3; ++i) {
        network.add_edge(mne::NetworkEdge(i, i + 1, Eigen::MatrixXd::Constant(1, 1, weights[i])));
    }

    obj.load(network, "jet");
    MNE_VERIFY(obj.hasData());
    MNE_VERIFY(obj.nodeStreams().indexCount > 0 && obj.nodeStreams().indexCount % 3 == 0);
    MNE_VERIFY(obj.edgeStreams().indexCount > 0 && obj.edgeStreams().indexCount % 3 == 0);

    // Only connected nodes and kept edges are instanced; the threshold drops weak edges
    obj.setThreshold(0.0);
    MNE_COMPARE(obj.nodeInstanceCount(), 4);
    MNE_COMPARE(obj.edgeInstanceCount(), 3);
    obj.setThreshold(0.4);
    MNE_COMPARE(obj.edgeInstanceCount(), 2);
    MNE_COMPARE(obj.nodeInstanceCount(), 3);
    obj.setThreshold(0.9);
    MNE_COMPARE(obj.edgeInstanceCount(), 1);
    MNE_COMPARE(obj.nodeInstanceCount(), 2);

    // A colour map change keeps the instances
    obj.setColormap("hot");
    MNE_COMPARE(obj.edgeInstanceCount(), 1);

    obj.setVisible(false);
    MNE_VERIFY(!obj.isVisible());
}

//=============================================================================================================

void TestVizBrainSceneIntegration::sourceEstimateOverlay_colorsSurface()
{
    SourceEstimateOverlay overlay;
    MNE_VERIFY(!overlay.isLoaded());
    MNE_COMPARE(overlay.numTimePoints(), 0);
    MNE_VERIFY(!overlay.loadStc("/nonexistent-lh.stc", 0));

    // Left hemisphere: sources at vertices 0 and 2 of a 4-vertex surface, two time points
    Eigen::MatrixXd data(2, 2);
    data << 1.0, -4.0,
        4.0, 2.0;
    const std::vector<mne::VertexIndex> vertices{mne::VertexIndex(0), mne::VertexIndex(2)};
    overlay.setStcData(mne::SourceEstimate(data, vertices, -0.1f, 0.01f), 0);
    MNE_VERIFY(overlay.isLoaded());
    MNE_COMPARE(overlay.numTimePoints(), 2);
    MNE_COMPARE(overlay.tmin(), -0.1f);
    MNE_COMPARE(overlay.tstep(), 0.01f);
    MNE_VERIFY(std::fabs(overlay.timeAtIndex(1) - (-0.09f)) < 1e-6f);

    // Signed data: the automatic map is MNE-Python's two-sided "mne", its thresholds the 96th, 97.5th and 99.95th
    // percentile of |data| (1, 4, 4, 2), all 4
    MNE_COMPARE(overlay.colormap(), std::string("auto"));
    MNE_COMPARE(overlay.shownColormap(), std::string("mne"));
    overlay.updateThresholdsFromData();
    MNE_COMPARE(overlay.thresholdMin(), 4.0f);
    MNE_COMPARE(overlay.thresholdMid(), 4.0f);
    MNE_COMPARE(overlay.thresholdMax(), 4.0f);
    overlay.setThresholds(1.0f, 2.5f, 4.0f);

    Eigen::MatrixX3f rr(4, 3);
    rr << 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0;
    Eigen::MatrixX3i tris(2, 3);
    tris << 0, 1, 2, 1, 3, 2;
    BrainSurface surface;
    surface.createFromData(rr, tris, kGray);
    surface.setHemi(0);

    // One-sided (hot) at time 0: vertex 2 is at the maximum (opaque, top of the map); vertex 0 at the minimum is
    // transparent, coloured as the cortex of vertex 1 without data
    overlay.setColormap("hot");
    overlay.applyToSurface(&surface, 0);
    const auto& colors = surface.colorsRef();
    const Color top = map_color("hot", 1.0);
    const uint32_t vertex2 = colors[2];
    MNE_COMPARE(static_cast<int>(vertex2 & 0xFFu), static_cast<int>(top.r));
    MNE_COMPARE(static_cast<int>((vertex2 >> 8) & 0xFFu), static_cast<int>(top.g));
    MNE_COMPARE(static_cast<int>((vertex2 >> 16) & 0xFFu), static_cast<int>(top.b));
    MNE_COMPARE(colors[0] & 0xFFFFFFu, colors[1] & 0xFFFFFFu);

    // At time 1 vertex 0 is -4: a one-sided map shows the positive values only, as MNE-Python's lims (it was drawn
    // as |-4|, the strongest); out-of-range indices are clamped to the last time
    overlay.applyToSurface(&surface, 99);
    MNE_COMPARE(surface.colorsRef()[0] & 0xFFFFFFu, colors[1] & 0xFFFFFFu);

    // The two-sided map colours the sign: -4 is the cyan end of "mne", 2 lies between 1 and 2.5, half shown
    overlay.setColormap("mne");
    overlay.applyToSurface(&surface, 1);
    MNE_COMPARE(surface.colorsRef()[0] & 0xFFFFFFu, 0xFFFF00u);
    const Color half = source_color("mne", SourceColorLimits{1.0, 2.5, 4.0, true}, 2.0);
    MNE_VERIFY(half.a > 160 && half.a < 180 && half.r > half.b);

    // MNE-Python's clim="auto" (numpy's percentiles) and _separate_map; a one-sided map puts the middle limit at the
    // middle of the map, opaque
    std::vector<double> ramp(101);
    std::iota(ramp.begin(), ramp.end(), 0.0);
    const SourceColorLimits automatic = auto_source_color_limits(ramp, false);
    MNE_VERIFY(std::abs(automatic.lower - 96.0) < 1e-9 && std::abs(automatic.middle - 97.5) < 1e-9 && std::abs(automatic.upper - 99.95) < 1e-9);
    MNE_VERIFY(separate_source_color_limits(SourceColorLimits{4.0, 4.0, 4.0, true}) == (SourceColorLimits{0.0, 2.0, 4.0, true}));
    MNE_VERIFY(separate_source_color_limits(SourceColorLimits{0.0, 0.0, 0.0, false}) == (SourceColorLimits{0.0, 1.0, 2.0, false}));
    MNE_VERIFY(std::abs(separate_source_color_limits(SourceColorLimits{1.0, 1.0, 3.0, false}).middle - (1.0 + 2e-5)) < 1e-12);
    const Color middle = source_color("hot", SourceColorLimits{1.0, 2.0, 5.0, false}, 2.0);
    MNE_VERIFY(middle.r == map_color("hot", 0.5).r && middle.g == map_color("hot", 0.5).g && middle.a == 255);
    MNE_COMPARE(static_cast<int>(source_color("hot", SourceColorLimits{1.0, 2.0, 5.0, false}, -9.0).a), 0);

    // The data column concatenates both hemispheres
    Eigen::MatrixXd rhData(1, 2);
    rhData << 5.0, 6.0;
    const std::vector<mne::VertexIndex> rhVertices{mne::VertexIndex(1)};
    overlay.setStcData(mne::SourceEstimate(rhData, rhVertices, -0.1f, 0.01f), 1);
    const Eigen::VectorXd column = overlay.sourceDataColumn(1);
    MNE_COMPARE(column.size(), Eigen::Index(3));
    MNE_COMPARE(column(0), -4.0);
    MNE_COMPARE(column(2), 6.0);
    double minVal = 0.0;
    double maxVal = 0.0;
    overlay.getDataRange(minVal, maxVal);
    MNE_COMPARE(maxVal, 6.0);

    // A surface of the other hemisphere without data stays untouched
    BrainSurface other;
    other.createFromData(rr, tris, kGray);
    other.setHemi(2);
    const uint32_t before = other.colorsRef()[0];
    overlay.applyToSurface(&other, 0);
    MNE_COMPARE(other.colorsRef()[0], before);
    overlay.applyToSurface(nullptr, 0);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::polylineObject_segments()
{
    // The geometry and instance maths need no GPU, so they can be checked
    // directly. Driving this through BrainView only proves it does not crash.
    PolylineObject polyline;

    // Too few points to form a segment means nothing to draw.
    MNE_VERIFY(!polyline.hasData());
    MNE_COMPARE(polyline.instanceCount(), 0);

    polyline.setPoints({Eigen::Vector3f(0.0f, 0.0f, 0.0f)});
    MNE_COMPARE(polyline.instanceCount(), 0);

    // N points must give exactly N-1 segments.
    std::vector<Eigen::Vector3f> vecPoints;
    vecPoints.reserve(8);
    for (int i = 0; i < 8; ++i) {
        vecPoints.push_back(Eigen::Vector3f(0.001f * i, 0.0f, 0.0f));
    }
    polyline.setPoints(vecPoints);
    MNE_COMPARE(polyline.instanceCount(), 7);
    MNE_VERIFY(polyline.hasData());

    // A stationary subject produces repeated positions. Those segments have no
    // direction to orient by and must be dropped rather than turned into a NaN
    // rotation.
    polyline.setPoints({Eigen::Vector3f(0.0f, 0.0f, 0.0f),
                        Eigen::Vector3f(0.0f, 0.0f, 0.0f),
                        Eigen::Vector3f(0.0f, 0.0f, 0.01f)});
    MNE_COMPARE(polyline.instanceCount(), 1);

    // A path made only of repeated positions collapses to nothing drawable.
    polyline.setPoints({Eigen::Vector3f(0.02f, 0.0f, 0.0f),
                        Eigen::Vector3f(0.02f, 0.0f, 0.0f)});
    MNE_COMPARE(polyline.instanceCount(), 0);
    MNE_VERIFY(!polyline.hasData());

    // Well past the std::int16_t range that the previous network based
    // implementation keyed nodes by, to show the index type no longer caps the
    // path length.
    std::vector<Eigen::Vector3f> vecLong;
    vecLong.reserve(40000);
    for (int i = 0; i < 40000; ++i) {
        vecLong.push_back(Eigen::Vector3f(0.0f, 0.0f, 1.0e-6f * i));
    }
    polyline.setPoints(vecLong);
    MNE_COMPARE(polyline.instanceCount(), 39999);

    polyline.clear();
    MNE_COMPARE(polyline.instanceCount(), 0);
    MNE_VERIFY(!polyline.hasData());
}

//=============================================================================================================

void TestVizBrainSceneIntegration::sourceEstimateSession_basics()
{
    // Results reach this thread through the event loop, as with qt::queued_dispatcher
    mne::test::TaskQueue receiver;
    SourceEstimateSession manager(queuedOn(receiver));
    std::vector<mne::test::Call> loadedSpy;
    manager.setLoadedCallback(mne::test::record_into(loadedSpy));
    std::vector<mne::test::Call> thresholdSpy;
    manager.setThresholdsUpdatedCallback(mne::test::record_into(thresholdSpy));
    std::vector<mne::test::Call> timeSpy;
    manager.setTimePointChangedCallback(mne::test::record_into(timeSpy));

    // setColormap / setThresholds
    manager.setColormap("jet");
    manager.setColormap("hot");
    manager.setThresholds(0.0f, 0.5f, 1.0f);
    manager.setThresholds(0.1f, 0.5f, 0.9f);

    // State queries (no data loaded)
    MNE_VERIFY(!manager.isLoading());
    MNE_VERIFY(!manager.isLoaded());
    MNE_COMPARE(manager.numTimePoints(), 0);
    MNE_COMPARE(manager.currentTimePoint(), 0);
    MNE_COMPARE(manager.closestIndex(0.0f), -1);

    // No brain surface: loading is refused
    std::map<std::string, std::shared_ptr<BrainSurface>> surfaces;
    MNE_VERIFY(!manager.load(std::string("a-lh.stc"), {}, surfaces, "pial"));

    // Left STC: 2 sources on a 4-vertex "lh_pial" surface, 3 time points from -10 ms in 5 ms steps
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string lhPath = mne::utf8_from_path(dir.file_path("test-lh.stc"));
    Eigen::MatrixXd data(2, 3);
    data << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0;
    const std::vector<mne::VertexIndex> vertices{mne::VertexIndex(0), mne::VertexIndex(3)};
    {
        MNE_VERIFY(mne::SourceEstimate(data, vertices, -0.01f, 0.005f).write(lhPath));
    }
    Eigen::MatrixX3f rr(4, 3);
    rr << 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.01f, 0.01f, 0.0f;
    Eigen::MatrixX3i tris(2, 3);
    tris << 0, 1, 2, 1, 3, 2;
    auto lh = std::make_shared<BrainSurface>();
    lh->createFromData(rr, tris, kGray);
    lh->setHemi(0);
    surfaces.insert_or_assign("lh_pial", lh);

    MNE_VERIFY(manager.load(lhPath, {}, surfaces, "pial"));
    MNE_VERIFY(manager.isLoading());
    // A load while one is in progress replaces it: the estimate asked for last is shown, once
    MNE_VERIFY(manager.load(lhPath, {}, surfaces, "pial"));
    MNE_TRY_COMPARE((receiver.process(), loadedSpy.size()), 1);
    MNE_VERIFY(!manager.isLoading());
    MNE_VERIFY(manager.isLoaded());
    MNE_COMPARE(loadedSpy.at(0).at<int>(0), 3);
    MNE_COMPARE(thresholdSpy.size(), 1);
    // MNE-Python's clim="auto": the 99.95th percentile of 1 to 6 (numpy's linear interpolation)
    MNE_VERIFY(std::abs(thresholdSpy.at(0).at<float>(2) - 5.9975f) < 1e-5f);
    MNE_COMPARE(manager.numTimePoints(), 3);
    MNE_COMPARE(manager.tmin(), -0.01f);
    MNE_COMPARE(manager.tstep(), 0.005f);
    MNE_COMPARE(manager.closestIndex(-0.0004f), 2);
    MNE_COMPARE(manager.closestIndex(-0.0071f), 1);
    MNE_COMPARE(manager.closestIndex(1.0f), 2);

    // Stepping to a time point colours the active surface type and reports the time
    const uint32_t before = lh->colorsRef()[3];
    SubView view;
    view.surfaceType = "pial";
    manager.setTimePoint(5, surfaces, view, {});
    MNE_COMPARE(manager.currentTimePoint(), 2);
    MNE_COMPARE(timeSpy.size(), 1);
    MNE_VERIFY(std::fabs(timeSpy.at(0).at<float>(1) - 0.0f) < 1e-6f);
    MNE_VERIFY(lh->colorsRef()[3] != before);

    // A finished load leaves the session safe to reload, cancel and destroy (the worker used to be
    // freed behind its back; this faults under DYLD_INSERT_LIBRARIES=libgmalloc / glibc heap checks)
    MNE_VERIFY(manager.load(lhPath, {}, surfaces, "pial"));
    MNE_TRY_COMPARE((receiver.process(), loadedSpy.size()), 2);
    manager.cancelLoading();
    MNE_VERIFY(!manager.isLoading());
    MNE_VERIFY(manager.load(lhPath, {}, surfaces, "pial"));
    manager.cancelLoading();
    MNE_VERIFY(!manager.isLoading());
}

//=============================================================================================================

void TestVizBrainSceneIntegration::sensorStreamSession_basics()
{
    mne::test::TaskQueue receiver;
    SensorStreamSession manager(queuedOn(receiver));

    // stopStreaming is safe to call even with no active stream
    manager.stopStreaming();

    // Without evoked data or a mapping nothing can be streamed
    SensorFieldMapper mapper;
    std::map<std::string, std::shared_ptr<BrainSurface>> surfaces;
    MNE_VERIFY(!manager.startStreaming("EEG", mapper, surfaces));
    MNE_VERIFY(!manager.isStreaming());

    // EEG of the sample data mapped onto a small scalp surface
    mapper.setEvoked(read_evoked((mne::utf8_from_path(mne::executable_dir()) + std::string("/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif")), 0).value());
    Eigen::MatrixX3f rr(6, 3);
    rr << 0.09f, 0.0f, 0.04f, -0.09f, 0.0f, 0.04f, 0.0f, 0.09f, 0.04f, 0.0f, -0.09f, 0.04f, 0.0f, 0.0f, 0.13f, 0.05f, 0.05f, 0.1f;
    Eigen::MatrixX3i tris(4, 3);
    tris << 0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4;
    auto head = std::make_shared<BrainSurface>();
    head->createFromData(rr, tris, kGray);
    surfaces.insert_or_assign("bem_head", head);
    MNE_VERIFY(mapper.buildMapping(surfaces, mne::Transform(), false));
    MNE_VERIFY(!manager.startStreaming("ECoG", mapper, surfaces));

    // Streaming sends colours for every vertex of the mapped surface, addressed by its key
    std::string key;
    std::vector<uint32_t> colors;
    manager.setColorsAvailableCallback([&](const std::string& surfaceKey, const std::vector<uint32_t>& vertexColors) {
        key = surfaceKey;
        colors = vertexColors;
    });
    manager.setInterval(10);
    MNE_VERIFY(manager.startStreaming("EEG", mapper, surfaces));
    MNE_VERIFY(manager.isStreaming());
    MNE_VERIFY(!manager.startStreaming("EEG", mapper, surfaces));
    MNE_TRY_COMPARE((receiver.process(), colors.size()), std::size_t(6));
    MNE_COMPARE(key, std::string("bem_head"));
    manager.stopStreaming();
    MNE_VERIFY(!manager.isStreaming());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestVizBrainSceneIntegration, MNE_TEST(brainView_constructAndSetters), MNE_TEST(brainView_multiViewApi), MNE_TEST(brainView_appearanceSetters), MNE_TEST(brainSceneTree_objects), MNE_TEST(brainView_pickLabels), MNE_TEST(brainView_liveOverlays), MNE_TEST(brainView_streamingApi), MNE_TEST(brainView_clearRemovesObjectsAndRows), MNE_TEST(brainView_clickVersusDrag), MNE_TEST(brainView_headMovementPath), MNE_TEST(rtSourceInterpolationMatWorker_basics), MNE_TEST(rtSensorInterpolationMatWorker_basics), MNE_TEST(sourceEstimateSession_basics), MNE_TEST(sensorStreamSession_basics), MNE_TEST(stcLoadingWorker_basics), MNE_TEST(brainSurface_advanced), MNE_TEST(dipoleObject_basics), MNE_TEST(rtWorkers_extended), MNE_TEST(rtDataWorkers_basics), MNE_TEST(dipoleObject_extended), MNE_TEST(dipoleObject_deterministicColors), MNE_TEST(networkObject_thresholdAndInstances), MNE_TEST(sourceEstimateOverlay_colorsSurface), MNE_TEST(polylineObject_segments))
