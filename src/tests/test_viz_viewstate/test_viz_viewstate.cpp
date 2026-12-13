//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_viewstate.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Tests for the view state of the brain scene — ViewVisibilityProfile,
 *           SubView, rendertypes pack_abgr helper, surfacekeys constants,
 *           enum/string conversion utilities and the settings stores they are saved in.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/viz/brain/viewstate.h>
#include <mne/viz/brain/rendertypes.h>
#include <mne/viz/host/settings_store.h>
#include <mne/viz/brain/surfacekeys.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace mne::viz;

//=============================================================================================================
/**
 * @brief Tests for ViewVisibilityProfile, SubView, rendertypes, and surfacekeys.
 */
class TestVizViewstate
{
public:
    // ── pack_abgr helper ───────────────────────────────────────────────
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
    void testSettingsStoreChildKeys();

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

    // ── surfacekeys constants ─────────────────────────────────────────
    void testSurfaceKeyConstants();
    void testSensorTypeToObjectKey();

    // ── mne_analyze_color ───────────────────────────────────────────────
    void testMneAnalyzeColorRange();
};

//=============================================================================================================
// pack_abgr tests
//=============================================================================================================

void TestVizViewstate::testPackABGR_basicColors()
{
    // Pure red: R=255, G=0, B=0
    uint32_t red = pack_abgr(255, 0, 0);
    MNE_COMPARE(red & 0xFF, (uint32_t)255);         // R in low byte
    MNE_COMPARE((red >> 8) & 0xFF, (uint32_t)0);    // G
    MNE_COMPARE((red >> 16) & 0xFF, (uint32_t)0);   // B
    MNE_COMPARE((red >> 24) & 0xFF, (uint32_t)255); // A default

    // Pure green
    uint32_t green = pack_abgr(0, 255, 0);
    MNE_COMPARE(green & 0xFF, (uint32_t)0);
    MNE_COMPARE((green >> 8) & 0xFF, (uint32_t)255);

    // Pure blue
    uint32_t blue = pack_abgr(0, 0, 255);
    MNE_COMPARE((blue >> 16) & 0xFF, (uint32_t)255);
}

//=============================================================================================================

void TestVizViewstate::testPackABGR_alphaDefault()
{
    uint32_t c = pack_abgr(128, 64, 32);
    MNE_COMPARE((c >> 24) & 0xFF, (uint32_t)0xFF); // Default alpha = 255
}

//=============================================================================================================

void TestVizViewstate::testPackABGR_customAlpha()
{
    uint32_t c = pack_abgr(10, 20, 30, 128);
    MNE_COMPARE(c & 0xFF, (uint32_t)10);
    MNE_COMPARE((c >> 8) & 0xFF, (uint32_t)20);
    MNE_COMPARE((c >> 16) & 0xFF, (uint32_t)30);
    MNE_COMPARE((c >> 24) & 0xFF, (uint32_t)128);
}

//=============================================================================================================
// ViewVisibilityProfile tests
//=============================================================================================================

void TestVizViewstate::testVisibilityDefaults()
{
    ViewVisibilityProfile vp;
    // Brain hemispheres and BEM surfaces on by default
    MNE_VERIFY(vp.lh);
    MNE_VERIFY(vp.rh);
    MNE_VERIFY(vp.bemHead);
    MNE_VERIFY(vp.bemOuterSkull);
    MNE_VERIFY(vp.bemInnerSkull);
    // Sensors off by default
    MNE_VERIFY(!vp.sensMeg);
    MNE_VERIFY(!vp.sensEeg);
    MNE_VERIFY(!vp.dig);
    MNE_VERIFY(!vp.sourceSpace);
    MNE_VERIFY(!vp.network);
    // Dipoles on
    MNE_VERIFY(vp.dipoles);
}

//=============================================================================================================

void TestVizViewstate::testSetObjectVisibleByName()
{
    ViewVisibilityProfile vp;

    // Toggle sensors on
    vp.setObjectVisible("sens_meg", true);
    MNE_VERIFY(vp.sensMeg);

    // Toggle off
    vp.setObjectVisible("sens_meg", false);
    MNE_VERIFY(!vp.sensMeg);

    // Toggle lh off
    vp.setObjectVisible("lh", false);
    MNE_VERIFY(!vp.lh);
}

//=============================================================================================================

