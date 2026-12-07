//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *

 * @file     test_mne_inspect_multimodal.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 *
 * @brief    Headless integration tests for MNE Inspect's multimodal scene wiring
 *           wiring: ElectrodesPlugin + MriSlicesPlugin + PickReadoutModel
 *           composed on top of a single mne::viz::SceneState, and the MRI voxel
 *           picks of the brain scene view (mne::viz::BrainSceneView) driving them.
 *
 *           These tests exercise model state, not widget pixels — the
 *           MainWindow itself is intentionally not constructed so the
 *           tests can run on headless CI.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "pickreadoutmodel.h"
#include "fixtures/inspect_demo_fixtures.h"

#include <electrodes.h>
#include <mri_slices.h>

#include <mne/viz/brain/brain_scene_view.h>
#include <mne/viz/brain/electrodeobject.h>
#include <mne/viz/brain/mri_slice_object.h>
#include <mne/viz/brain/pickresult.h>
#include <mne/viz/brain/scenestate.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/mri/mri_types.h>
#include <mne/mri/mri_volume.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QObject>
#include <QSignalSpy>
#include <QTest>
#include <QVector3D>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <vector>

using namespace mne::viz;
using namespace ELECTRODESPLUGIN;
using namespace MRISLICESPLUGIN;
using namespace MNEINSPECT;

//=============================================================================================================

class TestMneInspectMultimodal : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void twoPluginsShareSceneAndToggleIndependently();
    void timeCursorPropagatesToSubscribers();
    void overlayThresholdsRoundTrip();
    void overlayThresholdsClampMonotone();
    void pickContactDrivesReadoutAndJumpsMri();
    void pickMriVoxelHighlightsNearestContact();
    void pickCorticalVertexFormatsReadout();
    void voxelPickInTheViewMovesCrosshair();

private:
    static mne::IEEGImplantation sampleImplantation();
};

//=============================================================================================================

void TestMneInspectMultimodal::initTestCase()
{
    // No-op.
}

//=============================================================================================================

mne::IEEGImplantation TestMneInspectMultimodal::sampleImplantation()
{
    // Delegate to the shared demo fixture so test scenes and doc-shot
    // renders stay byte-identical.
    return MNEINSPECT::demoOneDepthStrip();
}

//=============================================================================================================

void TestMneInspectMultimodal::twoPluginsShareSceneAndToggleIndependently()
{
    SceneState scene;
    ElectrodesPlugin electrodes;
    MriSlicesPlugin mri;

    electrodes.setImplantation(sampleImplantation());
    electrodes.attachScene(&scene);
    mri.attachScene(&scene);

    // Electrodes layer registered. (MRI plugin has no volume loaded so it
    // does not register slice layers — that path is tested in
    // test_mri_slices_plugin and is not the focus here.)
    const SceneLayer* eLayer = scene.findLayer(electrodes.sceneLayerId().toStdString());
    QVERIFY(eLayer != nullptr);
    QVERIFY(eLayer->visible);

    // Synthesise a third layer of MRISlice kind so we can verify per-kind
    // toggling without an MGH file.
    SceneLayer fake;
    fake.id = "mri_axial";
    fake.displayName = "MRI Axial";
    fake.kind = SceneLayerKind::MRISlice;
    fake.payload = std::shared_ptr<void>(reinterpret_cast<void*>(0x1), [](void*) {});
    scene.addLayer(fake);
    QVERIFY(scene.findLayer(fake.id) != nullptr);

    int layersChanged = 0;
    SceneState::Listener layersListener;
    layersListener.layers_changed = [&layersChanged]() {
        ++layersChanged;
    };
    scene.addListener(std::move(layersListener));

    // Toggle electrodes off; MRI layer remains visible.
    scene.setLayerVisible(electrodes.sceneLayerId().toStdString(), false);
    QCOMPARE(scene.findLayer(electrodes.sceneLayerId().toStdString())->visible, false);
    QCOMPARE(scene.findLayer(fake.id)->visible, true);
    QVERIFY(layersChanged >= 1);

    // Toggle MRI off; electrodes still hidden.
    scene.setLayerVisible(fake.id, false);
    QCOMPARE(scene.findLayer(electrodes.sceneLayerId().toStdString())->visible, false);
    QCOMPARE(scene.findLayer(fake.id)->visible, false);

    // Bring both back.
    scene.setLayerVisible(electrodes.sceneLayerId().toStdString(), true);
    scene.setLayerVisible(fake.id, true);
    QCOMPARE(scene.findLayer(electrodes.sceneLayerId().toStdString())->visible, true);
    QCOMPARE(scene.findLayer(fake.id)->visible, true);
}

//=============================================================================================================

