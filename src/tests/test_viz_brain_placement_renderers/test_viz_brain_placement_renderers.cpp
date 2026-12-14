//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_brain_placement_renderers.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests that every GPUFrame renderer of the build draws a value on a cortical vertex where that vertex
 *           projects: the software renderer, SDL GPU (every usable driver) and QRhi offscreen.
 *
 * BrainSnapshot and the brain view (BrainSceneView) compose the frames of the placement scenes (labels of
 * lh/rh.aparc.annot coloured red, green and blue on the white surfaces of mne-cpp-test-data, lateral and medial views
 * of each hemisphere and both hemispheres from above) for the target of each renderer, with its clip-space
 * correction, as the windows of both backends draw them. On the image of every
 * renderer the pixels of each colour are compared with the label rasterised independently from the camera matrices
 * (brain_placement.h): intersection over union and centroid distance within the recorded limits. The view
 * conventions are read from the image itself: anterior left from the left and right from the right, superior up,
 * anterior up from above with the left hemisphere on the left, and a lateral label hidden in a medial view (depth).
 * Each GPU image also agrees with the software image within a recorded tolerance.
 *
 * The checks are shown to reject wrong images: every image mirrored left-right or upside down, and frames the
 * software renderer draws for a target whose clip-space correction mirrors x, flips y or inverts depth, as a
 * backend with a wrong convention would.
 *
 * Without a GPU renderer the software renderer is checked and the test reports itself skipped (MNE_TEST_SKIPPED).
 * MNE_PLACEMENT_IMAGES=<directory> writes every image as PNG.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/backend_conformance.h"
#include "../common/brain_placement.h"
#include "conformance_renderers.h"
#include <mne/base/raster_image.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/viz/brain/brain_scene_tree.h>
#include <mne/viz/brain/brain_scene_view.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/viewstate.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/gpu/gpu_frame.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/views/camera.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace brain_placement;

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

constexpr int kWidth = 400;
constexpr int kHeight = 300;
// The coloured pixels and the rasterised label differ only at the edges of the label, which every renderer blends
// alike (the same vertex colour interpolation, no multisampling); measured on software, SDL Metal and QRhi Metal:
// IoU 0.995 or more, centroids within 0.08 px
constexpr double kMinIoU = 0.98;
constexpr double kMaxCentroidPx = 0.5;
// A label rasterised with fewer pixels than this hides in a sulcus or behind the surface and is not compared
constexpr int kMinVisiblePx = 200;
// A label the camera cannot see: at most this many pixels of its colour
constexpr int kMaxHiddenPx = 50;
// A GPU image against the software image: the tolerance of the lit surfaces of test_viz_backend_conformance. The
// renderers light the same normals in single precision, so pixels differ by a few levels, apart from silhouette
// pixels where a triangle edge falls on a pixel centre (measured: at most 0.007 % of the pixels on Metal)
const backend_conformance::Tolerance kGpuTolerance{4, 0.001, "rounding of lighting and of silhouette pixels on triangle edges"};

const std::array<const char*, 3> kColourNames = {"red", "green", "blue"};
const std::array<Color, 3> kColours = {Color{255, 0, 0, 255}, Color{0, 255, 0, 255}, Color{0, 0, 255, 255}};

/** A label coloured in a scene: hemisphere (0 lh, 1 rh), aparc name, and whether the camera cannot see it. */
struct LabelSpec
{
    int hemi = 0;
    const char* name = "";
    bool hidden = false;
};

/** An anatomical direction read from the image: the centroid of colour first lies before that of second on axis (0 x, 1 y) by margin px. */
struct Order
{
    int first;
    int second;
    int axis;
    float margin;
    const char* what;
};

/** A placement scene: the hemispheres shown, the preset, a label per colour (red, green, blue) and the conventions. */
struct PlacementScene
{
    const char* name;
    std::array<bool, 2> shown;
    ViewPreset preset;
    std::array<LabelSpec, 3> labels;
    std::vector<Order> orders;
};

