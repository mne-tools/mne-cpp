//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_qt_viewstate.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Tests for mne_viz_qt ViewState components — ViewVisibilityProfile,
 *           SubView, rendertypes packABGR helper, surfacekeys constants,
 *           and enum/string conversion utilities.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/brain/viewstate.h>
#include <mne/viz/brain/rendertypes.h>
#include <mne/viz/host/settings_store.h>
#include <mne/viz/backends/qt/qtsettingsstore.h>
#include <mne/viz/brain/surfacekeys.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QObject>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
/**
 * @brief Tests for ViewVisibilityProfile, SubView, rendertypes, and surfacekeys.
 */
class TestVizQtViewstate : public QObject
{
    Q_OBJECT

private slots:
    // ── packABGR helper ───────────────────────────────────────────────
    void testPackABGR_basicColors();
    void testPackABGR_alphaDefault();
    void testPackABGR_customAlpha();

    // ── ViewVisibilityProfile ─────────────────────────────────────────
    void testVisibilityDefaults();
    void testSetObjectVisibleByName();
    void testIsObjectVisibleByName();
    void testVisibilityLoadSave();
    void testSubViewLoadSave();
    void testSettingsStoreConversions();
    void testQtSettingsStoreChildKeys();

    // ── SubView ───────────────────────────────────────────────────────
    void testSubViewDefaults();
    void testIsBrainSurfaceKey();
    void testMatchesSurfaceType();
    void testShouldRenderSurface();
    void testDefaultForIndex();

    // ── Enum/string conversion ────────────────────────────────────────
    void testShaderModeFromName();
    void testShaderModeName();
    void testVisualizationModeFromName();
    void testVisualizationModeName();

    // ── multiViewPresetName ───────────────────────────────────────────
    void testMultiViewPresetNames();
    void testMultiViewPresetIsPerspective();

    // ── surfacekeys constants ─────────────────────────────────────────
    void testSurfaceKeyConstants();
    void testSensorTypeToObjectKey();

    // ── mneAnalyzeColor ───────────────────────────────────────────────
    void testMneAnalyzeColorRange();
};

//=============================================================================================================
// packABGR tests
//=============================================================================================================

void TestVizQtViewstate::testPackABGR_basicColors()
{
    // Pure red: R=255, G=0, B=0
    uint32_t red = packABGR(255, 0, 0);
    QCOMPARE(red & 0xFF, (uint32_t)255);         // R in low byte
    QCOMPARE((red >> 8) & 0xFF, (uint32_t)0);    // G
    QCOMPARE((red >> 16) & 0xFF, (uint32_t)0);   // B
    QCOMPARE((red >> 24) & 0xFF, (uint32_t)255); // A default

    // Pure green
    uint32_t green = packABGR(0, 255, 0);
    QCOMPARE(green & 0xFF, (uint32_t)0);
    QCOMPARE((green >> 8) & 0xFF, (uint32_t)255);

    // Pure blue
    uint32_t blue = packABGR(0, 0, 255);
    QCOMPARE((blue >> 16) & 0xFF, (uint32_t)255);
}

//=============================================================================================================

void TestVizQtViewstate::testPackABGR_alphaDefault()
{
    uint32_t c = packABGR(128, 64, 32);
    QCOMPARE((c >> 24) & 0xFF, (uint32_t)0xFF); // Default alpha = 255
}

//=============================================================================================================

void TestVizQtViewstate::testPackABGR_customAlpha()
{
    uint32_t c = packABGR(10, 20, 30, 128);
    QCOMPARE(c & 0xFF, (uint32_t)10);
    QCOMPARE((c >> 8) & 0xFF, (uint32_t)20);
    QCOMPARE((c >> 16) & 0xFF, (uint32_t)30);
    QCOMPARE((c >> 24) & 0xFF, (uint32_t)128);
}

//=============================================================================================================
// ViewVisibilityProfile tests
//=============================================================================================================

void TestVizQtViewstate::testVisibilityDefaults()
{
    ViewVisibilityProfile vp;
    // Brain hemispheres and BEM surfaces on by default
    QVERIFY(vp.lh);
    QVERIFY(vp.rh);
    QVERIFY(vp.bemHead);
    QVERIFY(vp.bemOuterSkull);
    QVERIFY(vp.bemInnerSkull);
    // Sensors off by default
    QVERIFY(!vp.sensMeg);
    QVERIFY(!vp.sensEeg);
    QVERIFY(!vp.dig);
    QVERIFY(!vp.sourceSpace);
    QVERIFY(!vp.network);
    // Dipoles on
    QVERIFY(vp.dipoles);
}