void TestVizViewstate::testIsObjectVisibleByName()
{
    ViewVisibilityProfile vp;

    MNE_COMPARE(vp.isObjectVisible("lh"), true);
    MNE_COMPARE(vp.isObjectVisible("rh"), true);
    MNE_COMPARE(vp.isObjectVisible("sens_meg"), false);
    MNE_COMPARE(vp.isObjectVisible("dig"), false);
    MNE_COMPARE(vp.isObjectVisible("dipoles"), true);

    vp.sensEeg = true;
    MNE_COMPARE(vp.isObjectVisible("sens_eeg"), true);
}

//=============================================================================================================

void TestVizViewstate::testVisibilityLoadSave()
{
    const mne::TemporaryDirectory tmpDir;
    MNE_VERIFY(tmpDir.is_valid());

    const std::filesystem::path settingsPath = tmpDir.path() / "test_vis.json";
    const std::string prefix = "testVis_";

    // Save
    {
        FileSettingsStore store(settingsPath);
        ViewVisibilityProfile vp;
        vp.lh = false;
        vp.sensMeg = true;
        vp.network = true;
        vp.save(store, prefix);
        MNE_VERIFY(store.save());
    }

    // Load
    {
        const FileSettingsStore store(settingsPath);
        ViewVisibilityProfile vp;
        vp.load(store, prefix);
        MNE_COMPARE(vp.lh, false);
        MNE_COMPARE(vp.sensMeg, true);
        MNE_COMPARE(vp.network, true);
        // rh should have been saved as default (true)
        MNE_COMPARE(vp.rh, true);
    }
}

//=============================================================================================================

void TestVizViewstate::testSubViewLoadSave()
{
    // A settings file hands every value back with its type, also after a round trip through the file
    const mne::TemporaryDirectory tmpDir;
    MNE_VERIFY(tmpDir.is_valid());
    const std::filesystem::path settingsPath = tmpDir.path() / "test_subview.json";
    {
        FileSettingsStore store(settingsPath);
        SubView sv;
        sv.surfaceType = "inflated";
        sv.brainShader = ShaderMode::Holographic;
        sv.zoom = 1.5f;
        sv.preset = 3;
        sv.visibility.dipoles = false;
        sv.save(store, "multi2_");
        MNE_VERIFY(store.save());
    }
    const FileSettingsStore store(settingsPath);
    SubView sv;
    sv.load(store, "multi2_");
    MNE_COMPARE(sv.surfaceType, std::string("inflated"));
    MNE_COMPARE(sv.brainShader, ShaderMode::Holographic);
    MNE_COMPARE(sv.zoom, 1.5f);
    MNE_COMPARE(sv.preset, 3);
    MNE_VERIFY(!sv.visibility.dipoles);
    MNE_VERIFY(sv.rotation.isApprox(Eigen::Quaternionf::Identity()));
}

//=============================================================================================================

void TestVizViewstate::testSettingsStoreConversions()
{
    MemorySettingsStore store;
    store.set_value("flag", std::string("true"));
    store.set_value("off", std::string("0"));
    store.set_value("count", 2.6);
    store.set_value("text", 7);
    store.set_value("junk", std::string("abc"));

    MNE_VERIFY(store.read_bool("flag", false));
    MNE_VERIFY(!store.read_bool("off", true));
    MNE_COMPARE(store.read_int("count", 0), 3);
    MNE_COMPARE(store.read_string("text", ""), std::string("7"));
    MNE_COMPARE(store.read_double("junk", -1.0), -1.0);
    MNE_VERIFY(store.read_bool("missing", true));
    MNE_VERIFY(!store.contains("missing"));
}

//=============================================================================================================

void TestVizViewstate::testSettingsStoreChildKeys()
{
    // The keys of a group, e.g. the averages whose colours a panel stored
    MemorySettingsStore store;
    store.set_value("app/colors/vis", std::string("#0000ff"));
    store.set_value("app/colors/aud", std::string("#ff0000"));
    store.set_value("app/colors/nested/deep", 1);
    store.set_value("app/other", true);
    MNE_COMPARE(store.child_keys("app/colors"), (std::vector<std::string>{"aud", "vis"}));
    MNE_VERIFY(store.child_keys("app/none").empty());
}

//=============================================================================================================
// SubView tests
//=============================================================================================================

void TestVizViewstate::testSubViewDefaults()
{
    SubView sv;
    MNE_COMPARE(sv.surfaceType, std::string("pial"));
    MNE_COMPARE(sv.brainShader, ShaderMode::Standard);
    MNE_COMPARE(sv.overlayMode, ModeSurface);
    MNE_COMPARE(sv.zoom, 0.0f);
    MNE_COMPARE(sv.preset, 1);
    MNE_VERIFY(sv.enabled);
}