const std::vector<PlacementScene>& scenes()
{
    static const std::vector<PlacementScene> list = {
        {"lh lateral",
         {true, false},
         ViewPreset::Left,
         {{{0, "rostralmiddlefrontal", false}, {0, "superiorparietal", false}, {0, "inferiortemporal", false}}},
         {{0, 1, 0, 80.f, "anterior (rostral middle frontal) left of posterior (superior parietal)"},
          {1, 2, 1, 40.f, "superior (superior parietal) above inferior (inferior temporal)"}}},
        {"rh lateral",
         {false, true},
         ViewPreset::Right,
         {{{1, "rostralmiddlefrontal", false}, {1, "superiorparietal", false}, {1, "inferiortemporal", false}}},
         {{1, 0, 0, 80.f, "anterior (rostral middle frontal) right of posterior (superior parietal)"},
          {1, 2, 1, 40.f, "superior (superior parietal) above inferior (inferior temporal)"}}},
        {"lh medial",
         {true, false},
         ViewPreset::Right,
         {{{0, "precuneus", false}, {0, "supramarginal", true}, {0, "medialorbitofrontal", false}}},
         {{0, 2, 0, 80.f, "posterior (precuneus) left of anterior (medial orbitofrontal)"}, {0, 2, 1, 15.f, "superior (precuneus) above inferior (medial orbitofrontal)"}}},
        {"rh medial",
         {false, true},
         ViewPreset::Left,
         {{{1, "precuneus", false}, {1, "supramarginal", true}, {1, "medialorbitofrontal", false}}},
         {{2, 0, 0, 80.f, "anterior (medial orbitofrontal) left of posterior (precuneus)"}, {0, 2, 1, 15.f, "superior (precuneus) above inferior (medial orbitofrontal)"}}},
        {"both top",
         {true, true},
         ViewPreset::Top,
         {{{0, "superiorfrontal", false}, {0, "superiorparietal", false}, {1, "superiorfrontal", false}}},
         {{0, 1, 1, 60.f, "anterior (superior frontal) above posterior (superior parietal)"}, {0, 2, 0, 20.f, "left hemisphere left of the right hemisphere"}}},
    };
    return list;
}

/** The directory of the test data sets, as REQUIRES_DATA sees it. */
std::filesystem::path data_root()
{
    return std::filesystem::path(DATA_ROOT);
}

/** Writes an image as PNG into MNE_PLACEMENT_IMAGES, if set. */
void dump(const Image& image, const std::string& scene, const std::string& renderer)
{
    const char* directory = std::getenv("MNE_PLACEMENT_IMAGES");
    if (!directory || image.rgba.empty()) {
        return;
    }
    mne::RasterImage rgb(image.width, image.height);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = image.pixel(x, y);
            rgb.set_pixel(x, y, {c.r, c.g, c.b});
        }
    }
    std::string name = scene + "_" + renderer + ".png";
    std::replace_if(name.begin(), name.end(), [](char c) { return c == ' ' || c == '/'; }, '_');
    std::filesystem::create_directories(directory);
    if (!rgb.save_png(std::filesystem::path(directory) / name)) {
        std::fprintf(stderr, "could not write %s\n", name.c_str());
    }
}

/** The vertex colours of a scene per hemisphere: the colour of its label on the vertices of each label, else 0. */
std::array<std::vector<std::uint32_t>, 2> label_colours(const PlacementScene& spec, const std::array<Hemisphere, 2>& hemispheres,
                                                        std::array<std::array<std::vector<bool>, 3>, 2>& inLabel)
{
    std::array<std::vector<std::uint32_t>, 2> colours;
    for (int hemi = 0; hemi < 2; ++hemi) {
        const Hemisphere& hemisphere = hemispheres[static_cast<std::size_t>(hemi)];
        const auto count = static_cast<std::size_t>(hemisphere.surface.rr().rows());
        colours[static_cast<std::size_t>(hemi)].assign(count, 0u);
        for (std::size_t k = 0; k < 3; ++k) {
            const LabelSpec& label = spec.labels[k];
            inLabel[static_cast<std::size_t>(hemi)][k] = label.hemi == hemi ? label_mask(hemisphere.annotation, label.name) : std::vector<bool>(count, false);
            for (std::size_t v = 0; v < count; ++v) {
                if (inLabel[static_cast<std::size_t>(hemi)][k][v]) {
                    colours[static_cast<std::size_t>(hemi)][v] = pack(kColours[k]);
                }
            }
        }
    }
    return colours;
}

/**
 * Composes the frames of a placement scene for any renderer, as BrainSnapshot or as the brain view (BrainSceneView)
 * does. One per renderer: renderers keep their GPU objects by the handles of one producer.
 */