//=============================================================================================================

void TestVizQtViewstate::testSetObjectVisibleByName()
{
    ViewVisibilityProfile vp;

    // Toggle sensors on
    vp.setObjectVisible("sens_meg", true);
    QVERIFY(vp.sensMeg);

    // Toggle off
    vp.setObjectVisible("sens_meg", false);
    QVERIFY(!vp.sensMeg);

    // Toggle lh off
    vp.setObjectVisible("lh", false);
    QVERIFY(!vp.lh);
}

//=============================================================================================================

void TestVizQtViewstate::testIsObjectVisibleByName()
{
    ViewVisibilityProfile vp;

    QCOMPARE(vp.isObjectVisible("lh"), true);
    QCOMPARE(vp.isObjectVisible("rh"), true);
    QCOMPARE(vp.isObjectVisible("sens_meg"), false);
    QCOMPARE(vp.isObjectVisible("dig"), false);
    QCOMPARE(vp.isObjectVisible("dipoles"), true);

    vp.sensEeg = true;
    QCOMPARE(vp.isObjectVisible("sens_eeg"), true);
}

//=============================================================================================================

void TestVizQtViewstate::testVisibilityLoadSave()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    QString settingsPath = tmpDir.path() + "/test_vis.ini";
    QString prefix = "testVis_";

    // Save
    {
        QSettings settings(settingsPath, QSettings::IniFormat);
        QtSettingsStore store(settings);
        ViewVisibilityProfile vp;
        vp.lh = false;
        vp.sensMeg = true;
        vp.network = true;
        vp.save(store, prefix.toStdString());
    }

    // Load
    {
        QSettings settings(settingsPath, QSettings::IniFormat);
        const QtSettingsStore store(settings);
        ViewVisibilityProfile vp;
        vp.load(store, prefix.toStdString());
        QCOMPARE(vp.lh, false);
        QCOMPARE(vp.sensMeg, true);
        QCOMPARE(vp.network, true);
        // rh should have been saved as default (true)
        QCOMPARE(vp.rh, true);
    }
}

//=============================================================================================================

void TestVizQtViewstate::testSubViewLoadSave()
{
    // An INI file hands every value back as text; the store converts it to the field's type
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString settingsPath = tmpDir.path() + "/test_subview.ini";
    {
        QSettings settings(settingsPath, QSettings::IniFormat);
        QtSettingsStore store(settings);
        SubView sv;
        sv.surfaceType = "inflated";
        sv.brainShader = ShaderMode::Holographic;
        sv.zoom = 1.5f;
        sv.preset = 3;
        sv.visibility.dipoles = false;
        sv.save(store, "multi2_");
    }
    QSettings settings(settingsPath, QSettings::IniFormat);
    const QtSettingsStore store(settings);
    SubView sv;
    sv.load(store, "multi2_");
    QCOMPARE(sv.surfaceType, std::string("inflated"));
    QCOMPARE(sv.brainShader, ShaderMode::Holographic);
    QCOMPARE(sv.zoom, 1.5f);
    QCOMPARE(sv.preset, 3);
    QVERIFY(!sv.visibility.dipoles);
    QVERIFY(sv.rotation.isApprox(Eigen::Quaternionf::Identity()));
}

//=============================================================================================================

void TestVizQtViewstate::testSettingsStoreConversions()
{
    MemorySettingsStore store;
    store.set_value("flag", std::string("true"));
    store.set_value("off", std::string("0"));
    store.set_value("count", 2.6);
    store.set_value("text", 7);
    store.set_value("junk", std::string("abc"));

    QVERIFY(store.read_bool("flag", false));
    QVERIFY(!store.read_bool("off", true));
    QCOMPARE(store.read_int("count", 0), 3);
    QCOMPARE(store.read_string("text", ""), std::string("7"));
    QCOMPARE(store.read_double("junk", -1.0), -1.0);
    QVERIFY(store.read_bool("missing", true));
    QVERIFY(!store.contains("missing"));
}

//=============================================================================================================

void TestVizQtViewstate::testQtSettingsStoreChildKeys()
{
    // QSettings lists the keys of a group, e.g. the averages whose colours a panel stored
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    QSettings settings(tmpDir.path() + "/test_child_keys.ini", QSettings::IniFormat);
    QtSettingsStore store(settings);
    store.set_value("app/colors/vis", std::string("#0000ff"));
    store.set_value("app/colors/aud", std::string("#ff0000"));
    store.set_value("app/colors/nested/deep", 1);
    store.set_value("app/other", true);
    QCOMPARE(store.child_keys("app/colors"), (std::vector<std::string>{"aud", "vis"}));
    QVERIFY(store.child_keys("app/none").empty());
    QVERIFY(settings.group().isEmpty());
}

