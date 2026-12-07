//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_multimodal_scene.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for the multimodal scene state (SceneState with its listeners), PickResult and ElectrodeObject lead bodies.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/brain/scenestate.h>
#include <mne/viz/brain/pickresult.h>
#include <mne/viz/brain/electrodeobject.h>
#include <mne/channels/ieeg/ieeg_implantation.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdint>
#include <cstdio>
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

SceneLayer makeLayer(const std::string& id, SceneLayerKind kind = SceneLayerKind::Custom, int drawOrder = 0)
{
    SceneLayer l;
    l.id = id;
    l.displayName = id;
    l.kind = kind;
    l.drawOrder = drawOrder;
    return l;
}

/** Counts what a scene reports to one listener. */
struct Spy
{
    explicit Spy(SceneState& scene)
    : m_scene(scene)
    {
        SceneState::Listener listener;
        listener.layers_changed = [this]() {
            ++layers;
        };
        listener.time_sample_changed = [this](int sample) {
            samples.push_back(sample);
        };
        listener.time_cursor_changed = [this](double seconds) {
            cursors.push_back(seconds);
        };
        listener.overlay_thresholds_changed = [this](float, float, float) {
            ++thresholds;
        };
        listener.picked = [this](const PickResult& pick) {
            picks.push_back(pick);
        };
        m_id = scene.addListener(std::move(listener));
    }
    ~Spy()
    {
        m_scene.removeListener(m_id);
    }
    Spy(const Spy&) = delete;
    Spy& operator=(const Spy&) = delete;

    int layers = 0;
    std::vector<int> samples;
    std::vector<double> cursors;
    int thresholds = 0;
    std::vector<PickResult> picks;

private:
    SceneState& m_scene;
    int m_id = 0;
};

//=============================================================================================================
// PickResult
//=============================================================================================================

void testPickResultDefaults()
{
    PickResult r;
    CHECK(r.kind == PickKind::None);
    CHECK(r.objectId == std::int64_t(-1));
    CHECK(r.hemisphere == -1);
    CHECK(r.sliceOrientation == -1);
    CHECK(r.timeSample == -1);
    CHECK(std::isnan(r.value));
    CHECK(r.label.empty());
    CHECK(r.sourceId.empty());
    CHECK(r.extras.empty());
    CHECK(!is_hit(r));
    r.kind = PickKind::CorticalVertex;
    CHECK(is_hit(r));
}

//=============================================================================================================
// Registry
//=============================================================================================================

void testLayers()
{
    SceneState s;
    Spy spy(s);
    s.addLayer(makeLayer("cortex_lh", SceneLayerKind::BrainSurface));
    CHECK(spy.layers == 1);
    CHECK(s.layers().size() == 1);
    const SceneLayer* l = s.findLayer("cortex_lh");
    CHECK(l != nullptr && l->kind == SceneLayerKind::BrainSurface);
    CHECK(s.findLayer("missing") == nullptr);

    // A layer of the same id replaces the old one in place
    SceneLayer replacement = makeLayer("cortex_lh", SceneLayerKind::BrainSurface);
    replacement.displayName = "replaced";
    s.addLayer(replacement);
    CHECK(s.layers().size() == 1 && s.findLayer("cortex_lh")->displayName == "replaced");

    s.addLayer(makeLayer("b"));
    spy.layers = 0;
    CHECK(s.removeLayer("cortex_lh"));
    CHECK(spy.layers == 1 && s.layers().size() == 1 && s.layers().front().id == "b");
    CHECK(!s.removeLayer("nope"));

    // Clearing an empty scene reports nothing; empty ids are refused
    s.clear();
    CHECK(spy.layers == 2 && s.layers().empty());
    s.clear();
    CHECK(spy.layers == 2);
    s.addLayer(makeLayer(""));
    CHECK(spy.layers == 2 && s.layers().empty());
}

//=============================================================================================================
// Ordering, visibility and opacity
//=============================================================================================================