class Producer
{
public:
    virtual ~Producer() = default;
    virtual GPUFrame frame(const GPUFrameTarget& target) = 0;
    virtual const GPUResources& resources() const = 0;
    /** @return The camera matrices of a kWidth x kHeight image. */
    virtual Eigen::Matrix4f pvm() const = 0;
    /** @return The positions of the brain surface of a hemisphere as it is drawn. */
    virtual Eigen::MatrixX3f positions(int hemi) const = 0;
};

class SnapshotProducer : public Producer
{
public:
    SnapshotProducer(const PlacementScene& spec, const std::array<Hemisphere, 2>& hemispheres, const std::array<std::vector<std::uint32_t>, 2>& colours)
    {
        for (int hemi = 0; hemi < 2; ++hemi) {
            if (!spec.shown[static_cast<std::size_t>(hemi)]) {
                continue;
            }
            auto brain = std::make_shared<BrainSurface>();
            brain->fromSurface(hemispheres[static_cast<std::size_t>(hemi)].surface);
            brain->setHemi(hemi);
            brain->setTissueType(BrainSurface::TissueBrain);
            brain->applySourceEstimateColors(colours[static_cast<std::size_t>(hemi)]);
            m_snapshot.set_surface(hemi == 0 ? "lh_white" : "rh_white", std::move(brain));
        }
        m_snapshot.view().surfaceType = "white";
        m_snapshot.view().overlayMode = ModeSourceEstimate;
        m_snapshot.view().preset = static_cast<int>(spec.preset);
        m_snapshot.view().zoom = 3.f;
        m_snapshot.set_background(Color::white());
    }

    GPUFrame frame(const GPUFrameTarget& target) override
    {
        return m_snapshot.frame(target);
    }

    const GPUResources& resources() const override
    {
        return m_snapshot.resources();
    }

    Eigen::Matrix4f pvm() const override
    {
        return m_snapshot.camera().pane_view(m_snapshot.view(), static_cast<float>(kWidth) / static_cast<float>(kHeight)).pvm();
    }

    Eigen::MatrixX3f positions(int hemi) const override
    {
        return m_snapshot.surfaces().at(hemi == 0 ? "lh_white" : "rh_white")->vertexPositions();
    }

private:
    BrainSnapshot m_snapshot;
};

/** The brain view with the white surfaces of the tree, its single view turned to the preset around the shown hemispheres. */
class SceneViewProducer : public Producer
{
public:
    SceneViewProducer(const PlacementScene& spec, const std::array<Hemisphere, 2>& hemispheres, const std::array<std::vector<std::uint32_t>, 2>& colours)
    {
        m_view.setTree(&m_tree);
        m_view.resize(RenderSurfaceSize{.width = kWidth, .height = kHeight, .pixel_width = kWidth, .pixel_height = kHeight, .device_pixel_ratio = 1.0});
        m_view.setInfoPanelVisible(false);
        Eigen::Vector3f low = Eigen::Vector3f::Constant(std::numeric_limits<float>::max());
        Eigen::Vector3f high = Eigen::Vector3f::Constant(std::numeric_limits<float>::lowest());
        for (int hemi = 0; hemi < 2; ++hemi) {
            const mne::FreeSurferSurface& surface = hemispheres[static_cast<std::size_t>(hemi)].surface;
            m_tree.addSurface("sample", hemi == 0 ? "lh" : "rh", "white", surface);
            if (spec.shown[static_cast<std::size_t>(hemi)]) {
                low = low.cwiseMin(surface.rr().colwise().minCoeff().transpose());
                high = high.cwiseMax(surface.rr().colwise().maxCoeff().transpose());
            }
        }
        m_view.setActiveSurface("white");
        m_view.setVisualizationMode("Source Estimate");
        for (int hemi = 0; hemi < 2; ++hemi) {
            m_view.setHemiVisible(hemi, spec.shown[static_cast<std::size_t>(hemi)]);
            m_view.surfaces().at(hemi == 0 ? "lh_white" : "rh_white")->applySourceEstimateColors(colours[static_cast<std::size_t>(hemi)]);
        }
        m_center = 0.5f * (low + high);
        m_size = (high - low).maxCoeff();
        m_rotation = view_preset_rotation(static_cast<int>(spec.preset)) * perspective_preset_rotation().conjugate();
        m_view.setCameraFocusOverride(m_center, m_size);
        m_view.setInitialCameraRotation(m_rotation);
    }

