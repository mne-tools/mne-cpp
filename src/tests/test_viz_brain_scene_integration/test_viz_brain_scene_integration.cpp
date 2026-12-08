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
 *           and PolylineObject. Everything runs on the CPU; QtTest only drives the tests and the event loop the
 *           worker results are delivered through.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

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
#include <mne/viz/host/settings_store.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>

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

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne;

namespace
{

constexpr Color kGray{128, 128, 128, 255};

// Records each callback invocation as a row of QVariants, as QSignalSpy does for signals
template<typename Calls>
auto recordInto(Calls& calls)
{
    return [&calls](const auto&... args) {
        calls.append(QList<QVariant>{QVariant::fromValue(args)...});
    };
}

/** Runs worker results on the thread of @p receiver through its event loop, as qt::queued_dispatcher does. */
Dispatcher queuedOn(QObject& receiver)
{
    return [&receiver](std::function<void()> task) {
        QMetaObject::invokeMethod(&receiver, std::move(task), Qt::QueuedConnection);
    };
}

QString dataDir()
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/../resources/data/mne-cpp-test-data/");
}

std::filesystem::path dataPath(const QString& relative)
{
    return std::filesystem::path((dataDir() + relative).toStdU16String());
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
class TestVizBrainSceneIntegration : public QObject
{
    Q_OBJECT

private slots:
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

    QVERIFY(view.viewCount() > 0);
    QVERIFY(view.isInfoPanelVisible());
    view.setInitialCameraRotation(Eigen::Quaternionf(Eigen::AngleAxisf(static_cast<float>(M_PI / 2.0), Eigen::Vector3f::UnitY())));
    view.setVisualizationEditTarget(0);
    view.setInfoPanelVisible(false);
    QVERIFY(!view.isInfoPanelVisible());
    view.setInfoPanelVisible(true);
    QVERIFY(view.isInfoPanelVisible());

    // Without surfaces the per-pane queries still answer
    QVERIFY(!view.activeSurfaceForTarget(0).empty());
    QVERIFY(!view.shaderModeForTarget(0).empty());
    QVERIFY(!view.bemShaderModeForTarget(0).empty());
    QVERIFY(!view.overlayModeForTarget(0).empty());
    QVERIFY(!view.megFieldMapOnHeadForTarget(0));

    // A missing file and a FIFF file without averages hold no evoked sets
    QVERIFY(BrainSceneView::probeEvokedSets("/nonexistent/path.fif").empty());
    QVERIFY(BrainSceneView::probeEvokedSets(dataPath(QStringLiteral("subjects/sample/bem/sample-oct-6-src.fif"))).empty());
    view.setMegHelmetOverride("");

    // Loaders register their data in the tree: without a tree they refuse, a network still renders
    QTemporaryDir dir;
    mne::ECD ecd;
    ecd.valid = true;
    ecd.time = 0.1f;
    ecd.rd = Eigen::Vector3f(0.0f, 0.0f, 0.05f);
    ecd.Q = Eigen::Vector3f(1e-8f, 0.0f, 0.0f);
    ecd.good = 0.9f;
    mne::Dipole dipoles;
    dipoles.push_back(ecd);
    const std::filesystem::path dipPath(dir.filePath(QStringLiteral("one.dip")).toStdU16String());
    QVERIFY(dipoles.save_dipoles_dip(dipPath));
    mne::ConnectivityNetwork network("Coherence");
    network.add_node(Eigen::Vector3f::Zero());
    network.add_node(Eigen::Vector3f::Constant(0.01f));
    network.add_edge(mne::NetworkEdge(0, 1, Eigen::MatrixXd::Constant(1, 1, 0.5)));
    const std::filesystem::path avePath = dataPath(QStringLiteral("MEG/sample/sample_audvis-ave.fif"));
    const std::filesystem::path fwdPath = dataPath(QStringLiteral("Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif"));
    const std::filesystem::path transPath = dataPath(QStringLiteral("MEG/sample/all-trans.fif"));
    QVERIFY(!view.loadSensors(avePath));
    QVERIFY(!view.loadDipoles(dipPath));
    QVERIFY(!view.loadSourceSpace(fwdPath));
    QVERIFY(view.loadNetwork(network, "Coherence"));

    // Dipoles alone frame the camera: the view centre looks at an off-axis dipole
    {
        mne::ECD offAxis = ecd;
        offAxis.rd = Eigen::Vector3f(0.08f, 0.06f, 0.05f);
        mne::Dipole offAxisSet;
        offAxisSet.push_back(offAxis);
        const std::filesystem::path offAxisPath(dir.filePath(QStringLiteral("off-axis.dip")).toStdU16String());
        QVERIFY(offAxisSet.save_dipoles_dip(offAxisPath));
        BrainSceneTree dipTree;
        BrainSceneView dipView;
        dipView.setTree(&dipTree);
        dipView.resize(sizeOf(800, 600));
        dipView.showSingleView();
        dipView.setDipoleVisible(true);
        QVERIFY(dipView.loadDipoles(offAxisPath));
        std::string hovered;
        dipView.callbacks().hovered_region_changed = [&](const std::string& name) {
            hovered = name;
        };
        dipView.castRay(Point{400, 300});
        QVERIFY(!hovered.empty());
    }

    BrainSceneTree tree;
    BrainSceneView modelView;
    modelView.setTree(&tree);
    modelView.resize(sizeOf(800, 600));
    QVERIFY(modelView.loadDipoles(dipPath));
    QVERIFY(modelView.loadSensors(avePath));
    QVERIFY(modelView.loadNetwork(network, "Coherence"));
    QVERIFY(tree.children(-1).size() >= 3);

    // Cardinal fiducials come in head coordinates, in MRI ones once the head <-> MRI transform is loaded
    // (MNE-Python: apply_trans(invert_transform(mri_head_t), dig[k]["r"]))
    std::map<int, Eigen::Vector3f> fiducials = modelView.cardinalFiducialsInMri();
    QCOMPARE(fiducials.size(), std::size_t(3));
    QVERIFY(std::fabs(fiducials[FIFFV_POINT_LPA].x() + 0.07137661f) < 1e-6f);
    QVERIFY(!modelView.loadTransformation(std::filesystem::path(dir.filePath(QStringLiteral("missing-trans.fif")).toStdU16String())));
    QVERIFY(modelView.loadTransformation(transPath));
    // The helmet follows the transform in either order of loading, into MRI coordinates
    {
        BrainSceneTree laterTree;
        BrainSceneView later;
        later.setTree(&laterTree);
        QVERIFY(later.loadTransformation(transPath));
        QVERIFY(later.loadSensors(avePath));
        const Eigen::MatrixX3f before = modelView.surfaces().at("sens_surface_meg")->vertexPositions();
        const Eigen::MatrixX3f after = later.surfaces().at("sens_surface_meg")->vertexPositions();
        QCOMPARE(after.rows(), before.rows());
        QVERIFY((after - before).cwiseAbs().maxCoeff() < 1e-6f);
        later.clearTransformation();
        QVERIFY((later.surfaces().at("sens_surface_meg")->vertexPositions() - before).rowwise().norm().mean() > 0.01f);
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
    QVERIFY(dipoleHitAt(Eigen::Vector3f(0.00381462f, -0.01784828f, 0.0130306f)));
    QVERIFY(!dipoleHitAt(Eigen::Vector3f(0.0f, 0.0f, 0.05f)));
    modelView.clearTransformation();
    QVERIFY(dipoleHitAt(Eigen::Vector3f(0.0f, 0.0f, 0.05f)));
    // Hiding the dipole set in the tree hides it
    const std::vector<int> dipoleNodes = nodesOf(tree, BrainSceneTree::Kind::Dipoles);
    QCOMPARE(dipoleNodes.size(), std::size_t(1));
    const int dipoleNode = dipoleNodes.front();
    QVERIFY(!dipoleHitAt(Eigen::Vector3f(0.00381462f, -0.01784828f, 0.0130306f)));
    tree.setVisible(dipoleNode, false);
    QVERIFY(!dipoleHitAt(Eigen::Vector3f(0.0f, 0.0f, 0.05f)));
    tree.setVisible(dipoleNode, true);
    QVERIFY(dipoleHitAt(Eigen::Vector3f(0.0f, 0.0f, 0.05f)));
    // The node transform moves the dipoles in head coordinates, before head -> MRI:
    // MNE-Python apply_trans puts head (0, 0, 150) mm at MRI (7.3, -76.1, 94.2) mm
    Eigen::Matrix4f shift = Eigen::Matrix4f::Identity();
    shift(2, 3) = 0.1f;
    tree.setTransform(dipoleNode, shift);
    QVERIFY(!dipoleHitAt(Eigen::Vector3f(0.0f, 0.0f, 0.05f)));
    QVERIFY(dipoleHitAt(Eigen::Vector3f(0.0f, 0.0f, 0.15f)));
    QVERIFY(modelView.loadTransformation(transPath));
    QVERIFY(!dipoleHitAt(Eigen::Vector3f(0.00381462f, -0.01784828f, 0.0130306f)));
    QVERIFY(dipoleHitAt(Eigen::Vector3f(0.00730404f, -0.07614912f, 0.09420224f)));
    tree.setTransform(dipoleNode, Eigen::Matrix4f::Identity());
    QVERIFY(dipoleHitAt(Eigen::Vector3f(0.00381462f, -0.01784828f, 0.0130306f)));
    modelView.clearCameraFocusOverride();

    fiducials = modelView.cardinalFiducialsInMri();
    const std::map<int, Eigen::Vector3f> expected{{FIFFV_POINT_LPA, Eigen::Vector3f(-0.06925742f, 0.01058946f, -0.02500086f)},
                                                  {FIFFV_POINT_NASION, Eigen::Vector3f(0.00337909f, 0.09465942f, 0.03225918f)},
                                                  {FIFFV_POINT_RPA, Eigen::Vector3f(0.07728562f, 0.01205367f, -0.03024882f)}};
    for (const auto& [kind, position] : expected) {
        QVERIFY2((fiducials[kind] - position).norm() < 1e-6f, qPrintable(QString::number(kind)));
    }
    modelView.clearTransformation();
    QVERIFY(std::fabs(modelView.cardinalFiducialsInMri()[FIFFV_POINT_LPA].x() + 0.07137661f) < 1e-6f);

    // The head <-> MRI transform is found wherever it sits in the file; a file without one is refused
    mne::TransformSet allTrans;
    QVERIFY(read_trans_chain(transPath, allTrans) > 0);
    const mne::Transform devHead(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Eigen::Matrix3f::Identity(), Eigen::Vector3f(0.0f, 0.0f, 0.04f));
    const QString reordered = dir.filePath(QStringLiteral("mri-head-first-trans.fif"));
    const QString devOnly = dir.filePath(QStringLiteral("dev-head-trans.fif"));
    for (const QString& path : {reordered, devOnly}) {
        auto stream = mne::FIFFStream::start_file(path.toStdU16String());
        QVERIFY(stream);
        if (path == reordered) {
            stream->write_coord_trans(allTrans.head_surf_RAS_t.inverted());
        }
        stream->write_coord_trans(devHead);
        stream->end_file();
    }
    QVERIFY(modelView.loadTransformation(std::filesystem::path(reordered.toStdU16String())));
    fiducials = modelView.cardinalFiducialsInMri();
    for (const auto& [kind, position] : expected) {
        QVERIFY2((fiducials[kind] - position).norm() < 1e-6f, qPrintable(QString::number(kind)));
    }
    QVERIFY(!modelView.loadTransformation(std::filesystem::path(devOnly.toStdU16String())));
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
    QCOMPARE(view.viewCount(), 4);
    view.resetMultiViewLayout();

    view.setViewportEnabled(0, true);
    view.setViewportEnabled(0, false);
    QVERIFY(!view.isViewportEnabled(0));
    view.setViewportCameraPreset(0, 1);
    QCOMPARE(view.viewportCameraPreset(0), 1);

    // Dragging the vertical splitter of the 2x2 layout from the centre to 500 px moves the pane boundary:
    // x = 450 then lies in the first pane instead of the second, also in a view opened afterwards
    view.setViewportEnabled(0, true);
    view.resetMultiViewLayout();
    view.setViewCount(4);
    const auto paneAt = [](BrainSceneView& target, double x, double y) {
        click(target, x, y);
        return target.visualizationEditTarget();
    };
    QCOMPARE(paneAt(view, 450, 100), 1);
    int clicked = 0;
    view.callbacks().surface_point_clicked = [&](const Eigen::Vector3f&) {
        ++clicked;
    };
    view.handle_pointer(pointer(PointerEvent::Type::Press, 400, 100, MouseButtons::Left));
    view.handle_pointer(pointer(PointerEvent::Type::Move, 500, 100, MouseButtons::Left));
    view.handle_pointer(pointer(PointerEvent::Type::Release, 500, 100, MouseButtons::None));
    QCOMPARE(clicked, 0);
    BrainSceneView reopened(immediate_dispatcher(), &settings);
    reopened.resize(sizeOf(800, 600));
    QCOMPARE(paneAt(reopened, 450, 100), 0);
    QCOMPARE(paneAt(view, 450, 100), 0);
    view.resetMultiViewLayout();
    QCOMPARE(paneAt(view, 450, 100), 1);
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
    QCOMPARE(shaders.size(), std::size_t(2));
    QCOMPARE(view.shaderModeForTarget(-1), std::string("Standard"));
    view.setBemShaderMode("Holographic");
    view.syncBemShadersToBrainShaders();
    QCOMPARE(view.bemShaderModeForTarget(-1), std::string("Standard"));

    view.setActiveSurface("inflated");
    QCOMPARE(view.activeSurfaceForTarget(-1), std::string("inflated"));
    view.setActiveSurface("orig");
    view.setVisualizationMode("Annotation");
    view.setVisualizationMode("Surface");
    QCOMPARE(view.overlayModeForTarget(-1), std::string("Surface"));

    view.setHemiVisible(0, true);
    view.setHemiVisible(1, false);
    view.setBemVisible("BEM", true);
    view.setBemHighContrast(false);
    view.setSensorVisible("MEG", true);
    view.setSensorTransEnabled(false);
    view.setDipoleVisible(false);
    view.setNetworkVisible(false);
    QVERIFY(!view.objectVisibleForTarget("network", -1));
    view.setNetworkThreshold(0.5);
    view.setNetworkColormap("Jet");
    view.setLightingEnabled(true);
    view.setLightingEnabled(false);

    // Screenshots render on the CPU, so they are written without a GPU, creating missing folders
    QTemporaryDir shots;
    const QString shot = shots.filePath(QStringLiteral("sub/view.png"));
    QVERIFY(view.takeScreenshot(std::filesystem::path(shot.toStdU16String())));
    QVERIFY(QFileInfo::exists(shot));
    QDir(shots.filePath(QStringLiteral("sub"))).removeRecursively();
    const QString cwd = QDir::currentPath();
    QDir::setCurrent(shots.path());
    QVERIFY(view.saveSnapshot());
    QVERIFY(!QDir(shots.path()).isEmpty());
    QDir::setCurrent(cwd);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainSceneTree_objects()
{
    BrainSceneTree tree;
    QCOMPARE(tree.count(), 0);

    // Empty input adds nothing
    QCOMPARE(tree.addDigitizerData({}), -1);
    QCOMPARE(tree.count(), 0);

    // One point of each kind: a category node each, the points counted together
    std::vector<mne::DigPoint> points;
    const auto point = [&points](int kind, int ident, float x, float y, float z) {
        mne::DigPoint dig;
        dig.kind = kind;
        dig.ident = ident;
        dig.r[0] = x;
        dig.r[1] = y;
        dig.r[2] = z;
        points.push_back(dig);
    };
    point(FIFFV_POINT_CARDINAL, FIFFV_POINT_NASION, 0.0f, 0.08f, 0.0f);
    point(FIFFV_POINT_CARDINAL, FIFFV_POINT_LPA, -0.07f, 0.0f, 0.0f);
    point(FIFFV_POINT_HPI, 1, 0.01f, 0.01f, 0.06f);
    point(FIFFV_POINT_EEG, 1, 0.02f, 0.02f, 0.07f);
    point(FIFFV_POINT_EXTRA, 1, 0.03f, 0.03f, 0.05f);
    QVERIFY(tree.addDigitizerData(points) >= 0);
    const std::vector<int> categories = nodesOf(tree, BrainSceneTree::Kind::Digitizer);
    QCOMPARE(categories.size(), std::size_t(4));
    std::size_t total = 0;
    for (const int id : categories) {
        const auto* data = std::get_if<BrainSceneTree::PointData>(&tree.node(id).payload);
        QVERIFY(data);
        total += data->positions.size();
    }
    QCOMPARE(total, std::size_t(5));

    // Sensors group under their type; an empty list adds only the group
    const int megGroup = tree.addSensors("MEG", {});
    QVERIFY(megGroup >= 0);
    QVERIFY(tree.children(megGroup).empty());
    BrainSceneTree::Sensor sensor;
    sensor.name = "Sensor1";
    const int eegGroup = tree.addSensors("EEG", std::vector<BrainSceneTree::Sensor>{sensor});
    QCOMPARE(tree.children(eegGroup).size(), std::size_t(1));
    QCOMPARE(tree.text(tree.children(eegGroup).front()), std::string("Sensor1"));
    QCOMPARE(nodesOf(tree, BrainSceneTree::Kind::Sensor).size(), std::size_t(1));

    // BEM surfaces group under their subject
    mne::BEMSurface head;
    head.id = 4;
    const int headNode = tree.addBemSurface("SubjectA", "head", head);
    QVERIFY(headNode >= 0);
    QCOMPARE(tree.text(headNode), std::string("head"));
    mne::BEMSurface outer;
    outer.id = 3;
    tree.addBemSurface("SubjectA", "outer_skull", outer);
    mne::BEMSurface unknown;
    unknown.id = 99;
    tree.addBemSurface("SubjectB", "unknown_bem", unknown);
    QCOMPARE(nodesOf(tree, BrainSceneTree::Kind::BEM).size(), std::size_t(3));
    QCOMPARE(tree.parent(headNode), tree.find({"SubjectA"}));

    // Networks keep their name, or a default one
    mne::ConnectivityNetwork coherence("Coherence");
    const int netNode = tree.addNetwork(coherence, "TestNet");
    QVERIFY(netNode >= 0);
    QCOMPARE(tree.text(netNode), std::string("TestNet"));
    QVERIFY(tree.addNetwork(mne::ConnectivityNetwork("PLV"), "") >= 0);

    // Empty dipole sets and source spaces are accepted without objects to show
    tree.addDipoles(mne::Dipole());
    tree.addSourceSpace(mne::SourceSpaces());

    // Visibility cascades to the children; removal takes the subtree
    const int subject = tree.find({"SubjectA"});
    tree.setVisible(subject, false);
    QVERIFY(!tree.node(headNode).visible);
    tree.remove(subject);
    QVERIFY(!tree.contains(headNode));
    QCOMPARE(nodesOf(tree, BrainSceneTree::Kind::BEM).size(), std::size_t(1));
    tree.clear();
    QCOMPARE(tree.count(), 0);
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
    QCOMPARE(hovered, std::string("BEM: Head"));
    QCOMPARE(view.lastPick().kind, PickKind::Bem);
    QCOMPARE(view.lastPick().label, std::string("BEM: Head"));

    // Hidden surfaces are not picked; a ray beside the boxes misses
    tree.setVisible(outer, false);
    view.castRay(Point{400, 300});
    QCOMPARE(hovered, std::string("BEM: Inner skull"));
    // The compartment name reaches the head whatever the node is called
    tree.setVisible(outer, true);
    view.setBemVisible("head", false);
    view.castRay(Point{400, 300});
    QCOMPARE(hovered, std::string("BEM: Inner skull"));
    view.setBemVisible("head", true);
    tree.setVisible(outer, false);
    view.castRay(Point{2, 2});
    QVERIFY(hovered.empty());

    // The geometry answers world rays directly, from the head even when it is hidden: the outer box face at z = 0.08
    Eigen::Vector3f hit;
    QVERIFY(view.intersectWorldRay(Eigen::Vector3f(0.01f, 0.01f, 1.0f), Eigen::Vector3f(0.0f, 0.0f, -1.0f), hit));
    QVERIFY((hit - Eigen::Vector3f(0.01f, 0.01f, 0.08f)).norm() < 1e-5f);
    view.clearBem();
    view.castRay(Point{400, 300});
    QVERIFY(hovered.empty());
    QVERIFY(!view.intersectWorldRay(Eigen::Vector3f(0.01f, 0.01f, 1.0f), Eigen::Vector3f(0.0f, 0.0f, -1.0f), hit));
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
    QVERIFY(!hitAtZ(0.15f));
    view.setLiveRay(Eigen::Vector3f(0.0f, 0.0f, 0.1f), Eigen::Vector3f(0.0f, 0.0f, 0.2f), yellow, 0.002f);
    QVERIFY(hitAtZ(0.15f));
    view.setLiveRay(Eigen::Vector3f(0.0f, 0.0f, 0.3f), Eigen::Vector3f(0.0f, 0.0f, 0.4f), yellow, 0.002f);
    QVERIFY(!hitAtZ(0.15f));
    QVERIFY(hitAtZ(0.35f));
    view.clearLiveRay();
    QVERIFY(!hitAtZ(0.35f));

    BrainMarker marker;
    marker.position = Eigen::Vector3f(0.0f, 0.0f, 0.5f);
    marker.color = Color{255, 0, 0, 255};
    marker.radius = 0.01f;
    view.setLiveMarkers({marker});
    marker.position = Eigen::Vector3f(0.0f, 0.0f, 0.6f);
    view.setStaticMarkers({marker});
    QVERIFY(hitAtZ(0.5f) && hitAtZ(0.6f));
    view.clearLiveMarkers();
    QVERIFY(!hitAtZ(0.5f) && hitAtZ(0.6f));
    view.clearStaticMarkers();
    QVERIFY(!hitAtZ(0.6f));

    view.setProbeVisualization(Eigen::Vector3f(0.0f, 0.0f, 0.7f), Eigen::Vector3f(0.0f, 0.0f, 1.0f), 0.05f, Color{0, 0, 255, 255},
                               Color{0, 255, 255, 255}, Eigen::Quaternionf::Identity());
    QVERIFY(hitAtZ(0.68f)); // the shaft runs back from the tip against the direction
    view.clearProbeVisualization();
    QVERIFY(!hitAtZ(0.68f));

    // Video overlay settings are clamped to sane ranges and take effect when enabled
    QVERIFY(!view.isVideoOverlayEnabled());
    view.setVideoOverlayEnabled(true);
    QVERIFY(view.isVideoOverlayEnabled());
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
    QVERIFY(!view.snapshot(160, 120).rgba.empty());
    view.setVideoOverlayEnabled(false);
    QVERIFY(!view.isVideoOverlayEnabled());
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainView_streamingApi()
{
    BrainSceneView view;

    // Source estimate queries return defaults when no estimate is loaded
    QCOMPARE(view.stcNumTimePoints(), 0);
    QCOMPARE(view.closestStcIndex(0.0f), -1);
    view.setTimePoint(0);
    view.setSourceColormap("Jet");
    view.setSourceColormap("Hot");
    view.setSourceThresholds(0.1f, 0.5f, 1.0f);

    // Real-time source streaming needs a loaded estimate
    QVERIFY(!view.isRealtimeStreaming());
    view.startRealtimeStreaming();
    QVERIFY(!view.isRealtimeStreaming());
    view.stopRealtimeStreaming();
    view.pushRealtimeSourceData(Eigen::VectorXd(0));
    view.setRealtimeInterval(50);
    view.setRealtimeLooping(false);
    view.setRealtimeLooping(true);

    // Real-time sensor streaming needs a sensor field
    QVERIFY(!view.isRealtimeSensorStreaming());
    view.startRealtimeSensorStreaming("MEG");
    QVERIFY(!view.isRealtimeSensorStreaming());
    view.stopRealtimeSensorStreaming();
    view.pushRealtimeSensorData(Eigen::VectorXf());
    view.setRealtimeSensorInterval(50);
    view.setRealtimeSensorLooping(false);
    view.setRealtimeSensorAverages(3);
    view.setRealtimeSensorColormap("Hot");

    for (const char* type : {"MEG", "EEG", "INVALID"}) {
        view.setSensorFieldVisible(type, true);
        view.setSensorFieldVisible(type, false);
        view.setSensorFieldContourVisible(type, false);
    }
    view.setMegFieldMapOnHead(false);
    view.setMegFieldMapOnHead(true);
    view.setSensorFieldColormap("Jet");
    QCOMPARE(view.closestSensorFieldIndex(0.0f), -1);
    float tmin = 0.0f;
    float tmax = 0.0f;
    QVERIFY(!view.sensorFieldTimeRange(tmin, tmax));
    view.setSourceSpaceVisible(true);
    view.setSourceSpaceVisible(false);
    view.setViewCount(3);
    QCOMPARE(view.viewCount(), 3);

    // With a scalp in the tree the sample EEG field maps onto it and streams live
    QObject receiver;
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
    const std::filesystem::path avePath = dataPath(QStringLiteral("MEG/sample/sample_audvis-ave.fif"));
    QCOMPARE(BrainSceneView::probeEvokedSets(avePath).size(), std::size_t(4));
    QList<QList<QVariant>> loaded;
    fieldView.callbacks().sensor_field_loaded = recordInto(loaded);
    QVERIFY(fieldView.loadSensorField(avePath, 0));
    QCOMPARE(loaded.size(), 1);
    QVERIFY(fieldView.sensorFieldTimeRange(tmin, tmax));
    QVERIFY(tmin < 0.0f && tmax > 0.0f);
    fieldView.startRealtimeSensorStreaming("EEG");
    QVERIFY(fieldView.isRealtimeSensorStreaming());
    fieldView.stopRealtimeSensorStreaming();
    QVERIFY(!fieldView.isRealtimeSensorStreaming());

    // The scalp's top is the centre of its bounding box at maximal z; rays hit its faces
    Eigen::Vector3f top;
    QVERIFY(fieldView.bemTopVertexInMri(top));
    QVERIFY((top - Eigen::Vector3f(0.0f, 0.0f, 0.13f)).norm() < 1e-6f);
    Eigen::Vector3f hit;
    QVERIFY(fieldView.intersectWorldRay(Eigen::Vector3f(0.01f, 0.01f, 1.0f), Eigen::Vector3f(0.0f, 0.0f, -1.0f), hit));
    QVERIFY((hit - Eigen::Vector3f(0.01f, 0.01f, 0.11f)).norm() < 1e-5f);

    // Clearing the evoked stops streaming; clearing the BEM removes the scalp from the tree and the scene
    fieldView.startRealtimeSensorStreaming("EEG");
    fieldView.clearEvoked();
    QVERIFY(!fieldView.isRealtimeSensorStreaming());
    QVERIFY(!fieldView.sensorFieldTimeRange(tmin, tmax));
    fieldView.clearBem();
    QVERIFY(!fieldView.bemTopVertexInMri(top));
    QVERIFY(!fieldView.intersectWorldRay(Eigen::Vector3f(0.01f, 0.01f, 1.0f), Eigen::Vector3f(0.0f, 0.0f, -1.0f), hit));
    QVERIFY(nodesOf(tree, BrainSceneTree::Kind::BEM).empty());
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
            tree.addSurface("sample", hemi, "white", mne::FreeSurferSurface(dataPath(QString::fromStdString("subjects/sample/surf/" + hemi + ".white"))));
        }
        mne::BEMSurfaceSet bem(dataPath(QStringLiteral("subjects/sample/bem/sample-5120-bem.fif")));
        QVERIFY(bem.size() > 0);
        tree.addBemSurface("sample", "inner_skull", bem[0]);
        QVERIFY(view.loadSensors(dataPath(QStringLiteral("MEG/sample/sample_audvis-ave.fif"))));
        QVERIFY(view.loadSourceSpace(dataPath(QStringLiteral("Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif"))));
    };
    loadAll();
    const int sensors = count(BrainSceneTree::Kind::Sensor);
    const int sourceSpaces = count(BrainSceneTree::Kind::SourceSpace);
    QCOMPARE(count(BrainSceneTree::Kind::Surface), 2);
    QCOMPARE(count(BrainSceneTree::Kind::BEM), 1);
    QVERIFY(sensors > 0 && sourceSpaces > 0);

    view.clearSurfaces();
    QCOMPARE(count(BrainSceneTree::Kind::Surface), 0);
    QCOMPARE(count(BrainSceneTree::Kind::BEM), 1);
    view.clearBem();
    QCOMPARE(count(BrainSceneTree::Kind::BEM), 0);
    QCOMPARE(count(BrainSceneTree::Kind::Sensor), sensors);
    view.clearSensors();
    QCOMPARE(count(BrainSceneTree::Kind::Sensor), 0);
    QCOMPARE(count(BrainSceneTree::Kind::SourceSpace), sourceSpaces);
    view.clearSourceSpace();
    QCOMPARE(count(BrainSceneTree::Kind::SourceSpace), 0);

    // Nothing is left to pick, and the same data loads again
    std::string hovered;
    view.callbacks().hovered_region_changed = [&](const std::string& name) {
        hovered = name;
    };
    view.castRay(Point{400, 300});
    QVERIFY(hovered.empty());
    loadAll();
    QCOMPARE(count(BrainSceneTree::Kind::Surface), 2);
    QCOMPARE(count(BrainSceneTree::Kind::Sensor), sensors);
    QCOMPARE(count(BrainSceneTree::Kind::SourceSpace), sourceSpaces);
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
    const mne::FreeSurferSurface lh(dataPath(QStringLiteral("subjects/sample/surf/lh.white")));
    const int lhNode = tree.addSurface("sample", "lh", "white", lh);
    QVERIFY(lhNode >= 0);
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
        QCOMPARE(clicked.size(), std::size_t(1));
        clicked.clear();
        dragAndRelease(true);
        QVERIFY2(clicked.empty(), qPrintable(QString::number(pane)));
    }

    // Hiding the surface in the tree hides it from picking
    tree.setVisible(lhNode, false);
    clicked.clear();
    dragAndRelease(false);
    QVERIFY(clicked.empty());
    tree.setVisible(lhNode, true);
    dragAndRelease(false);
    QCOMPARE(clicked.size(), std::size_t(1));

    // Moving the surface through its node transform moves it away from the ray, and back
    Eigen::Matrix4f away = Eigen::Matrix4f::Identity();
    away(0, 3) = 0.5f;
    tree.setTransform(lhNode, away);
    clicked.clear();
    dragAndRelease(false);
    QVERIFY(clicked.empty());
    tree.setTransform(lhNode, Eigen::Matrix4f::Identity());
    dragAndRelease(false);
    QCOMPARE(clicked.size(), std::size_t(1));

    // A double click on the surface reports its point; off the surface it reports nothing
    std::vector<Eigen::Vector3f> doubleClicked;
    view.callbacks().surface_point_double_clicked = [&](const Eigen::Vector3f& position) {
        doubleClicked.push_back(position);
    };
    view.handle_pointer(pointer(PointerEvent::Type::DoubleClick, cx, cy, MouseButtons::Left));
    QCOMPARE(doubleClicked.size(), std::size_t(1));
    QVERIFY((doubleClicked.front() - clicked.back()).norm() < 1e-6f);
    view.handle_pointer(pointer(PointerEvent::Type::DoubleClick, 2, 2, MouseButtons::Left));
    QCOMPARE(doubleClicked.size(), std::size_t(1));

    // Contact values paint the white surface of their hemisphere; an empty map clears them
    std::vector<mne::IEEGContact> grid(1);
    grid[0].name = "G1";
    grid[0].position = lh.rr().row(0).transpose();
    ElectrodeObject electrodes;
    electrodes.setImplantation(mne::IEEGImplantation(grid));
    view.setElectrodeValues({{"G1", 1.0f}}); // no electrodes yet: ignored
    view.setElectrodes(&electrodes);
    view.setElectrodeValues({{"G1", 1.0f}});
    QVERIFY(!electrodes.surfaceColors(lh.rr()).empty());
    view.setElectrodeValues({});
    QVERIFY(electrodes.surfaceColors(lh.rr()).empty());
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
    QVERIFY(clicked.empty());
    view.setTree(&tree);
    dragAndRelease(false);
    QCOMPARE(clicked.size(), std::size_t(1));

    // The single view chosen with four panes configured opens again as the single view, and multi view as multi
    QCOMPARE(BrainSceneView(immediate_dispatcher(), &settings).viewMode(), BrainSceneView::SingleView);
    QCOMPARE(BrainSceneView(immediate_dispatcher(), &settings).viewCount(), 4);
    view.showMultiView();
    QCOMPARE(BrainSceneView(immediate_dispatcher(), &settings).viewMode(), BrainSceneView::MultiView);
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
    QVERIFY2(edgeAfter < edgeBefore - 20, qPrintable(QStringLiteral("%1 -> %2").arg(edgeBefore).arg(edgeAfter)));

    BrainSceneView reopened(immediate_dispatcher(), &settings);
    reopened.setTree(&tree);
    reopened.resize(sizeOf(800, 600));
    reopened.setCameraFocusOverride(centroid, 0.1f);
    QCOMPARE(rightEdge(reopened), edgeAfter);
    view.resetSingleViewCameraState();
    QCOMPARE(rightEdge(view), edgeBefore);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainView_headMovementPath()
{
    BrainSceneView view;

    // A path needs at least one segment: no or one position clear it instead of building a degenerate one
    view.setHeadMovementPath({});
    view.setHeadMovementPath({Eigen::Vector3f(0.0f, 0.0f, 0.0f)});
    Eigen::Vector3f hit;
    QVERIFY(!view.intersectWorldRay(Eigen::Vector3f(-1.0f, 0.0f, 0.0f), Eigen::Vector3f(1.0f, 0.0f, 0.0f), hit));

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
    Eigen::VectorXi sources(3);
    sources << 0, 1, 4;
    worker.setAnnotationInfoLeft(labelIds, {a, b}, sources);
    worker.setVisualizationType(SourceInterpolationMatrixWorker::AnnotationBased);
    worker.computeInterpolationMatrix();
    QCOMPARE(nLh, 1);
    QVERIFY(lhMat);
    QCOMPARE(lhMat->rows(), Eigen::Index(6));
    QCOMPARE(lhMat->cols(), Eigen::Index(3));
    const Eigen::VectorXf values = *lhMat * Eigen::Vector3f(2.0f, 4.0f, 7.0f);
    for (int v = 0; v < 3; ++v) {
        QVERIFY(std::fabs(values(v) - 3.0f) < 1e-6f);
        QVERIFY(std::fabs(values(v + 3) - 7.0f) < 1e-6f);
    }

    // Labels need not cover the surface (e.g. an unlabelled medial wall): one row per surface vertex
    // regardless, unlabelled vertices stay at zero
    b.vertices = Eigen::VectorXi::LinSpaced(2, 4, 5);
    labelIds(3) = 0;
    worker.setAnnotationInfoLeft(labelIds, {a, b}, sources);
    worker.computeInterpolationMatrix();
    QCOMPARE(lhMat->rows(), Eigen::Index(6));
    const Eigen::VectorXf partial = *lhMat * Eigen::Vector3f(2.0f, 4.0f, 7.0f);
    QCOMPARE(partial(3), 0.0f);
    QVERIFY(std::fabs(partial(5) - 7.0f) < 1e-6f);

    // Interpolation mode on a line of 3 vertices with sources at both ends
    Eigen::MatrixX3f rr(3, 3);
    rr << 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f, 0.02f, 0.0f, 0.0f;
    std::vector<Eigen::VectorXi> neighbors(3);
    neighbors[0] = (Eigen::VectorXi(1) << 1).finished();
    neighbors[1] = (Eigen::VectorXi(2) << 0, 2).finished();
    neighbors[2] = (Eigen::VectorXi(1) << 1).finished();
    Eigen::VectorXi ends(2);
    ends << 0, 2;
    worker.setInterpolationInfoLeft(rr, neighbors, ends);
    worker.setVisualizationType(SourceInterpolationMatrixWorker::InterpolationBased);
    worker.setInterpolationFunction("linear");
    const int nBefore = nLh;
    worker.computeInterpolationMatrix();
    QCOMPARE(nLh, nBefore + 1);
    QCOMPARE(lhMat->rows(), Eigen::Index(3));
    QCOMPARE(lhMat->cols(), Eigen::Index(2));
    // Source vertices keep their own value; the middle one lies between both
    const Eigen::VectorXf line = *lhMat * Eigen::Vector2f(1.0f, 3.0f);
    QVERIFY(std::fabs(line(0) - 1.0f) < 1e-6f);
    QVERIFY(std::fabs(line(2) - 3.0f) < 1e-6f);
    QVERIFY(line(1) > 1.0f && line(1) < 3.0f);

    // The stream computes the matrices on its worker thread and streams one colour per vertex of each hemisphere;
    // its callbacks run on its threads and hand the results over to this thread
    int nCtrlLh = 0;
    int nCtrlRh = 0;
    std::vector<uint32_t> colorsLh;
    std::vector<uint32_t> colorsRh;
    Eigen::VectorXd rawLh;
    QObject receiver;
    SourceStream controller;
    controller.setNewInterpolationMatrixLeftAvailableCallback([&](const std::shared_ptr<Eigen::SparseMatrix<float>>&) {
        QMetaObject::invokeMethod(&receiver, [&] { ++nCtrlLh; }, Qt::QueuedConnection);
    });
    controller.setNewInterpolationMatrixRightAvailableCallback([&](const std::shared_ptr<Eigen::SparseMatrix<float>>&) {
        QMetaObject::invokeMethod(&receiver, [&] { ++nCtrlRh; }, Qt::QueuedConnection);
    });
    controller.setNewSmoothedDataAvailableCallback([&](const std::vector<uint32_t>& lh, const std::vector<uint32_t>& rh) {
        QMetaObject::invokeMethod(&receiver, [&, lh, rh] {
            colorsLh = lh;
            colorsRh = rh; }, Qt::QueuedConnection);
    });
    controller.setNewRawDataAvailableCallback([&](const Eigen::VectorXd& lh, const Eigen::VectorXd&) {
        QMetaObject::invokeMethod(&receiver, [&, lh] { rawLh = lh; }, Qt::QueuedConnection);
    });
    b.vertices = Eigen::VectorXi::LinSpaced(3, 3, 5);
    labelIds(3) = 20;
    controller.setVisualizationType(SourceInterpolationMatrixWorker::AnnotationBased);
    controller.setAnnotationInfoLeft(labelIds, {a, b}, sources);
    controller.setAnnotationInfoRight(labelIds, {a, b}, sources);
    controller.recomputeInterpolation();
    QTRY_COMPARE(nCtrlLh, 1);
    QTRY_COMPARE(nCtrlRh, 1);
    controller.setThresholds(0.0, 0.5, 1.0);
    controller.setTimeInterval(10);
    Eigen::VectorXd data(6);
    data << 0.0, 0.2, 1.0, 0.0, 0.2, 1.0;
    controller.addData(data);
    controller.setStreamingState(true);
    QTRY_COMPARE(colorsLh.size(), std::size_t(6));
    QCOMPARE(colorsRh.size(), std::size_t(6));
    // Vertices of one label share its mean, so they share a colour; the two labels differ
    QCOMPARE(colorsLh[1], colorsLh[0]);
    QCOMPARE(colorsLh[5], colorsLh[3]);
    QVERIFY(colorsLh[0] != colorsLh[3]);
    QCOMPARE(colorsRh, colorsLh);
    controller.setStreamSmoothedData(false);
    controller.addData(data);
    QTRY_COMPARE(rawLh.size(), Eigen::Index(3));
    QCOMPARE(rawLh(2), 1.0);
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
    QCOMPARE(eegCount, 0);

    // EEG of the sample data onto a small scalp patch: one mapping row per vertex, one column per picked EEG channel
    const mne::Evoked evoked = read_evoked((QCoreApplication::applicationDirPath() + QStringLiteral("/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif")).toStdU16String(), 0).value();
    QVERIFY(!evoked.empty());
    Eigen::MatrixX3f scalp(6, 3);
    scalp << 0.09f, 0.0f, 0.04f, -0.09f, 0.0f, 0.04f, 0.0f, 0.09f, 0.04f, 0.0f, -0.09f, 0.04f, 0.0f, 0.0f, 0.13f, 0.05f, 0.05f, 0.1f;
    worker.setEvoked(evoked);
    worker.setTransform(mne::Transform(), false);
    worker.setEegSurface("bem_head", scalp);
    worker.computeMapping();
    QCOMPARE(eegCount, 1);
    QCOMPARE(eegKey, std::string("bem_head"));
    QVERIFY(mapping && mapping->rows() == scalp.rows() && mapping->cols() == std::ssize(pick));
    // The file's own bad channels (EEG 053) are left out, as in SensorFieldMapper and MNE-Python
    QVERIFY(!evoked.info.bads.empty());
    for (int k : pick) {
        QCOMPARE(evoked.info.chs[k].kind, FIFFV_EEG_CH);
        QVERIFY(!std::ranges::contains(evoked.info.bads, evoked.info.chs[k].ch_name));
    }

    // Same mapping as FieldMap with the origin fitted to the head shape (MNE-Python's make_field_map origin="auto")
    std::vector<mne::ChannelInfo> eegChs;
    eegChs.reserve(pick.size());
    for (int k : pick) {
        eegChs.push_back(evoked.info.chs[k]);
    }
    auto coils = mne::SensorCoilSet::create_eeg_els(eegChs, static_cast<int>(eegChs.size()), mne::Transform());
    const auto expected = mne::FieldMap::computeEegMapping(*coils, scalp, SensorFieldMapper::fitSphereOrigin(evoked.info), 0.06f, 1e-3f);
    QVERIFY((*mapping - *expected).cwiseAbs().maxCoeff() <= 1e-5f * expected->cwiseAbs().maxCoeff());

    const int nEeg = static_cast<int>(pick.size());

    // Channels passed as bad are left out
    const std::string firstEeg = evoked.info.chs[pick.front()].ch_name;
    worker.setBadChannels({firstEeg});
    worker.computeMapping();
    QCOMPARE(eegCount, 2);
    for (int k : pick) {
        QVERIFY(evoked.info.chs[k].ch_name != firstEeg);
    }
    worker.setBadChannels({});

    // The stream computes the same mapping on its worker thread and streams colours onto that surface; its
    // callbacks run on its threads and hand the results over to this thread
    std::string controllerKey;
    int controllerPicks = 0;
    std::string colorKey;
    std::vector<uint32_t> colors;
    Eigen::VectorXf raw;
    QObject receiver;
    SensorStream controller;
    controller.setNewEegMappingAvailableCallback([&](const std::string& key, const std::shared_ptr<Eigen::MatrixXf>&, const std::vector<int>& picked) {
        QMetaObject::invokeMethod(&receiver, [&, key, count = static_cast<int>(picked.size())] {
            controllerKey = key;
            controllerPicks = count; }, Qt::QueuedConnection);
    });
    controller.setNewSensorColorsAvailableCallback([&](const std::string& key, const std::vector<uint32_t>& vertexColors) {
        QMetaObject::invokeMethod(&receiver, [&, key, vertexColors] {
            colorKey = key;
            colors = vertexColors; }, Qt::QueuedConnection);
    });
    controller.setNewRawSensorDataAvailableCallback([&](const Eigen::VectorXf& values) {
        QMetaObject::invokeMethod(&receiver, [&, values] { raw = values; }, Qt::QueuedConnection);
    });
    controller.setEvoked(evoked);
    controller.setTransform(mne::Transform(), false);
    controller.setEegSurface("bem_head", scalp);
    controller.recomputeMapping();
    QTRY_COMPARE(controllerKey, std::string("bem_head"));
    QCOMPARE(controllerPicks, nEeg);
    controller.setTimeInterval(10);
    controller.addData(Eigen::VectorXf::Constant(nEeg, 1e-6f));
    controller.setStreamingState(true);
    QTRY_COMPARE(colors.size(), static_cast<std::size_t>(scalp.rows()));
    QCOMPARE(colorKey, std::string("bem_head"));
    controller.setStreamSmoothedData(false);
    controller.addData(Eigen::VectorXf::Constant(nEeg, 1e-6f));
    QTRY_COMPARE(raw.size(), static_cast<Eigen::Index>(nEeg));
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
                            &lhSurface,
                            &rhSurface,
                            0.05);

    // Accessors must not crash and return sensible defaults
    QVERIFY(!worker.hasLh());
    QVERIFY(!worker.hasRh());
    QVERIFY(!worker.interpolationMatLh());
    QVERIFY(!worker.interpolationMatRh());

    // Neither file exists: two read errors, then failure
    QList<QList<QVariant>> errorSpy;
    worker.setErrorCallback(recordInto(errorSpy));
    QList<QList<QVariant>> finishedSpy;
    worker.setFinishedCallback(recordInto(finishedSpy));
    worker.process();
    QCOMPARE(errorSpy.size(), 3);
    QCOMPARE(finishedSpy.size(), 1);
    QVERIFY(!finishedSpy.at(0).at(0).toBool());

    // A left-hemisphere STC with sources at two vertices of a 4-vertex surface; the right one is missing
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString lhPath = dir.filePath(QStringLiteral("test-lh.stc"));
    Eigen::MatrixXd data(2, 3);
    data << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0;
    Eigen::VectorXi vertices(2);
    vertices << 0, 3;
    {
        QVERIFY(mne::SourceEstimate(data, vertices, 0.0f, 0.001f).write(lhPath.toStdU16String()));
    }
    Eigen::MatrixX3f rr(4, 3);
    rr << 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.01f, 0.01f, 0.0f;
    Eigen::MatrixX3i tris(2, 3);
    tris << 0, 1, 2, 1, 3, 2;
    lhSurface.createFromData(rr, tris, kGray);
    STCLoadingWorker loader(lhPath.toStdU16String(), {}, &lhSurface, &rhSurface, 0.05);
    QList<QList<QVariant>> loadedSpy;
    loader.setFinishedCallback(recordInto(loadedSpy));
    QList<QList<QVariant>> progressSpy;
    loader.setProgressCallback(recordInto(progressSpy));
    loader.process();
    QCOMPARE(loadedSpy.size(), 1);
    QVERIFY(loadedSpy.at(0).at(0).toBool());
    QVERIFY(loader.hasLh());
    QVERIFY(!loader.hasRh());
    QCOMPARE(loader.stcLh().data, data);
    // One row per surface vertex, one column per source; each source vertex takes its own value
    const auto mat = loader.interpolationMatLh();
    QVERIFY(mat);
    QCOMPARE(mat->rows(), Eigen::Index(4));
    QCOMPARE(mat->cols(), Eigen::Index(2));
    QVERIFY(std::fabs(mat->coeff(0, 0) - 1.0f) < 1e-6f);
    QVERIFY(std::fabs(mat->coeff(3, 1) - 1.0f) < 1e-6f);
    QVERIFY(progressSpy.size() > 2);
    QCOMPARE(progressSpy.last().at(0).toInt(), 100);

    // The Qt-free session loads in the background and, with the immediate dispatcher, reports on the loading thread
    {
        auto lhPial = std::make_shared<BrainSurface>();
        lhPial->createFromData(rr, tris, kGray);
        const std::map<std::string, std::shared_ptr<BrainSurface>> surfaces = {{"lh_pial", lhPial}};
        SourceEstimateSession session;
        std::atomic<int> loadedPoints{-1};
        session.setLoadedCallback([&](int numTimePoints) { loadedPoints = numTimePoints; });
        QVERIFY(session.load(lhPath.toStdU16String(), {}, surfaces, "pial"));
        QTRY_VERIFY(loadedPoints.load() >= 0);
        QCOMPARE(loadedPoints.load(), 3);
        QCOMPARE(session.numTimePoints(), 3);
        QCOMPARE(session.closestIndex(0.0015f), 2);
    }

    // Cancelled before it starts: no matrix, failure
    STCLoadingWorker cancelled(lhPath.toStdU16String(), {}, &lhSurface, &rhSurface, 0.05);
    QList<QList<QVariant>> cancelledSpy;
    cancelled.setFinishedCallback(recordInto(cancelledSpy));
    cancelled.requestCancel();
    QVERIFY(cancelled.isCancelled());
    cancelled.process();
    QCOMPARE(cancelledSpy.size(), 1);
    QVERIFY(!cancelledSpy.at(0).at(0).toBool());
    QVERIFY(!cancelled.interpolationMatLh());
}

//=============================================================================================================

void TestVizBrainSceneIntegration::brainSurface_advanced()
{
    BrainSurface surf;

    // Default state — no vertices
    QVERIFY(surf.vertexPositions().rows() == 0);
    QVERIFY(surf.vertexNormals().rows() == 0);
    QCOMPARE(surf.geometryStream().bytes, 0u);
    QCOMPARE(surf.indexStream().bytes, 0u);

    // createFromData with a single triangle (3 vertices)
    Eigen::MatrixX3f verts(3, 3);
    verts << 0.0f, 0.0f, 0.0f,
        0.01f, 0.0f, 0.0f,
        0.0f, 0.01f, 0.0f;
    Eigen::MatrixX3i tris(1, 3);
    tris << 0, 1, 2;
    surf.createFromData(verts, tris, Color{200, 200, 200, 255});

    QCOMPARE(surf.vertexPositions().rows(), 3);
    QCOMPARE(surf.vertexNormals().rows(), 3);

    // CPU-only setters
    surf.setVisible(false);
    surf.setVisible(true);
    surf.setSelected(true);
    surf.setSelected(false);
    surf.setSelectedRegion(0);
    surf.setSelectedRegion(-1);
    surf.setUseDefaultColor(true);
    surf.setUseDefaultColor(false);
    QCOMPARE(surf.colorsRef()[1], pack_abgr(255, 255, 255, 255));
    surf.setColor(Color{10, 20, 30, 128});
    QCOMPARE(surf.colorsRef()[1], pack_abgr(10, 20, 30, 128));
    surf.setUseDefaultColor(true);
    QCOMPARE(surf.colorsRef()[1], pack_abgr(10, 20, 30, 128));
    // Placing the surface keeps its colours
    Eigen::Matrix4f shift = Eigen::Matrix4f::Identity();
    shift(2, 3) = 0.01f;
    surf.applyTransform(shift);
    QVERIFY((surf.vertexDataRef()[1].pos - Eigen::Vector3f(0.01f, 0.0f, 0.01f)).norm() < 1e-6f);
    QCOMPARE(surf.colorsRef()[1], pack_abgr(10, 20, 30, 128));
    surf.applyTransform(Eigen::Matrix4f::Identity());
    QVERIFY((surf.vertexDataRef()[1].pos - Eigen::Vector3f(0.01f, 0.0f, 0.0f)).norm() < 1e-6f);
    QCOMPARE(surf.colorsRef()[1], pack_abgr(10, 20, 30, 128));
    surf.setVisualizationMode(mne::viz::ModeSurface);
    surf.setVisualizationMode(mne::viz::ModeScientific);
    surf.setVisualizationMode(mne::viz::ModeSourceEstimate);
    surf.setVisualizationMode(mne::viz::ModeAnnotation);

    // applySourceEstimateColors
    std::vector<uint32_t> colors(3, 0xFF808080u);
    surf.applySourceEstimateColors(colors);

    // verticesAsMatrix
    auto vm = surf.verticesAsMatrix();
    QCOMPARE(vm.rows(), 3);

    // boundingBox
    Eigen::Vector3f bMin, bMax;
    surf.boundingBox(bMin, bMax);
    QVERIFY(bMax.x() >= bMin.x());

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
    QCOMPARE((int)neighbors.size(), 3);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::dipoleObject_basics()
{
    DipoleObject obj;

    // No instances before load
    QCOMPARE(obj.streams().instanceCount, 0);
    QCOMPARE(obj.streams().instances.bytes, 0u);

    // intersect on empty instance data — returns -1 immediately
    float dist = 0.0f;
    int idx = obj.intersect(Eigen::Vector3f(0, 0, 1), Eigen::Vector3f(0, 0, -1), dist);
    QCOMPARE(idx, -1);

    // setSelected with out-of-range indices — must not crash
    obj.setSelected(-1, true);
    obj.setSelected(0, false);

    Eigen::Vector3f bMin;
    Eigen::Vector3f bMax;
    QVERIFY(!obj.boundingBox(bMin, bMax));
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
        Eigen::VectorXi emptyVtx;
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
        QVERIFY(qAbs(manager.tstep()) < 1e-6f);
        QVERIFY(qAbs(manager.tmin()) < 1e-6f);
        QCOMPARE(manager.closestIndex(0.0f), -1);
        QVERIFY(manager.overlay() == nullptr);
        manager.stopStreaming();
        manager.setInterval(50);
        manager.setLooping(true);
        manager.setLooping(false);
        Eigen::VectorXd emptyData;
        manager.pushData(emptyData);
        QVERIFY(!manager.isLoading());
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
        QCOMPARE(first.color(i), DipoleObject::paletteColor(static_cast<std::size_t>(i)));
        QCOMPARE(second.color(i), first.color(i));
    }
    QVERIFY(first.color(0) != first.color(1) && first.color(1) != first.color(2));
    QCOMPARE(DipoleObject::paletteColor(10), DipoleObject::paletteColor(0));

    // Colours of their own, one per dipole, as a figure's legend gives them; a wrong count falls back to the palette
    const std::vector<Color> pairs{{200, 30, 30, 255}, {200, 30, 30, 255}, {20, 80, 160, 255}};
    DipoleObject coloured;
    coloured.load(ecdSet, pairs);
    for (int i = 0; i < ecdSet.size(); ++i) {
        QCOMPARE(coloured.color(i), pairs[static_cast<std::size_t>(i)]);
    }
    DipoleObject fallback;
    fallback.load(ecdSet, {pairs.front()});
    QCOMPARE(fallback.color(2), DipoleObject::paletteColor(2));
    QCOMPARE(fallback.color(3), (Color{0, 0, 0, 255}));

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
    QVERIFY(!once.rgba.empty());
    QVERIFY(once.rgba == twice.rgba);
    // The arrows are drawn in their colours: the third one, beside the sphere, in the blue of the second pair
    int blue = 0;
    for (std::size_t p = 0; p + 3 < once.rgba.size(); p += 4) {
        blue += once.rgba[p + 2] > once.rgba[p] + 60 ? 1 : 0;
    }
    QVERIFY(blue > 20);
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
    QCOMPARE(ecdSet.size(), (qint32)2);

    DipoleObject obj;

    // load() — pure CPU: createGeometry() + instance data setup
    obj.load(ecdSet);
    QVERIFY(obj.instanceCount() > 0);

    // The bounds span the dipole positions
    Eigen::Vector3f pos;
    Eigen::Vector3f bMax;
    QVERIFY(obj.boundingBox(pos, bMax));
    QVERIFY((pos - Eigen::Vector3f(-0.01f, 0.01f, 0.03f)).norm() < 1e-7f);
    QVERIFY((bMax - Eigen::Vector3f(0.01f, 0.02f, 0.04f)).norm() < 1e-7f);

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
    QVERIFY(minCorner() == pos);

    Eigen::Matrix4f translate = Eigen::Matrix4f::Identity();
    translate(0, 3) = 0.01f;
    obj.applyTransform(translate);
    obj.applyTransform(translate);
    QVERIFY((minCorner() - (pos + Eigen::Vector3f(0.01f, 0.0f, 0.0f))).norm() < 1e-7f);
    obj.applyTransform(identity);
    QVERIFY((minCorner() - pos).norm() < 1e-7f);

    // intersect — ray casting against cone geometry
    float dist = 0.0f;
    int hitIdx = obj.intersect(Eigen::Vector3f(0, 10, 0), Eigen::Vector3f(0, -1, 0), dist);
    Q_UNUSED(hitIdx);
    Q_UNUSED(dist);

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
    QVERIFY(!obj.hasData());
    QCOMPARE(obj.nodeInstanceCount(), 0);
    QCOMPARE(obj.edgeInstanceCount(), 0);

    // Chain 0 -- 1 -- 2 -- 3 with weights 0.2, 0.5, 1.0 and an isolated node 4
    mne::ConnectivityNetwork network("Coherence");
    for (int i = 0; i < 5; ++i) {
        network.add_node(Eigen::Vector3f(0.01f * static_cast<float>(i), 0.0f, 0.05f));
    }
    const double weights[] = {0.2, 0.5, 1.0};
    for (int i = 0; i < 3; ++i) {
        network.add_edge(mne::NetworkEdge(i, i + 1, Eigen::MatrixXd::Constant(1, 1, weights[i])));
    }

    obj.load(network, "Jet");
    QVERIFY(obj.hasData());
    QVERIFY(obj.nodeStreams().indexCount > 0 && obj.nodeStreams().indexCount % 3 == 0);
    QVERIFY(obj.edgeStreams().indexCount > 0 && obj.edgeStreams().indexCount % 3 == 0);

    // Only connected nodes and kept edges are instanced; the threshold drops weak edges
    obj.setThreshold(0.0);
    QCOMPARE(obj.nodeInstanceCount(), 4);
    QCOMPARE(obj.edgeInstanceCount(), 3);
    obj.setThreshold(0.4);
    QCOMPARE(obj.edgeInstanceCount(), 2);
    QCOMPARE(obj.nodeInstanceCount(), 3);
    obj.setThreshold(0.9);
    QCOMPARE(obj.edgeInstanceCount(), 1);
    QCOMPARE(obj.nodeInstanceCount(), 2);

    // A colour map change keeps the instances
    obj.setColormap("Hot");
    QCOMPARE(obj.edgeInstanceCount(), 1);

    obj.setVisible(false);
    QVERIFY(!obj.isVisible());
}

//=============================================================================================================

void TestVizBrainSceneIntegration::sourceEstimateOverlay_colorsSurface()
{
    SourceEstimateOverlay overlay;
    QVERIFY(!overlay.isLoaded());
    QCOMPARE(overlay.numTimePoints(), 0);
    QVERIFY(!overlay.loadStc("/nonexistent-lh.stc", 0));

    // Left hemisphere: sources at vertices 0 and 2 of a 4-vertex surface, two time points
    Eigen::MatrixXd data(2, 2);
    data << 1.0, -4.0,
        4.0, 2.0;
    Eigen::VectorXi vertices(2);
    vertices << 0, 2;
    overlay.setStcData(mne::SourceEstimate(data, vertices, -0.1f, 0.01f), 0);
    QVERIFY(overlay.isLoaded());
    QCOMPARE(overlay.numTimePoints(), 2);
    QCOMPARE(overlay.tmin(), -0.1f);
    QCOMPARE(overlay.tstep(), 0.01f);
    QVERIFY(std::fabs(overlay.timeAtIndex(1) - (-0.09f)) < 1e-6f);

    // The automatic range spans the magnitudes the overlay colours: |data| from 1 to 4
    overlay.updateThresholdsFromData();
    QCOMPARE(overlay.thresholdMin(), 1.0f);
    QCOMPARE(overlay.thresholdMid(), 2.5f);
    QCOMPARE(overlay.thresholdMax(), 4.0f);

    Eigen::MatrixX3f rr(4, 3);
    rr << 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0;
    Eigen::MatrixX3i tris(2, 3);
    tris << 0, 1, 2, 1, 3, 2;
    BrainSurface surface;
    surface.createFromData(rr, tris, kGray);
    surface.setHemi(0);

    // Time 0: vertex 2 is at the maximum (opaque, top of the map); vertex 0 at the minimum is transparent
    overlay.setColormap("Hot");
    overlay.applyToSurface(&surface, 0);
    const auto& colors = surface.colorsRef();
    const Color top = map_color("Hot", 1.0);
    const uint32_t vertex2 = colors[2];
    QCOMPARE(static_cast<int>(vertex2 & 0xFFu), static_cast<int>(top.r));
    QCOMPARE(static_cast<int>((vertex2 >> 8) & 0xFFu), static_cast<int>(top.g));
    QCOMPARE(static_cast<int>((vertex2 >> 16) & 0xFFu), static_cast<int>(top.b));
    QCOMPARE(colors[0] & 0xFFFFFFu, colors[1] & 0xFFFFFFu);

    // Time 1 uses |-4| = 4 for vertex 0; out-of-range indices are clamped to the last time
    overlay.applyToSurface(&surface, 99);
    QCOMPARE(surface.colorsRef()[0] & 0xFFFFFFu, vertex2 & 0xFFFFFFu);

    // The data column concatenates both hemispheres
    Eigen::MatrixXd rhData(1, 2);
    rhData << 5.0, 6.0;
    Eigen::VectorXi rhVertices(1);
    rhVertices << 1;
    overlay.setStcData(mne::SourceEstimate(rhData, rhVertices, -0.1f, 0.01f), 1);
    const Eigen::VectorXd column = overlay.sourceDataColumn(1);
    QCOMPARE(column.size(), Eigen::Index(3));
    QCOMPARE(column(0), -4.0);
    QCOMPARE(column(2), 6.0);
    double minVal = 0.0;
    double maxVal = 0.0;
    overlay.getDataRange(minVal, maxVal);
    QCOMPARE(maxVal, 6.0);

    // A surface of the other hemisphere without data stays untouched
    BrainSurface other;
    other.createFromData(rr, tris, kGray);
    other.setHemi(2);
    const uint32_t before = other.colorsRef()[0];
    overlay.applyToSurface(&other, 0);
    QCOMPARE(other.colorsRef()[0], before);
    overlay.applyToSurface(nullptr, 0);
}

//=============================================================================================================

void TestVizBrainSceneIntegration::polylineObject_segments()
{
    // The geometry and instance maths need no GPU, so they can be checked
    // directly. Driving this through BrainView only proves it does not crash.
    PolylineObject polyline;

    // Too few points to form a segment means nothing to draw.
    QVERIFY(!polyline.hasData());
    QCOMPARE(polyline.instanceCount(), 0);

    polyline.setPoints({Eigen::Vector3f(0.0f, 0.0f, 0.0f)});
    QCOMPARE(polyline.instanceCount(), 0);

    // N points must give exactly N-1 segments.
    std::vector<Eigen::Vector3f> vecPoints;
    vecPoints.reserve(8);
    for (int i = 0; i < 8; ++i) {
        vecPoints.push_back(Eigen::Vector3f(0.001f * i, 0.0f, 0.0f));
    }
    polyline.setPoints(vecPoints);
    QCOMPARE(polyline.instanceCount(), 7);
    QVERIFY(polyline.hasData());

    // A stationary subject produces repeated positions. Those segments have no
    // direction to orient by and must be dropped rather than turned into a NaN
    // rotation.
    polyline.setPoints({Eigen::Vector3f(0.0f, 0.0f, 0.0f),
                        Eigen::Vector3f(0.0f, 0.0f, 0.0f),
                        Eigen::Vector3f(0.0f, 0.0f, 0.01f)});
    QCOMPARE(polyline.instanceCount(), 1);

    // A path made only of repeated positions collapses to nothing drawable.
    polyline.setPoints({Eigen::Vector3f(0.02f, 0.0f, 0.0f),
                        Eigen::Vector3f(0.02f, 0.0f, 0.0f)});
    QCOMPARE(polyline.instanceCount(), 0);
    QVERIFY(!polyline.hasData());

    // Well past the qint16 range that the previous network based
    // implementation keyed nodes by, to show the index type no longer caps the
    // path length.
    std::vector<Eigen::Vector3f> vecLong;
    vecLong.reserve(40000);
    for (int i = 0; i < 40000; ++i) {
        vecLong.push_back(Eigen::Vector3f(0.0f, 0.0f, 1.0e-6f * i));
    }
    polyline.setPoints(vecLong);
    QCOMPARE(polyline.instanceCount(), 39999);

    polyline.clear();
    QCOMPARE(polyline.instanceCount(), 0);
    QVERIFY(!polyline.hasData());
}

//=============================================================================================================

void TestVizBrainSceneIntegration::sourceEstimateSession_basics()
{
    // Results reach this thread through the event loop, as with qt::queued_dispatcher
    QObject receiver;
    SourceEstimateSession manager(queuedOn(receiver));
    QList<QList<QVariant>> loadedSpy;
    manager.setLoadedCallback(recordInto(loadedSpy));
    QList<QList<QVariant>> thresholdSpy;
    manager.setThresholdsUpdatedCallback(recordInto(thresholdSpy));
    QList<QList<QVariant>> timeSpy;
    manager.setTimePointChangedCallback(recordInto(timeSpy));

    // setColormap / setThresholds
    manager.setColormap("jet");
    manager.setColormap("hot");
    manager.setThresholds(0.0f, 0.5f, 1.0f);
    manager.setThresholds(0.1f, 0.5f, 0.9f);

    // State queries (no data loaded)
    QVERIFY(!manager.isLoading());
    QVERIFY(!manager.isLoaded());
    QCOMPARE(manager.numTimePoints(), 0);
    QCOMPARE(manager.currentTimePoint(), 0);
    QCOMPARE(manager.closestIndex(0.0f), -1);

    // No brain surface: loading is refused
    std::map<std::string, std::shared_ptr<BrainSurface>> surfaces;
    QVERIFY(!manager.load(QStringLiteral("a-lh.stc").toStdU16String(), {}, surfaces, "pial"));

    // Left STC: 2 sources on a 4-vertex "lh_pial" surface, 3 time points from -10 ms in 5 ms steps
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString lhPath = dir.filePath(QStringLiteral("test-lh.stc"));
    Eigen::MatrixXd data(2, 3);
    data << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0;
    Eigen::VectorXi vertices(2);
    vertices << 0, 3;
    {
        QVERIFY(mne::SourceEstimate(data, vertices, -0.01f, 0.005f).write(lhPath.toStdU16String()));
    }
    Eigen::MatrixX3f rr(4, 3);
    rr << 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.01f, 0.01f, 0.0f;
    Eigen::MatrixX3i tris(2, 3);
    tris << 0, 1, 2, 1, 3, 2;
    auto lh = std::make_shared<BrainSurface>();
    lh->createFromData(rr, tris, kGray);
    lh->setHemi(0);
    surfaces.insert_or_assign("lh_pial", lh);

    QVERIFY(manager.load(lhPath.toStdU16String(), {}, surfaces, "pial"));
    QVERIFY(manager.isLoading());
    QVERIFY(!manager.load(lhPath.toStdU16String(), {}, surfaces, "pial"));
    QTRY_COMPARE(loadedSpy.size(), 1);
    QVERIFY(!manager.isLoading());
    QVERIFY(manager.isLoaded());
    QCOMPARE(loadedSpy.at(0).at(0).toInt(), 3);
    QCOMPARE(thresholdSpy.size(), 1);
    QCOMPARE(thresholdSpy.at(0).at(2).toFloat(), 6.0f);
    QCOMPARE(manager.numTimePoints(), 3);
    QCOMPARE(manager.tmin(), -0.01f);
    QCOMPARE(manager.tstep(), 0.005f);
    QCOMPARE(manager.closestIndex(-0.0004f), 2);
    QCOMPARE(manager.closestIndex(-0.0071f), 1);
    QCOMPARE(manager.closestIndex(1.0f), 2);

    // Stepping to a time point colours the active surface type and reports the time
    const uint32_t before = lh->colorsRef()[3];
    SubView view;
    view.surfaceType = "pial";
    manager.setTimePoint(5, surfaces, view, {});
    QCOMPARE(manager.currentTimePoint(), 2);
    QCOMPARE(timeSpy.size(), 1);
    QVERIFY(std::fabs(timeSpy.at(0).at(1).toFloat() - 0.0f) < 1e-6f);
    QVERIFY(lh->colorsRef()[3] != before);

    // A finished load leaves the session safe to reload, cancel and destroy (the worker used to be
    // freed behind its back; this faults under DYLD_INSERT_LIBRARIES=libgmalloc / glibc heap checks)
    QVERIFY(manager.load(lhPath.toStdU16String(), {}, surfaces, "pial"));
    QTRY_COMPARE(loadedSpy.size(), 2);
    manager.cancelLoading();
    QVERIFY(!manager.isLoading());
    QVERIFY(manager.load(lhPath.toStdU16String(), {}, surfaces, "pial"));
    manager.cancelLoading();
    QVERIFY(!manager.isLoading());
}

//=============================================================================================================

void TestVizBrainSceneIntegration::sensorStreamSession_basics()
{
    QObject receiver;
    SensorStreamSession manager(queuedOn(receiver));

    // stopStreaming is safe to call even with no active stream
    manager.stopStreaming();

    // Without evoked data or a mapping nothing can be streamed
    SensorFieldMapper mapper;
    std::map<std::string, std::shared_ptr<BrainSurface>> surfaces;
    QVERIFY(!manager.startStreaming("EEG", mapper, surfaces));
    QVERIFY(!manager.isStreaming());

    // EEG of the sample data mapped onto a small scalp surface
    mapper.setEvoked(read_evoked((QCoreApplication::applicationDirPath() + QStringLiteral("/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif")).toStdU16String(), 0).value());
    Eigen::MatrixX3f rr(6, 3);
    rr << 0.09f, 0.0f, 0.04f, -0.09f, 0.0f, 0.04f, 0.0f, 0.09f, 0.04f, 0.0f, -0.09f, 0.04f, 0.0f, 0.0f, 0.13f, 0.05f, 0.05f, 0.1f;
    Eigen::MatrixX3i tris(4, 3);
    tris << 0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4;
    auto head = std::make_shared<BrainSurface>();
    head->createFromData(rr, tris, kGray);
    surfaces.insert_or_assign("bem_head", head);
    QVERIFY(mapper.buildMapping(surfaces, mne::Transform(), false));
    QVERIFY(!manager.startStreaming("ECoG", mapper, surfaces));

    // Streaming sends colours for every vertex of the mapped surface, addressed by its key
    std::string key;
    std::vector<uint32_t> colors;
    manager.setColorsAvailableCallback([&](const std::string& surfaceKey, const std::vector<uint32_t>& vertexColors) {
        key = surfaceKey;
        colors = vertexColors;
    });
    manager.setInterval(10);
    QVERIFY(manager.startStreaming("EEG", mapper, surfaces));
    QVERIFY(manager.isStreaming());
    QVERIFY(!manager.startStreaming("EEG", mapper, surfaces));
    QTRY_COMPARE(colors.size(), std::size_t(6));
    QCOMPARE(key, std::string("bem_head"));
    manager.stopStreaming();
    QVERIFY(!manager.isStreaming());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestVizBrainSceneIntegration)
#include "test_viz_brain_scene_integration.moc"