void TestMneInspectMultimodal::timeCursorPropagatesToSubscribers()
{
    SceneState scene;

    std::vector<double> cursors;
    SceneState::Listener listener;
    listener.time_cursor_changed = [&cursors](double seconds) {
        cursors.push_back(seconds);
    };
    scene.addListener(std::move(listener));
    QCOMPARE(scene.timeCursor(), 0.0);

    scene.setTimeCursor(0.250);
    QCOMPARE(scene.timeCursor(), 0.250);
    QCOMPARE(cursors.size(), std::size_t(1));
    QCOMPARE(cursors.front(), 0.250);

    // Setting the same value must not re-emit.
    scene.setTimeCursor(0.250);
    QCOMPARE(cursors.size(), std::size_t(1));

    scene.setTimeCursor(-0.100);
    QCOMPARE(scene.timeCursor(), -0.100);
    QCOMPARE(cursors.size(), std::size_t(2));
}

//=============================================================================================================

void TestMneInspectMultimodal::overlayThresholdsRoundTrip()
{
    SceneState scene;
    std::vector<std::array<float, 3>> thresholds;
    SceneState::Listener listener;
    listener.overlay_thresholds_changed = [&thresholds](float fmin, float fmid, float fmax) {
        thresholds.push_back({fmin, fmid, fmax});
    };
    scene.addListener(std::move(listener));

    scene.setOverlayThresholds(0.1f, 0.5f, 0.9f);
    QCOMPARE(scene.overlayFmin(), 0.1f);
    QCOMPARE(scene.overlayFmid(), 0.5f);
    QCOMPARE(scene.overlayFmax(), 0.9f);
    QCOMPARE(thresholds.size(), std::size_t(1));
    QCOMPARE(thresholds.front()[0], 0.1f);
    QCOMPARE(thresholds.front()[1], 0.5f);
    QCOMPARE(thresholds.front()[2], 0.9f);

    // Identical values should not re-emit.
    scene.setOverlayThresholds(0.1f, 0.5f, 0.9f);
    QCOMPARE(thresholds.size(), std::size_t(1));
}

//=============================================================================================================

void TestMneInspectMultimodal::overlayThresholdsClampMonotone()
{
    SceneState scene;
    scene.setOverlayThresholds(0.5f, 0.2f, 0.1f);
    // Clamped to fmin <= fmid <= fmax.
    QCOMPARE(scene.overlayFmin(), 0.5f);
    QCOMPARE(scene.overlayFmid(), 0.5f);
    QCOMPARE(scene.overlayFmax(), 0.5f);
}

//=============================================================================================================

void TestMneInspectMultimodal::pickContactDrivesReadoutAndJumpsMri()
{
    SceneState scene;
    ElectrodesPlugin electrodes;
    MriSlicesPlugin mri;
    electrodes.setImplantation(sampleImplantation());
    electrodes.attachScene(&scene);
    mri.attachScene(&scene);

    PickReadoutModel model;
    model.attachScene(&scene);
    model.setElectrodesPlugin(&electrodes);
    model.setMriSlicesPlugin(&mri);

    QSignalSpy readoutSpy(&model, &PickReadoutModel::readoutChanged);
    QSignalSpy crossSpy(&mri, &MriSlicesPlugin::crosshairChanged);

    PickResult pick;
    pick.kind = PickKind::ElectrodeContact;
    pick.label = "LA2";
    pick.world = Eigen::Vector3f(0.0f, 0.0f, 0.02f);
    pick.sourceId = electrodes.sceneLayerId().toStdString();
    pick.value = 12.5f;
    scene.reportPick(pick);

    QCOMPARE(readoutSpy.count(), 1);
    QVERIFY(model.labelRow().contains(QStringLiteral("LA2")));
    QVERIFY(model.worldRow().contains(QStringLiteral("0.0200")));
    QVERIFY(model.valueRow().contains(QStringLiteral("12.5000")));

    // The cross-modality jump moves the MRI crosshair even if no volume
    // is loaded — crosshairChanged still fires because the value changed.
    QCOMPARE(crossSpy.count(), 1);
    const auto crossArgs = crossSpy.first().first().value<QVector3D>();
    QCOMPARE(crossArgs, QVector3D(0.0f, 0.0f, 0.02f));
}

//=============================================================================================================