    GPUFrame frame(const GPUFrameTarget& target) override
    {
        return m_view.frame(target);
    }

    const GPUResources& resources() const override
    {
        return m_view.resources();
    }

    Eigen::Matrix4f pvm() const override
    {
        OrbitCamera camera;
        camera.set_scene_center(m_center);
        camera.set_scene_size(m_size);
        return camera.single_view(m_rotation, m_view.zoomForTarget(-1), static_cast<float>(kWidth) / static_cast<float>(kHeight)).pvm();
    }

    Eigen::MatrixX3f positions(int hemi) const override
    {
        return m_view.surfaces().at(hemi == 0 ? "lh_white" : "rh_white")->vertexPositions();
    }

private:
    BrainSceneTree m_tree;
    BrainSceneView m_view;
    Eigen::Vector3f m_center = Eigen::Vector3f::Zero();
    float m_size = 0.f;
    Eigen::Quaternionf m_rotation = Eigen::Quaternionf::Identity();
};

/** The producers this test draws with. */
enum class Host
{
    Snapshot,
    SceneView
};

const char* host_name(Host host)
{
    return host == Host::Snapshot ? "BrainSnapshot" : "BrainSceneView";
}

/** A scene ready to draw: its colours, how to compose it, and the label masks this test rasterises itself. */
struct PreparedScene
{
    const PlacementScene* spec = nullptr;
    const std::array<Hemisphere, 2>* hemispheres = nullptr;
    Host host = Host::Snapshot;
    std::array<std::vector<std::uint32_t>, 2> colours;
    std::array<std::vector<bool>, 3> expected;

    std::unique_ptr<Producer> make() const
    {
        if (host == Host::Snapshot) {
            return std::make_unique<SnapshotProducer>(*spec, *hemispheres, colours);
        }
        return std::make_unique<SceneViewProducer>(*spec, *hemispheres, colours);
    }
};

PreparedScene prepare(const PlacementScene& spec, const std::array<Hemisphere, 2>& hemispheres, Host host)
{
    PreparedScene scene;
    scene.spec = &spec;
    scene.hemispheres = &hemispheres;
    scene.host = host;
    std::array<std::array<std::vector<bool>, 3>, 2> inLabel;
    scene.colours = label_colours(spec, hemispheres, inLabel);
    const std::unique_ptr<Producer> producer = scene.make();

    // The shown hemispheres as one mesh, so that one occludes the other as in the image
    Eigen::MatrixX3f positions(0, 3);
    Eigen::MatrixXi tris(0, 3);
    std::array<std::vector<bool>, 3> masks;
    for (int hemi = 0; hemi < 2; ++hemi) {
        if (!spec.shown[static_cast<std::size_t>(hemi)]) {
            continue;
        }
        const Eigen::MatrixX3f drawn = producer->positions(hemi);
        const Eigen::MatrixXi& hemiTris = hemispheres[static_cast<std::size_t>(hemi)].surface.tris();
        const Eigen::Index offset = positions.rows();
        positions.conservativeResize(offset + drawn.rows(), 3);
        positions.bottomRows(drawn.rows()) = drawn;
        const Eigen::Index triOffset = tris.rows();
        tris.conservativeResize(triOffset + hemiTris.rows(), 3);
        tris.bottomRows(hemiTris.rows()) = hemiTris.array() + static_cast<int>(offset);
        for (std::size_t k = 0; k < 3; ++k) {
            const std::vector<bool>& part = inLabel[static_cast<std::size_t>(hemi)][k];
            masks[k].insert(masks[k].end(), part.begin(), part.end());
        }
    }
    const Eigen::Matrix4f pvm = producer->pvm();
    for (std::size_t k = 0; k < 3; ++k) {
        scene.expected[k] = rasterise_label(positions, tris, masks[k], pvm, kWidth, kHeight);
    }
    return scene;
}

/** The software renderer's image of a scene, for a target with the given clip-space correction. */
Image software_image(const PreparedScene& scene, const Eigen::Matrix4f& clipCorrection = Eigen::Matrix4f::Identity())
{
    const std::unique_ptr<Producer> producer = scene.make();
    GPUFrameTarget target;
    target.pixel_width = kWidth;
    target.pixel_height = kHeight;
    target.clip_correction = clipCorrection;
    SoftwareRenderer renderer;
    const GPUFrame frame = producer->frame(target);
    return renderer.render(frame, producer->resources());
}