//=============================================================================================================

void TestVizViewstate::testIsBrainSurfaceKey()
{
    // Brain surface keys start with lh_ or rh_
    MNE_VERIFY(SubView::isBrainSurfaceKey("lh_pial"));
    MNE_VERIFY(SubView::isBrainSurfaceKey("rh_inflated"));
    MNE_VERIFY(SubView::isBrainSurfaceKey("lh_white"));

    // Non-brain keys
    MNE_VERIFY(!SubView::isBrainSurfaceKey("bem_head"));
    MNE_VERIFY(!SubView::isBrainSurfaceKey("sens_meg_grad_0"));
    MNE_VERIFY(!SubView::isBrainSurfaceKey("dig_cardinal"));
    MNE_VERIFY(!SubView::isBrainSurfaceKey(""));
}

//=============================================================================================================

void TestVizViewstate::testMatchesSurfaceType()
{
    SubView sv;
    sv.surfaceType = "pial";

    MNE_VERIFY(sv.matchesSurfaceType("lh_pial"));
    MNE_VERIFY(sv.matchesSurfaceType("rh_pial"));
    MNE_VERIFY(!sv.matchesSurfaceType("lh_inflated"));
    MNE_VERIFY(!sv.matchesSurfaceType("lh_white"));

    sv.surfaceType = "inflated";
    MNE_VERIFY(sv.matchesSurfaceType("lh_inflated"));
    MNE_VERIFY(!sv.matchesSurfaceType("lh_pial"));
}

//=============================================================================================================

void TestVizViewstate::testShouldRenderSurface()
{
    SubView sv;
    sv.surfaceType = "pial";
    sv.visibility.lh = true;
    sv.visibility.rh = false;

    // LH pial should render (lh visible)
    MNE_VERIFY(sv.shouldRenderSurface("lh_pial"));
    // RH pial should not render (rh not visible)
    MNE_VERIFY(!sv.shouldRenderSurface("rh_pial"));
    // LH inflated still renders because shouldRenderSurface checks visibility, not surface type
    MNE_VERIFY(sv.shouldRenderSurface("lh_inflated"));
    // BEM head should render by default
    MNE_VERIFY(sv.shouldRenderSurface("bem_head"));
    // Sensors are not visible by default
    MNE_VERIFY(!sv.shouldRenderSurface("sens_meg_grad_0"));
}

//=============================================================================================================

void TestVizViewstate::testDefaultForIndex()
{
    // defaultForIndex should return valid SubView for each index
    for (int i = 0; i < 7; ++i) {
        SubView sv = SubView::defaultForIndex(i);
        MNE_VERIFY(!sv.surfaceType.empty());
        MNE_VERIFY(sv.enabled);
    }

    // Different indices should have different presets
    SubView sv0 = SubView::defaultForIndex(0);
    SubView sv1 = SubView::defaultForIndex(1);
    MNE_VERIFY(sv0.preset != sv1.preset || sv0.brainShader != sv1.brainShader);
}

//=============================================================================================================
// Enum/string conversion
//=============================================================================================================

void TestVizViewstate::testShaderModeFromName()
{
    MNE_COMPARE(shader_mode_from_name("Standard"), ShaderMode::Standard);
    MNE_COMPARE(shader_mode_from_name("Holographic"), ShaderMode::Holographic);
    MNE_COMPARE(shader_mode_from_name("Anatomical"), ShaderMode::Anatomical);
    MNE_COMPARE(shader_mode_from_name("XRay"), ShaderMode::XRay);
}

//=============================================================================================================

void TestVizViewstate::testShaderModeName()
{
    MNE_COMPARE(shader_mode_name(ShaderMode::Standard), std::string("Standard"));
    MNE_COMPARE(shader_mode_name(ShaderMode::Holographic), std::string("Holographic"));
    MNE_COMPARE(shader_mode_name(ShaderMode::Anatomical), std::string("Anatomical"));
}

//=============================================================================================================

void TestVizViewstate::testVisualizationModeFromName()
{
    MNE_COMPARE(visualization_mode_from_name("Surface"), ModeSurface);
    MNE_COMPARE(visualization_mode_from_name("Annotation"), ModeAnnotation);
    MNE_COMPARE(visualization_mode_from_name("Scientific"), ModeScientific);
    MNE_COMPARE(visualization_mode_from_name("Source Estimate"), ModeSourceEstimate);
}

//=============================================================================================================