//=============================================================================================================
// SubView tests
//=============================================================================================================

void TestVizQtViewstate::testSubViewDefaults()
{
    SubView sv;
    QCOMPARE(sv.surfaceType, QString("pial"));
    QCOMPARE(sv.brainShader, ShaderMode::Standard);
    QCOMPARE(sv.overlayMode, ModeSurface);
    QCOMPARE(sv.zoom, 0.0f);
    QCOMPARE(sv.preset, 1);
    QVERIFY(sv.enabled);
}

//=============================================================================================================

void TestVizQtViewstate::testIsBrainSurfaceKey()
{
    // Brain surface keys start with lh_ or rh_
    QVERIFY(SubView::isBrainSurfaceKey("lh_pial"));
    QVERIFY(SubView::isBrainSurfaceKey("rh_inflated"));
    QVERIFY(SubView::isBrainSurfaceKey("lh_white"));

    // Non-brain keys
    QVERIFY(!SubView::isBrainSurfaceKey("bem_head"));
    QVERIFY(!SubView::isBrainSurfaceKey("sens_meg_grad_0"));
    QVERIFY(!SubView::isBrainSurfaceKey("dig_cardinal"));
    QVERIFY(!SubView::isBrainSurfaceKey(""));
}

//=============================================================================================================

void TestVizQtViewstate::testMatchesSurfaceType()
{
    SubView sv;
    sv.surfaceType = "pial";

    QVERIFY(sv.matchesSurfaceType("lh_pial"));
    QVERIFY(sv.matchesSurfaceType("rh_pial"));
    QVERIFY(!sv.matchesSurfaceType("lh_inflated"));
    QVERIFY(!sv.matchesSurfaceType("lh_white"));

    sv.surfaceType = "inflated";
    QVERIFY(sv.matchesSurfaceType("lh_inflated"));
    QVERIFY(!sv.matchesSurfaceType("lh_pial"));
}

//=============================================================================================================

void TestVizQtViewstate::testShouldRenderSurface()
{
    SubView sv;
    sv.surfaceType = "pial";
    sv.visibility.lh = true;
    sv.visibility.rh = false;

    // LH pial should render (lh visible)
    QVERIFY(sv.shouldRenderSurface("lh_pial"));
    // RH pial should not render (rh not visible)
    QVERIFY(!sv.shouldRenderSurface("rh_pial"));
    // LH inflated still renders because shouldRenderSurface checks visibility, not surface type
    QVERIFY(sv.shouldRenderSurface("lh_inflated"));
    // BEM head should render by default
    QVERIFY(sv.shouldRenderSurface("bem_head"));
    // Sensors are not visible by default
    QVERIFY(!sv.shouldRenderSurface("sens_meg_grad_0"));
}

//=============================================================================================================

void TestVizQtViewstate::testDefaultForIndex()
{
    // defaultForIndex should return valid SubView for each index
    for (int i = 0; i < 7; ++i) {
        SubView sv = SubView::defaultForIndex(i);
        QVERIFY(!sv.surfaceType.empty());
        QVERIFY(sv.enabled);
    }

    // Different indices should have different presets
    SubView sv0 = SubView::defaultForIndex(0);
    SubView sv1 = SubView::defaultForIndex(1);
    QVERIFY(sv0.preset != sv1.preset || sv0.brainShader != sv1.brainShader);
}

//=============================================================================================================
// Enum/string conversion
//=============================================================================================================

void TestVizQtViewstate::testShaderModeFromName()
{
    QCOMPARE(shaderModeFromName("Standard"), ShaderMode::Standard);
    QCOMPARE(shaderModeFromName("Holographic"), ShaderMode::Holographic);
    QCOMPARE(shaderModeFromName("Anatomical"), ShaderMode::Anatomical);
    QCOMPARE(shaderModeFromName("XRay"), ShaderMode::XRay);
}

//=============================================================================================================

void TestVizQtViewstate::testShaderModeName()
{
    QCOMPARE(shaderModeName(ShaderMode::Standard), QString("Standard"));
    QCOMPARE(shaderModeName(ShaderMode::Holographic), QString("Holographic"));
    QCOMPARE(shaderModeName(ShaderMode::Anatomical), QString("Anatomical"));
}

//=============================================================================================================