std::string image_name(const PreparedScene& scene)
{
    return std::string(host_name(scene.host)) + " " + scene.spec->name;
}

/** What the checks found on one image: the placement against the rasterised labels and the view conventions apart. */
struct Verdict
{
    bool placement = true;
    bool conventions = true;
    std::vector<std::string> problems;

    bool ok() const
    {
        return placement && conventions;
    }
};

Verdict evaluate(const PreparedScene& scene, const Image& image, bool verbose)
{
    Verdict verdict;
    if (image.width != kWidth || image.height != kHeight) {
        verdict.placement = verdict.conventions = false;
        verdict.problems.emplace_back("image of " + std::to_string(image.width) + " x " + std::to_string(image.height) + " pixels");
        return verdict;
    }
    std::array<Eigen::Vector2d, 3> centroids;
    for (std::size_t k = 0; k < 3; ++k) {
        const LabelSpec& label = scene.spec->labels[k];
        const std::vector<bool> drawn = tinted_pixels(image, static_cast<int>(k));
        const MaskComparison result = compare(drawn, scene.expected[k], kWidth);
        centroids[k] = centroid(drawn, kWidth);
        if (verbose) {
            std::printf("    %-5s %s %-22s IoU %.3f, centroid %5.2f px, %5d rendered / %5d expected pixels\n", kColourNames[k], label.hemi == 0 ? "lh" : "rh",
                        label.name, result.iou, result.centroidPx, result.rendered, result.expected);
        }
        const std::string where = std::string(kColourNames[k]) + " " + (label.hemi == 0 ? "lh " : "rh ") + label.name;
        if (label.hidden) {
            if (result.expected > kMaxHiddenPx || result.rendered > kMaxHiddenPx) {
                verdict.placement = false;
                verdict.problems.push_back(where + ": " + std::to_string(result.rendered) + " pixels of a label the camera cannot see");
            }
        } else if (result.expected < kMinVisiblePx) {
            verdict.placement = false;
            verdict.problems.push_back(where + ": only " + std::to_string(result.expected) + " expected pixels, the scene does not show it");
        } else if (!(result.iou >= kMinIoU && result.centroidPx <= kMaxCentroidPx)) {
            verdict.placement = false;
            verdict.problems.push_back(where + ": IoU " + std::to_string(result.iou) + ", centroid " + std::to_string(result.centroidPx) + " px");
        }
    }
    for (const Order& order : scene.spec->orders) {
        const double a = centroids[static_cast<std::size_t>(order.first)][order.axis];
        const double b = centroids[static_cast<std::size_t>(order.second)][order.axis];
        if (!(a < b - order.margin)) {
            verdict.conventions = false;
            verdict.problems.push_back(std::string("convention broken: ") + order.what + " (" + std::to_string(a) + " vs " + std::to_string(b) + ")");
        }
    }
    return verdict;
}

void print_problems(const Verdict& verdict)
{
    for (const std::string& problem : verdict.problems) {
        std::fprintf(stderr, "    %s\n", problem.c_str());
    }
}

Image mirrored(const Image& image, bool horizontal)
{
    Image result = image;
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const int sx = horizontal ? image.width - 1 - x : x;
            const int sy = horizontal ? y : image.height - 1 - y;
            const std::size_t to = (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 4;
            const std::size_t from = (static_cast<std::size_t>(sy) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(sx)) * 4;
            std::copy_n(image.rgba.begin() + static_cast<std::ptrdiff_t>(from), 4, result.rgba.begin() + static_cast<std::ptrdiff_t>(to));
        }
    }
    return result;
}

/** The image of a renderer must place the labels and keep the conventions; mirrored, it must be rejected. */
void check_image(const PreparedScene& scene, const Image& image, const std::string& renderer)
{
    std::printf("  %s\n", renderer.c_str());
    const Verdict verdict = evaluate(scene, image, true);
    print_problems(verdict);
    CHECK(verdict.placement);
    CHECK(verdict.conventions);
    for (const bool horizontal : {true, false}) {
        const Verdict flipped = evaluate(scene, mirrored(image, horizontal), false);
        std::printf("    mirrored %s: placement %s, conventions %s\n", horizontal ? "left-right" : "upside down", flipped.placement ? "PASSED (wrong)" : "rejected",
                    flipped.conventions ? "PASSED (wrong)" : "rejected");
        CHECK(!flipped.placement);
        CHECK(!flipped.conventions);
    }
}