void TestVizViewstate::testVisualizationModeName()
{
    MNE_COMPARE(visualization_mode_name(ModeSurface), std::string("Surface"));
    MNE_COMPARE(visualization_mode_name(ModeAnnotation), std::string("Annotation"));
}

//=============================================================================================================
// surfacekeys
//=============================================================================================================

void TestVizViewstate::testSurfaceKeyConstants()
{
    // Verify key string constants are non-empty and match expected prefixes
    MNE_COMPARE(mne::viz::surface_keys::kLhPrefix, std::string_view("lh_"));
    MNE_COMPARE(mne::viz::surface_keys::kRhPrefix, std::string_view("rh_"));
    MNE_COMPARE(mne::viz::surface_keys::kBemHead, std::string_view("bem_head"));
    MNE_COMPARE(mne::viz::surface_keys::kBemPrefix, std::string_view("bem_"));
    MNE_COMPARE(mne::viz::surface_keys::kSensPrefix, std::string_view("sens_"));
    MNE_COMPARE(mne::viz::surface_keys::kDigPrefix, std::string_view("dig_"));
    MNE_COMPARE(mne::viz::surface_keys::kDigCardinal, std::string_view("dig_cardinal"));
    MNE_COMPARE(mne::viz::surface_keys::kDigHpi, std::string_view("dig_hpi"));
    MNE_COMPARE(mne::viz::surface_keys::kDigEeg, std::string_view("dig_eeg"));
    MNE_COMPARE(mne::viz::surface_keys::kDigExtra, std::string_view("dig_extra"));
}

//=============================================================================================================

void TestVizViewstate::testSensorTypeToObjectKey()
{
    MNE_COMPARE(mne::viz::surface_keys::sensor_type_to_object_key("MEG"), std::string("sens_meg"));
    MNE_COMPARE(mne::viz::surface_keys::sensor_type_to_object_key("MEG/Grad"), std::string("sens_meg_grad"));
    MNE_COMPARE(mne::viz::surface_keys::sensor_type_to_object_key("MEG/Mag"), std::string("sens_meg_mag"));
    MNE_COMPARE(mne::viz::surface_keys::sensor_type_to_object_key("EEG"), std::string("sens_eeg"));
    MNE_COMPARE(mne::viz::surface_keys::sensor_type_to_object_key("Digitizer"), std::string("dig"));
    MNE_COMPARE(mne::viz::surface_keys::sensor_type_to_object_key("Digitizer/Cardinal"), std::string("dig_cardinal"));
    MNE_COMPARE(mne::viz::surface_keys::sensor_type_to_object_key("Digitizer/HPI"), std::string("dig_hpi"));

    // Unknown type should return empty string
    MNE_VERIFY(mne::viz::surface_keys::sensor_type_to_object_key("Unknown").empty());
}

//=============================================================================================================
// mne_analyze_color
//=============================================================================================================

void TestVizViewstate::testMneAnalyzeColorRange()
{
    // Test that the colormap returns valid colors across the full range
    for (double v = 0.0; v <= 1.0; v += 0.1) {
        const Color c = mne_analyze_color(v);
        MNE_COMPARE(c.a, std::uint8_t(255));
    }

    // At 0.5 (zero field) should be gray
    const Color mid = mne_analyze_color(0.5);
    const int r = mid.r, g = mid.g, b = mid.b;
    // All channels should be similar (grayish)
    MNE_VERIFY(std::abs(r - g) < 30);
    MNE_VERIFY(std::abs(g - b) < 30);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestVizViewstate, MNE_TEST(testPackABGR_basicColors), MNE_TEST(testPackABGR_alphaDefault), MNE_TEST(testPackABGR_customAlpha), MNE_TEST(testVisibilityDefaults), MNE_TEST(testSetObjectVisibleByName), MNE_TEST(testIsObjectVisibleByName), MNE_TEST(testVisibilityLoadSave), MNE_TEST(testSubViewLoadSave), MNE_TEST(testSettingsStoreConversions), MNE_TEST(testSettingsStoreChildKeys), MNE_TEST(testSubViewDefaults), MNE_TEST(testIsBrainSurfaceKey), MNE_TEST(testMatchesSurfaceType), MNE_TEST(testShouldRenderSurface), MNE_TEST(testDefaultForIndex), MNE_TEST(testShaderModeFromName), MNE_TEST(testShaderModeName), MNE_TEST(testVisualizationModeFromName), MNE_TEST(testVisualizationModeName), MNE_TEST(testSurfaceKeyConstants), MNE_TEST(testSensorTypeToObjectKey), MNE_TEST(testMneAnalyzeColorRange))
