//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_multimodal_scene.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for MultimodalScene, PickResult and ElectrodeObject lead bodies.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/3d/scene/multimodalscene.h>
#include <mne/viz/brain/pickresult.h>
#include <mne/viz/brain/electrodeobject.h>
#include <mne/channels/ieeg/ieeg_implantation.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QObject>
#include <QSignalSpy>
#include <QtTest>

using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
class TestMultimodalScene : public QObject
{
    Q_OBJECT

private slots:
    // PickResult
    void testPickResultDefaults();
    void testIsHitHelper();

    // MultimodalScene — registry
    void testAddAndFindLayer();
    void testAddReplacesByIdInPlace();
    void testRemoveLayer();
    void testRemoveUnknownLayerReturnsFalse();
    void testClearEmitsLayersChanged();
    void testRejectsEmptyId();

    // MultimodalScene — ordering
    void testLayersSortedByKindThenDrawOrder();
    void testDrawOrderTieBreaker();

    // MultimodalScene — visibility / opacity
    void testSetLayerVisibleEmitsChange();
    void testSetLayerOpacityClampedToUnit();
    void testNoSignalOnUnchangedFlag();

    // MultimodalScene — timeline
    void testCurrentTimeSampleDefaultsToMinusOne();
    void testSetCurrentTimeSampleEmitsAndClampsNegative();
    void testSetCurrentTimeSampleNoSignalOnSameValue();

    // MultimodalScene — picking
    void testReportPickStoresLastAndEmits();

    // MultimodalScene — bounds
    void testWorldBoundsFallsBackToUnitCubeWhenEmpty();
    void testWorldBoundsUnionWithRegisteredFn();

    // ElectrodeObject
    void testStripLayoutSkipsCylinderGeometry();
};

//=============================================================================================================
// PickResult
//=============================================================================================================

void TestMultimodalScene::testPickResultDefaults()
{
    PickResult r;
    QCOMPARE(r.kind, PickKind::None);
    QCOMPARE(r.objectId, std::int64_t(-1));
    QCOMPARE(r.hemisphere, -1);
    QCOMPARE(r.sliceOrientation, -1);
    QCOMPARE(r.timeSample, -1);
    QVERIFY(std::isnan(r.value));
    QVERIFY(r.label.empty());
    QVERIFY(r.sourceId.empty());
    QVERIFY(r.extras.empty());
}

void TestMultimodalScene::testIsHitHelper()
{
    PickResult r;
    QVERIFY(!is_hit(r));
    r.kind = PickKind::CorticalVertex;
    QVERIFY(is_hit(r));
}

//=============================================================================================================
// MultimodalScene — registry
//=============================================================================================================

namespace
{

SceneLayer makeLayer(const std::string& id,
                     SceneLayerKind kind = SceneLayerKind::Custom,
                     int drawOrder = 0)
{
    SceneLayer l;
    l.id = id;
    l.displayName = id;
    l.kind = kind;
    l.drawOrder = drawOrder;
    return l;
}

} // namespace

void TestMultimodalScene::testAddAndFindLayer()
{
    MultimodalScene s;
    QSignalSpy spy(&s, &MultimodalScene::layersChanged);

    s.addLayer(makeLayer("cortex_lh", SceneLayerKind::BrainSurface));

    QCOMPARE(spy.count(), 1);
    QCOMPARE(s.layers().size(), std::size_t(1));
    const SceneLayer* l = s.findLayer("cortex_lh");
    QVERIFY(l != nullptr);
    QCOMPARE(l->kind, SceneLayerKind::BrainSurface);
    QVERIFY(s.findLayer("missing") == nullptr);
}

void TestMultimodalScene::testAddReplacesByIdInPlace()
{
    MultimodalScene s;
    s.addLayer(makeLayer("seeg_LH", SceneLayerKind::Electrode));

    SceneLayer replacement = makeLayer("seeg_LH", SceneLayerKind::Electrode);
    replacement.displayName = "replaced";
    s.addLayer(replacement);

    QCOMPARE(s.layers().size(), std::size_t(1));
    QCOMPARE(s.findLayer("seeg_LH")->displayName, QString("replaced"));
}