void testOrderVisibilityOpacity()
{
    SceneState s;
    // Inserted against the draw order
    s.addLayer(makeLayer("net", SceneLayerKind::Network));
    s.addLayer(makeLayer("seeg", SceneLayerKind::Electrode));
    s.addLayer(makeLayer("cortex", SceneLayerKind::BrainSurface));
    const auto layers = s.layers();
    CHECK(layers.size() == 3);
    CHECK(layers[0].kind == SceneLayerKind::BrainSurface && layers[1].kind == SceneLayerKind::Electrode && layers[2].kind == SceneLayerKind::Network);

    SceneState t;
    t.addLayer(makeLayer("seeg_b", SceneLayerKind::Electrode, 5));
    t.addLayer(makeLayer("seeg_a", SceneLayerKind::Electrode, 1));
    CHECK(t.layers().front().id == "seeg_a" && t.layers().back().id == "seeg_b");

    Spy spy(t);
    t.setLayerVisible("seeg_a", false);
    CHECK(spy.layers == 1 && !t.findLayer("seeg_a")->visible);
    t.setLayerVisible("seeg_b", true);
    CHECK(spy.layers == 1);
    t.setLayerOpacity("seeg_b", 2.5f);
    CHECK(t.findLayer("seeg_b")->opacity == 1.0f);
    t.setLayerOpacity("seeg_b", -0.5f);
    CHECK(t.findLayer("seeg_b")->opacity == 0.0f);
}

//=============================================================================================================
// Timeline, thresholds and picks reach every listener and the single callbacks
//=============================================================================================================

void testTimelineAndPicks()
{
    SceneState s;
    CHECK(s.currentTimeSample() == -1);
    Spy first(s);
    int single = 0;
    s.setTimeSampleChangedCallback([&single](int) { ++single; });
    {
        Spy second(s);
        s.setCurrentTimeSample(42);
        CHECK(first.samples.size() == 1 && first.samples.front() == 42);
        CHECK(second.samples.size() == 1 && single == 1);
    }
    s.setCurrentTimeSample(42);
    CHECK(first.samples.size() == 1);
    s.setCurrentTimeSample(-7);
    CHECK(s.currentTimeSample() == -1 && first.samples.back() == -1);

    s.setTimeCursor(0.25);
    s.setTimeCursor(0.25);
    CHECK(first.cursors.size() == 1 && s.timeCursor() == 0.25);
    s.setOverlayThresholds(1.0f, 2.0f, 3.0f);
    CHECK(first.thresholds == 1 && s.overlayFmax() == 3.0f);

    PickResult p;
    p.kind = PickKind::ElectrodeContact;
    p.objectId = 17;
    p.label = "LH3";
    p.world = Eigen::Vector3f(1.0f, 2.0f, 3.0f);
    p.sourceId = "seeg_LH";
    s.reportPick(p);
    CHECK(first.picks.size() == 1 && first.picks.front().label == "LH3");
    CHECK(s.lastPick().kind == PickKind::ElectrodeContact && s.lastPick().objectId == std::int64_t(17));
}

//=============================================================================================================
// Bounds
//=============================================================================================================

void testWorldBounds()
{
    SceneState s;
    Eigen::Vector3f mn;
    Eigen::Vector3f mx;
    s.worldBounds(mn, mx);
    CHECK(mn == Eigen::Vector3f::Constant(-1.0f) && mx == Eigen::Vector3f::Constant(1.0f));

    s.addLayer(makeLayer("a", SceneLayerKind::Custom));
    s.addLayer(makeLayer("b", SceneLayerKind::Custom));
    s.registerBoundsFn(SceneLayerKind::Custom, [](const SceneLayer& l, Eigen::Vector3f& lo, Eigen::Vector3f& hi) {
        lo = Eigen::Vector3f::Constant(l.id == "a" ? -1.0f : 2.0f);
        hi = Eigen::Vector3f::Constant(l.id == "a" ? 1.0f : 3.0f);
        return true;
    });
    s.worldBounds(mn, mx);
    CHECK(mn == Eigen::Vector3f::Constant(-1.0f) && mx == Eigen::Vector3f::Constant(3.0f));
}

//=============================================================================================================
// ElectrodeObject
//=============================================================================================================

void testStripLayoutSkipsCylinderGeometry()
{
    // A strip has no shaft: its two contacts are joined by one thin tie
    mne::IEEGContact c0;
    c0.name = "S1";
    mne::IEEGContact c1;
    c1.name = "S2";
    c1.position = Eigen::Vector3f(0.01f, 0.0f, 0.0f);

    ElectrodeObject obj;
    obj.setImplantation(mne::IEEGImplantation({c0, c1}));
    CHECK(obj.implantation().leads().front().type == mne::IEEGLeadType::Strip);
    CHECK(obj.bodyStreams().instanceCount == 1);
    CHECK(obj.contactStreams().instanceCount == 2);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    testPickResultDefaults();
    testLayers();
    testOrderVisibilityOpacity();
    testTimelineAndPicks();
    testWorldBounds();
    testStripLayoutSkipsCylinderGeometry();
    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All multimodal scene tests passed\n");
    return 0;
}