void TestMneInspectMultimodal::pickMriVoxelHighlightsNearestContact()
{
    SceneState scene;
    ElectrodesPlugin electrodes;
    MriSlicesPlugin mri;
    electrodes.setImplantation(sampleImplantation());
    electrodes.attachScene(&scene);
    mri.attachScene(&scene);

    PickReadoutModel model;
    model.attachScene(&scene);
    model.setElectrodesPlugin(&electrodes);
    model.setMriSlicesPlugin(&mri);

    QSignalSpy contactSpy(&electrodes, &ElectrodesPlugin::contactPicked);
    QSignalSpy readoutSpy(&model, &PickReadoutModel::readoutChanged);

    PickResult pick;
    pick.kind = PickKind::MriVoxel;
    pick.world = Eigen::Vector3f(0.0f, 0.0f, 0.011f); // closest to LA1 (z=0.01)
    pick.voxel = Eigen::Vector3f(10.0f, 20.0f, 30.0f);
    pick.sliceOrientation = 0;
    pick.sourceId = "mri_axial";
    scene.reportPick(pick);

    QCOMPARE(readoutSpy.count(), 1);
    QVERIFY(model.voxelRow().contains(QStringLiteral("ori=0")));

    // electrodes plugin should report contactPicked AT LEAST once with
    // the nearest contact name ("LA1").
    QVERIFY(contactSpy.count() >= 1);
    QString lastName;
    for (const auto& args : contactSpy) {
        lastName = args.first().toString();
    }
    QCOMPARE(lastName, QStringLiteral("LA1"));
    QCOMPARE(electrodes.selectedContact(), QStringLiteral("LA1"));
}

//=============================================================================================================

void TestMneInspectMultimodal::pickCorticalVertexFormatsReadout()
{
    SceneState scene;
    MriSlicesPlugin mri;
    mri.attachScene(&scene);

    PickReadoutModel model;
    model.attachScene(&scene);
    model.setMriSlicesPlugin(&mri);

    QSignalSpy readoutSpy(&model, &PickReadoutModel::readoutChanged);
    QSignalSpy crossSpy(&mri, &MriSlicesPlugin::crosshairChanged);

    PickResult pick;
    pick.kind = PickKind::CorticalVertex;
    pick.world = Eigen::Vector3f(-0.030f, 0.012f, 0.045f);
    pick.hemisphere = 0;
    pick.objectId = 12345;
    pick.value = -1.75f;
    pick.sourceId = "cortex_lh";
    scene.reportPick(pick);

    QCOMPARE(readoutSpy.count(), 1);
    QVERIFY(model.labelRow().contains(QStringLiteral("LH")));
    QVERIFY(model.labelRow().contains(QStringLiteral("12345")));
    QVERIFY(model.voxelRow().contains(QStringLiteral("cortex_lh")));
    QVERIFY(model.valueRow().contains(QStringLiteral("-1.7500")));

    // Surface picks also jump the MRI crosshair.
    QCOMPARE(crossSpy.count(), 1);
}

//=============================================================================================================

void TestMneInspectMultimodal::voxelPickInTheViewMovesCrosshair()
{
    // A 16^3 volume of 10 mm voxels around the origin
    auto volume = std::make_unique<mne::MRIVolume>();
    volume->version = mne::MRI_MGH_VERSION;
    volume->width = 16;
    volume->height = 16;
    volume->depth = 16;
    volume->nframes = 1;
    volume->xsize = 10.0f;
    volume->ysize = 10.0f;
    volume->zsize = 10.0f;
    volume->slices.resize(16);
    for (mne::MRISlice& slice : volume->slices) {
        slice.width = 16;
        slice.height = 16;
        slice.pixelFormat = FIFFV_MRI_PIXEL_BYTE;
        slice.pixels.assign(256, 128);
    }

    SceneState scene;
    MriSlicesPlugin mri;
    mri.attachScene(&scene);
    QVERIFY(mri.setVolume(std::move(volume)));
    QVERIFY(mri.axialSlice() && mri.coronalSlice() && mri.sagittalSlice());

    // The view shows the plugin's slices and reports its clicks to the scene, as MNE Inspect's window does
    BrainSceneView view;
    view.setSlice(0, mri.axialSlice());
    view.setSlice(1, mri.coronalSlice());
    view.setSlice(2, mri.sagittalSlice());
    view.callbacks().picked = [&scene](const PickResult& pick) {
        if (is_hit(pick)) {
            scene.reportPick(pick);
        }
    };
    RenderSurfaceSize size;
    size.width = size.pixel_width = 300;
    size.height = size.pixel_height = 200;
    view.resize(size);

    // A click beside the centre hits a slice away from the crosshair at the origin
    QSignalSpy crossSpy(&mri, &MriSlicesPlugin::crosshairChanged);
    PointerEvent press;
    press.type = PointerEvent::Type::Press;
    press.x = 170.0;
    press.y = 110.0;
    press.button = MouseButton::Left;
    press.buttons = MouseButtons::Left;
    PointerEvent release = press;
    release.type = PointerEvent::Type::Release;
    release.buttons = MouseButtons::None;
    view.handle_pointer(press);
    view.handle_pointer(release);

    QCOMPARE(view.lastPick().kind, PickKind::MriVoxel);
    QCOMPARE(scene.lastPick().kind, PickKind::MriVoxel);
    QCOMPARE(crossSpy.count(), 1);
    QVERIFY(mri.crosshair().norm() > 1e-4f);
    QVERIFY((mri.crosshair() - view.lastPick().world).norm() < 1e-5f);
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneInspectMultimodal)
#include "test_mne_inspect_multimodal.moc"