void TestMultimodalScene::testRemoveLayer()
{
    MultimodalScene s;
    s.addLayer(makeLayer("a"));
    s.addLayer(makeLayer("b"));

    QSignalSpy spy(&s, &MultimodalScene::layersChanged);
    QVERIFY(s.removeLayer("a"));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(s.layers().size(), std::size_t(1));
    QCOMPARE(s.layers().front().id, std::string("b"));
}

void TestMultimodalScene::testRemoveUnknownLayerReturnsFalse()
{
    MultimodalScene s;
    QVERIFY(!s.removeLayer("nope"));
}

void TestMultimodalScene::testClearEmitsLayersChanged()
{
    MultimodalScene s;
    s.addLayer(makeLayer("a"));

    QSignalSpy spy(&s, &MultimodalScene::layersChanged);
    s.clear();
    QCOMPARE(spy.count(), 1);
    QVERIFY(s.layers().empty());

    // Clearing an already-empty scene is a no-op (no spurious signal).
    s.clear();
    QCOMPARE(spy.count(), 1);
}

void TestMultimodalScene::testRejectsEmptyId()
{
    MultimodalScene s;
    QSignalSpy spy(&s, &MultimodalScene::layersChanged);
    s.addLayer(makeLayer(""));
    QCOMPARE(spy.count(), 0);
    QVERIFY(s.layers().empty());
}

//=============================================================================================================
// Ordering
//=============================================================================================================

void TestMultimodalScene::testLayersSortedByKindThenDrawOrder()
{
    MultimodalScene s;
    // Insertion order intentionally reversed against expected draw order.
    s.addLayer(makeLayer("net", SceneLayerKind::Network));
    s.addLayer(makeLayer("seeg", SceneLayerKind::Electrode));
    s.addLayer(makeLayer("cortex", SceneLayerKind::BrainSurface));

    const auto layers = s.layers();
    QCOMPARE(layers.size(), std::size_t(3));
    QCOMPARE(layers[0].kind, SceneLayerKind::BrainSurface);
    QCOMPARE(layers[1].kind, SceneLayerKind::Electrode);
    QCOMPARE(layers[2].kind, SceneLayerKind::Network);
}

void TestMultimodalScene::testDrawOrderTieBreaker()
{
    MultimodalScene s;
    s.addLayer(makeLayer("seeg_b", SceneLayerKind::Electrode, /*drawOrder*/ 5));
    s.addLayer(makeLayer("seeg_a", SceneLayerKind::Electrode, /*drawOrder*/ 1));

    const auto layers = s.layers();
    QCOMPARE(layers.front().id, std::string("seeg_a"));
    QCOMPARE(layers.back().id, std::string("seeg_b"));
}

//=============================================================================================================
// Visibility / opacity
//=============================================================================================================

void TestMultimodalScene::testSetLayerVisibleEmitsChange()
{
    MultimodalScene s;
    s.addLayer(makeLayer("a"));

    QSignalSpy spy(&s, &MultimodalScene::layersChanged);
    s.setLayerVisible("a", false);
    QCOMPARE(spy.count(), 1);
    QVERIFY(!s.findLayer("a")->visible);
}

void TestMultimodalScene::testSetLayerOpacityClampedToUnit()
{
    MultimodalScene s;
    s.addLayer(makeLayer("a"));

    s.setLayerOpacity("a", 2.5f);
    QCOMPARE(s.findLayer("a")->opacity, 1.0f);

    s.setLayerOpacity("a", -0.5f);
    QCOMPARE(s.findLayer("a")->opacity, 0.0f);
}

void TestMultimodalScene::testNoSignalOnUnchangedFlag()
{
    MultimodalScene s;
    s.addLayer(makeLayer("a"));
    QSignalSpy spy(&s, &MultimodalScene::layersChanged);
    s.setLayerVisible("a", true); // already true
    QCOMPARE(spy.count(), 0);
}

//=============================================================================================================
// Timeline
//=============================================================================================================

void TestMultimodalScene::testCurrentTimeSampleDefaultsToMinusOne()
{
    MultimodalScene s;
    QCOMPARE(s.currentTimeSample(), -1);
}