/**
 * A backend that applies a wrong clip-space correction mirrors x, flips y or inverts depth; the software renderer
 * drawing the frames composed for such a target must be rejected.
 */
void check_wrong_targets(const PreparedScene& scene)
{
    const std::array<std::pair<const char*, Eigen::Vector4f>, 3> wrong = {{{"x mirrored", Eigen::Vector4f(-1.f, 1.f, 1.f, 1.f)},
                                                                           {"y flipped", Eigen::Vector4f(1.f, -1.f, 1.f, 1.f)},
                                                                           {"depth inverted", Eigen::Vector4f(1.f, 1.f, -1.f, 1.f)}}};
    for (const auto& [what, diagonal] : wrong) {
        const Image image = software_image(scene, Eigen::Matrix4f(diagonal.asDiagonal()));
        dump(image, image_name(scene), std::string("software ") + what);
        const Verdict verdict = evaluate(scene, image, false);
        std::printf("    software with a target %s: %s\n", what, verdict.ok() ? "PASSED (wrong)" : "rejected");
        CHECK(!verdict.ok());
    }
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const std::filesystem::path data = data_root() / "mne-cpp-test-data";
    std::array<Hemisphere, 2> hemispheres;
    for (int hemi = 0; hemi < 2; ++hemi) {
        const std::string h = hemi == 0 ? "lh" : "rh";
        std::optional<Hemisphere> loaded = load_hemisphere(data / "subjects/sample/surf" / (h + ".white"), data / "subjects/sample/label" / (h + ".aparc.annot"));
        if (!loaded) {
            std::fprintf(stderr, "the white surfaces and aparc annotations of mne-cpp-test-data are missing in %s\n", data.string().c_str());
            return 1;
        }
        hemispheres[static_cast<std::size_t>(hemi)] = std::move(*loaded);
    }

    std::vector<std::string> skipped;
    std::vector<ConformanceRenderer> renderers = sdl_renderers(skipped);
    for (ConformanceRenderer& renderer : qt_renderers(skipped)) {
        renderers.push_back(std::move(renderer));
    }
    for (const std::string& reason : skipped) {
        std::printf("SKIP %s\n", reason.c_str());
    }
    std::printf("Renderers: software");
    for (const ConformanceRenderer& renderer : renderers) {
        std::printf(", %s", renderer.name.c_str());
    }
    std::printf("\n");

    for (const Host host : {Host::Snapshot, Host::SceneView}) {
        for (const PlacementScene& spec : scenes()) {
            const PreparedScene scene = prepare(spec, hemispheres, host);
            std::printf("%s:\n", image_name(scene).c_str());
            const Image reference = software_image(scene);
            dump(reference, image_name(scene), "software");
            check_image(scene, reference, "software");
            check_wrong_targets(scene);

            for (const ConformanceRenderer& renderer : renderers) {
                renderer.reset();
                const std::unique_ptr<Producer> producer = scene.make();
                const GPUFrame frame = producer->frame(renderer.target(kWidth, kHeight, 1.0));
                const std::vector<std::string> missing = renderer.missing_shaders(frame, producer->resources());
                for (const std::string& problem : missing) {
                    std::fprintf(stderr, "  %s: %s\n", renderer.name.c_str(), problem.c_str());
                }
                CHECK(missing.empty());
                const Image image = renderer.render(frame, producer->resources());
                dump(image, image_name(scene), renderer.name);
                check_image(scene, image, renderer.name);
                const backend_conformance::Difference difference = backend_conformance::compare(image, reference, kGpuTolerance.channel);
                const bool close = difference.share <= kGpuTolerance.share;
                std::printf("    vs software: %.3f %% of the pixels differ by more than %d (allowed %.3f %%), largest %d%s\n", 100.0 * difference.share,
                            kGpuTolerance.channel, 100.0 * kGpuTolerance.share, difference.largest, close ? "" : "  FAILED");
                CHECK(close);
            }
        }
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    if (renderers.empty()) {
        std::printf("MNE_TEST_SKIPPED: no GPU renderer here, only the software renderer was checked\n");
        return 0;
    }
    std::printf("All placement checks passed on the software renderer and %zu GPU renderer(s)\n", renderers.size());
    return 0;
}