void TestVizQtViewstate::testVisualizationModeFromName()
{
    QCOMPARE(visualizationModeFromName("Surface"), ModeSurface);
    QCOMPARE(visualizationModeFromName("Annotation"), ModeAnnotation);
    QCOMPARE(visualizationModeFromName("Scientific"), ModeScientific);
    QCOMPARE(visualizationModeFromName("Source Estimate"), ModeSourceEstimate);
}

//=============================================================================================================

void TestVizQtViewstate::testVisualizationModeName()
{
    QCOMPARE(visualizationModeName(ModeSurface), QString("Surface"));
    QCOMPARE(visualizationModeName(ModeAnnotation), QString("Annotation"));
}

//=============================================================================================================
// multiViewPresetName
//=============================================================================================================

void TestVizQtViewstate::testMultiViewPresetNames()
{
    // All 7 presets (0..6) should have non-empty names
    for (int i = 0; i <= 6; ++i) {
        QVERIFY2(!multiViewPresetName(i).empty(), qPrintable(QString("Empty name for preset %1").arg(i)));
    }

    // Preset 1 should be "Perspective"
    QCOMPARE(multiViewPresetName(1), QString("Perspective"));
}

//=============================================================================================================

void TestVizQtViewstate::testMultiViewPresetIsPerspective()
{
    // Preset 1 (Perspective) should be perspective
    QVERIFY(multiViewPresetIsPerspective(1));
    // Preset 0 (Top) should not be perspective
    QVERIFY(!multiViewPresetIsPerspective(0));
}

//=============================================================================================================
// surfacekeys
//=============================================================================================================

void TestVizQtViewstate::testSurfaceKeyConstants()
{
    // Verify key string constants are non-empty and match expected prefixes
    QCOMPARE(mne::viz::surface_keys::kLhPrefix, std::string_view("lh_"));
    QCOMPARE(mne::viz::surface_keys::kRhPrefix, std::string_view("rh_"));
    QCOMPARE(mne::viz::surface_keys::kBemHead, std::string_view("bem_head"));
    QCOMPARE(mne::viz::surface_keys::kBemPrefix, std::string_view("bem_"));
    QCOMPARE(mne::viz::surface_keys::kSensPrefix, std::string_view("sens_"));
    QCOMPARE(mne::viz::surface_keys::kDigPrefix, std::string_view("dig_"));
    QCOMPARE(mne::viz::surface_keys::kDigCardinal, std::string_view("dig_cardinal"));
    QCOMPARE(mne::viz::surface_keys::kDigHpi, std::string_view("dig_hpi"));
    QCOMPARE(mne::viz::surface_keys::kDigEeg, std::string_view("dig_eeg"));
    QCOMPARE(mne::viz::surface_keys::kDigExtra, std::string_view("dig_extra"));
}

//=============================================================================================================

void TestVizQtViewstate::testSensorTypeToObjectKey()
{
    QCOMPARE(mne::viz::surface_keys::sensorTypeToObjectKey("MEG"), std::string("sens_meg"));
    QCOMPARE(mne::viz::surface_keys::sensorTypeToObjectKey("MEG/Grad"), std::string("sens_meg_grad"));
    QCOMPARE(mne::viz::surface_keys::sensorTypeToObjectKey("MEG/Mag"), std::string("sens_meg_mag"));
    QCOMPARE(mne::viz::surface_keys::sensorTypeToObjectKey("EEG"), std::string("sens_eeg"));
    QCOMPARE(mne::viz::surface_keys::sensorTypeToObjectKey("Digitizer"), std::string("dig"));
    QCOMPARE(mne::viz::surface_keys::sensorTypeToObjectKey("Digitizer/Cardinal"), std::string("dig_cardinal"));
    QCOMPARE(mne::viz::surface_keys::sensorTypeToObjectKey("Digitizer/HPI"), std::string("dig_hpi"));

    // Unknown type should return empty string
    QVERIFY(mne::viz::surface_keys::sensorTypeToObjectKey("Unknown").empty());
}

//=============================================================================================================
// mneAnalyzeColor
//=============================================================================================================

void TestVizQtViewstate::testMneAnalyzeColorRange()
{
    // Test that the colormap returns valid colors across the full range
    for (double v = 0.0; v <= 1.0; v += 0.1) {
        const Color c = mneAnalyzeColor(v);
        QCOMPARE(c.a, std::uint8_t(255));
    }

    // At 0.5 (zero field) should be gray
    const Color mid = mneAnalyzeColor(0.5);
    const int r = mid.r, g = mid.g, b = mid.b;
    // All channels should be similar (grayish)
    QVERIFY(qAbs(r - g) < 30);
    QVERIFY(qAbs(g - b) < 30);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestVizQtViewstate)
#include "test_viz_qt_viewstate.moc"