void TestMultimodalScene::testSetCurrentTimeSampleEmitsAndClampsNegative()
{
    MultimodalScene s;
    QSignalSpy spy(&s, &MultimodalScene::timeSampleChanged);
    s.setCurrentTimeSample(42);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.takeFirst().at(0).toInt(), 42);

    s.setCurrentTimeSample(-7);
    QCOMPARE(s.currentTimeSample(), -1);
}

void TestMultimodalScene::testSetCurrentTimeSampleNoSignalOnSameValue()
{
    MultimodalScene s;
    s.setCurrentTimeSample(10);
    QSignalSpy spy(&s, &MultimodalScene::timeSampleChanged);
    s.setCurrentTimeSample(10);
    QCOMPARE(spy.count(), 0);
}

//=============================================================================================================
// Picking
//=============================================================================================================

void TestMultimodalScene::testReportPickStoresLastAndEmits()
{
    MultimodalScene s;
    QSignalSpy spy(&s, &MultimodalScene::picked);

    PickResult p;
    p.kind = PickKind::ElectrodeContact;
    p.objectId = 17;
    p.label = "LH3";
    p.world = Eigen::Vector3f(1.0f, 2.0f, 3.0f);
    p.sourceId = "seeg_LH";

    s.reportPick(p);

    QCOMPARE(spy.count(), 1);
    QCOMPARE(s.lastPick().kind, PickKind::ElectrodeContact);
    QCOMPARE(s.lastPick().label, std::string("LH3"));
    QCOMPARE(s.lastPick().objectId, std::int64_t(17));
}

//=============================================================================================================
// Bounds
//=============================================================================================================

void TestMultimodalScene::testWorldBoundsFallsBackToUnitCubeWhenEmpty()
{
    MultimodalScene s;
    Eigen::Vector3f mn;
    Eigen::Vector3f mx;
    s.worldBounds(mn, mx);
    QVERIFY(mn == Eigen::Vector3f::Constant(-1.0f));
    QVERIFY(mx == Eigen::Vector3f::Constant(1.0f));
}

void TestMultimodalScene::testWorldBoundsUnionWithRegisteredFn()
{
    MultimodalScene s;
    s.addLayer(makeLayer("a", SceneLayerKind::Custom));
    s.addLayer(makeLayer("b", SceneLayerKind::Custom));

    // Each Custom layer reports a fixed AABB via the extras map.
    s.registerBoundsFn(SceneLayerKind::Custom,
                       [](const SceneLayer& l, Eigen::Vector3f& mn, Eigen::Vector3f& mx) {
                           if (l.id == "a") {
                               mn = Eigen::Vector3f::Constant(-1.0f);
                               mx = Eigen::Vector3f::Constant(1.0f);
                               return true;
                           }
                           mn = Eigen::Vector3f::Constant(2.0f);
                           mx = Eigen::Vector3f::Constant(3.0f);
                           return true;
                       });

    Eigen::Vector3f mn;
    Eigen::Vector3f mx;
    s.worldBounds(mn, mx);
    QVERIFY(mn == Eigen::Vector3f::Constant(-1.0f));
    QVERIFY(mx == Eigen::Vector3f::Constant(3.0f));
}

//=============================================================================================================
// ElectrodeObject
//=============================================================================================================

void TestMultimodalScene::testStripLayoutSkipsCylinderGeometry()
{
    // A strip has no shaft: its two contacts are joined by one thin tie
    mne::IEEGContact c0;
    c0.name = "S1";
    mne::IEEGContact c1;
    c1.name = "S2";
    c1.position = Eigen::Vector3f(0.01f, 0.0f, 0.0f);

    ElectrodeObject obj;
    obj.setImplantation(mne::IEEGImplantation({c0, c1}));

    QCOMPARE(obj.implantation().leads().front().type, mne::IEEGLeadType::Strip);
    QCOMPARE(obj.bodyStreams().instanceCount, 1);
    QCOMPARE(obj.contactStreams().instanceCount, 2);
}

QTEST_GUILESS_MAIN(TestMultimodalScene)
#include "test_multimodal_scene.moc"
