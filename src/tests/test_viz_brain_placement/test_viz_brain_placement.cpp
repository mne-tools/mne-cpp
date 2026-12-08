//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_brain_placement.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests that the brain renderers draw a value on a cortical vertex where that vertex projects.
 *
 * A label of lh/rh.aparc.annot (transversetemporal, superiortemporal, lateraloccipital, frontalpole, ...) is
 * coloured on the white, pial or inflated surface. The coloured pixels of the image BrainSnapshot renders are
 * compared with the pixels this test rasterises itself from the camera matrices of the image: per pixel the nearest
 * triangle, and in it the interpolated fraction of label vertices, as the renderer interpolates vertex colours.
 * Their intersection over union (IoU) and the distance of their centroids must stay within limits. The view presets
 * are checked on the anatomy: from the left the left hemisphere shows its lateral side with anterior on the left of
 * the image, from the right the right hemisphere with anterior on the right, superior up. The brain view
 * (BrainSceneView) colours a source estimate through SourceEstimateOverlay; the coloured vertices must lie in the
 * label the estimate is active in, and what the view draws must be what BrainSnapshot draws from the same camera.
 *
 * The white surfaces and the aparc annotations of mne-cpp-test-data are required; the pial and inflated surfaces
 * of the MNE sample data set are used when it is found (resources/data/MNE-sample-data or ~/mne_data).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_color_table.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/viz/brain/brain_scene_tree.h>
#include <mne/viz/brain/brain_scene_view.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/inv/source_estimate.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/sourceestimateoverlay.h>
#include <mne/viz/brain/viewstate.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/host/dispatcher.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/views/camera.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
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

constexpr int kWidth = 400;
constexpr int kHeight = 300;
// The coloured pixels and the rasterised label differ only at the edges of the label, which the renderer blends
constexpr double kMinIoU = 0.95;
constexpr double kMaxCentroidPx = 1.0;
// A source estimate is drawn in graded colours, which blend across the edges of the coloured vertices
constexpr double kMinIoUGraded = 0.75;
constexpr int kSourceStep = 30;

/** The directory of the test data sets, as REQUIRES_DATA sees it. */
std::filesystem::path data_root()
{
    return std::filesystem::path(DATA_ROOT);
}

/** The subjects directory of the MNE sample data set, if it is installed. */
std::optional<std::filesystem::path> sample_subjects()
{
    std::vector<std::filesystem::path> candidates = {data_root() / "MNE-sample-data" / "subjects"};
    for (const char* variable : {"HOME", "USERPROFILE"}) {
        if (const char* home = std::getenv(variable)) {
            candidates.push_back(std::filesystem::path(home) / "mne_data" / "MNE-sample-data" / "subjects");
        }
    }
    for (const std::filesystem::path& candidate : candidates) {
        if (std::filesystem::exists(candidate / "sample" / "surf" / "lh.inflated")) {
            return candidate;
        }
    }
    return std::nullopt;
}

/** Whether each vertex of the surface lies in the label of the annotation. */
std::vector<bool> label_mask(const FreeSurferAnnotation& annotation, const std::string& name)
{
    const FreeSurferColorTable table = annotation.getColortable();
    const Eigen::VectorXi ids = table.getLabelIds();
    int id = -1;
    for (std::size_t i = 0; i < table.getNames().size(); ++i) {
        if (table.getNames()[i] == name) {
            id = ids(static_cast<Eigen::Index>(i));
        }
    }
    const Eigen::VectorXi labels = annotation.getLabelIds();
    std::vector<bool> mask(static_cast<std::size_t>(labels.size()), false);
    for (Eigen::Index v = 0; v < labels.size(); ++v) {
        mask[static_cast<std::size_t>(v)] = labels(v) == id;
    }
    return mask;
}

/** A point projected into the image: column, row from the top, and depth. */
Eigen::Vector3f to_pixel(const Eigen::Matrix4f& pvm, const Eigen::Vector3f& position, int width, int height)
{
    const Eigen::Vector4f clip = pvm * position.homogeneous();
    const Eigen::Vector3f ndc = clip.head<3>() / clip.w();
    return {(ndc.x() * 0.5f + 0.5f) * static_cast<float>(width), (0.5f - ndc.y() * 0.5f) * static_cast<float>(height), ndc.z()};
}

/**
 * The pixels of the label as a z-buffer rasteriser draws the surface: per pixel centre the nearest triangle and in
 * it the interpolated fraction of label vertices, counted from one half up.
 */
std::vector<bool> rasterise_label(const Eigen::MatrixX3f& positions, const Eigen::MatrixXi& tris, const std::vector<bool>& inLabel, const Eigen::Matrix4f& pvm,
                                  int width, int height)
{
    std::vector<Eigen::Vector3f> projected(static_cast<std::size_t>(positions.rows()));
    for (Eigen::Index v = 0; v < positions.rows(); ++v) {
        projected[static_cast<std::size_t>(v)] = to_pixel(pvm, positions.row(v).transpose(), width, height);
    }
    std::vector<float> depth(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), std::numeric_limits<float>::max());
    std::vector<float> weight(depth.size(), 0.f);
    for (Eigen::Index t = 0; t < tris.rows(); ++t) {
        const std::array<std::size_t, 3> idx = {static_cast<std::size_t>(tris(t, 0)), static_cast<std::size_t>(tris(t, 1)), static_cast<std::size_t>(tris(t, 2))};
        const Eigen::Vector3f& a = projected[idx[0]];
        const Eigen::Vector3f& b = projected[idx[1]];
        const Eigen::Vector3f& c = projected[idx[2]];
        const float area = (b.x() - a.x()) * (c.y() - a.y()) - (c.x() - a.x()) * (b.y() - a.y());
        if (std::abs(area) < 1e-12f) {
            continue;
        }
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.x(), b.x(), c.x()}))));
        const int x1 = std::min(width - 1, static_cast<int>(std::ceil(std::max({a.x(), b.x(), c.x()}))));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min({a.y(), b.y(), c.y()}))));
        const int y1 = std::min(height - 1, static_cast<int>(std::ceil(std::max({a.y(), b.y(), c.y()}))));
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const float px = static_cast<float>(x) + 0.5f;
                const float py = static_cast<float>(y) + 0.5f;
                const float wa = ((b.x() - px) * (c.y() - py) - (c.x() - px) * (b.y() - py)) / area;
                const float wb = ((c.x() - px) * (a.y() - py) - (a.x() - px) * (c.y() - py)) / area;
                const float wc = 1.f - wa - wb;
                if (wa < 0.f || wb < 0.f || wc < 0.f) {
                    continue;
                }
                const float z = wa * a.z() + wb * b.z() + wc * c.z();
                const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
                if (z < depth[i]) {
                    depth[i] = z;
                    weight[i] = (inLabel[idx[0]] ? wa : 0.f) + (inLabel[idx[1]] ? wb : 0.f) + (inLabel[idx[2]] ? wc : 0.f);
                }
            }
        }
    }
    std::vector<bool> mask(weight.size(), false);
    for (std::size_t i = 0; i < weight.size(); ++i) {
        mask[i] = weight[i] >= 0.5f;
    }
    return mask;
}

/** The pixels drawn in the colour of the label: red, darkened by the light, on a grey surface and white background. */
std::vector<bool> red_pixels(const Image& image)
{
    std::vector<bool> mask(static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height), false);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = image.pixel(x, y);
            mask[static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)] = c.r > 2 * std::max(c.g, c.b) + 20;
        }
    }
    return mask;
}

/** How a rendered mask matches the expected one. */
struct MaskComparison
{
    double iou = 0.0;
    double centroidPx = std::numeric_limits<double>::infinity();
    int rendered = 0;
    int expected = 0;
};

Eigen::Vector2d centroid(const std::vector<bool>& mask, int width)
{
    Eigen::Vector2d sum = Eigen::Vector2d::Zero();
    int n = 0;
    for (std::size_t i = 0; i < mask.size(); ++i) {
        if (mask[i]) {
            // Column and row of pixel i
            const std::size_t row = i / static_cast<std::size_t>(width);
            sum += Eigen::Vector2d(static_cast<double>(i - row * static_cast<std::size_t>(width)), static_cast<double>(row));
            ++n;
        }
    }
    return n > 0 ? Eigen::Vector2d(sum / n) : Eigen::Vector2d::Constant(std::nan(""));
}

MaskComparison compare(const std::vector<bool>& rendered, const std::vector<bool>& expected, int width)
{
    MaskComparison result;
    int both = 0;
    int any = 0;
    for (std::size_t i = 0; i < rendered.size(); ++i) {
        both += rendered[i] && expected[i] ? 1 : 0;
        any += rendered[i] || expected[i] ? 1 : 0;
        result.rendered += rendered[i] ? 1 : 0;
        result.expected += expected[i] ? 1 : 0;
    }
    result.iou = any > 0 ? static_cast<double>(both) / static_cast<double>(any) : 0.0;
    if (result.rendered > 0 && result.expected > 0) {
        result.centroidPx = (centroid(rendered, width) - centroid(expected, width)).norm();
    }
    return result;
}

/** One hemisphere: a surface and its aparc annotation. */
struct Hemisphere
{
    FreeSurferSurface surface;
    FreeSurferAnnotation annotation;
};

std::optional<Hemisphere> load_hemisphere(const std::filesystem::path& surfaceFile, const std::filesystem::path& annotationFile)
{
    Hemisphere hemisphere;
    if (!FreeSurferSurface::read(surfaceFile, hemisphere.surface, false)) {
        return std::nullopt;
    }
    hemisphere.annotation = FreeSurferAnnotation(annotationFile);
    if (hemisphere.annotation.getLabelIds().size() != hemisphere.surface.rr().rows()) {
        return std::nullopt;
    }
    return hemisphere;
}

std::uint32_t pack(Color c)
{
    return std::uint32_t{c.r} | (std::uint32_t{c.g} << 8) | (std::uint32_t{c.b} << 16) | (std::uint32_t{c.a} << 24);
}

/** A snapshot of a hemisphere with a label in red, from a preset: the image and its camera matrices. */
std::pair<Image, Eigen::Matrix4f> render_label(const Hemisphere& hemisphere, int hemi, const std::string& surfaceType, const std::vector<bool>& inLabel,
                                               ViewPreset preset)
{
    auto brain = std::make_shared<BrainSurface>();
    brain->fromSurface(hemisphere.surface);
    brain->setHemi(hemi);
    brain->setTissueType(BrainSurface::TissueBrain);
    std::vector<std::uint32_t> colors(inLabel.size(), 0u);
    for (std::size_t v = 0; v < inLabel.size(); ++v) {
        colors[v] = inLabel[v] ? pack(Color{255, 0, 0, 255}) : 0u;
    }
    brain->applySourceEstimateColors(colors);

    BrainSnapshot snapshot;
    snapshot.set_surface((hemi == 0 ? "lh_" : "rh_") + surfaceType, brain);
    snapshot.view().surfaceType = surfaceType;
    snapshot.view().overlayMode = ModeSourceEstimate;
    snapshot.view().preset = static_cast<int>(preset);
    snapshot.view().zoom = 3.f;
    snapshot.set_background(Color::white());
    Image image = snapshot.render(kWidth, kHeight);
    const CameraMatrices matrices = snapshot.camera().pane_view(snapshot.view(), static_cast<float>(kWidth) / static_cast<float>(kHeight));
    return {std::move(image), matrices.pvm()};
}

//=============================================================================================================
// BrainSnapshot
//=============================================================================================================

/** Colours labels and compares the coloured pixels with the rasterised label, on the lateral and the medial side. */
void test_snapshot_labels(const std::string& surfaceType, const std::array<std::optional<Hemisphere>, 2>& hemispheres)
{
    struct Case
    {
        int hemi;
        const char* label;
        ViewPreset preset;
    };
    // Lateral labels from the side of their hemisphere, medial ones from the other side
    const std::array<Case, 10> cases = {{{0, "transversetemporal", ViewPreset::Left},
                                         {0, "superiortemporal", ViewPreset::Left},
                                         {0, "lateraloccipital", ViewPreset::Left},
                                         {0, "precentral", ViewPreset::Left},
                                         {0, "cuneus", ViewPreset::Right},
                                         {1, "superiortemporal", ViewPreset::Right},
                                         {1, "lateraloccipital", ViewPreset::Right},
                                         {1, "frontalpole", ViewPreset::Front},
                                         {1, "precuneus", ViewPreset::Left},
                                         {0, "lateralorbitofrontal", ViewPreset::Bottom}}};
    for (const Case& c : cases) {
        const std::optional<Hemisphere>& hemisphere = hemispheres[static_cast<std::size_t>(c.hemi)];
        if (!hemisphere) {
            continue;
        }
        const std::vector<bool> inLabel = label_mask(hemisphere->annotation, c.label);
        const auto [image, pvm] = render_label(*hemisphere, c.hemi, surfaceType, inLabel, c.preset);
        // The positions as BrainSurface draws them
        BrainSurface drawn;
        drawn.fromSurface(hemisphere->surface);
        const std::vector<bool> expected = rasterise_label(drawn.vertexPositions(), hemisphere->surface.tris(), inLabel, pvm, image.width, image.height);
        const MaskComparison result = compare(red_pixels(image), expected, image.width);
        std::printf("  %s %s %-22s preset %d: IoU %.3f, centroid %.2f px, %d rendered / %d expected pixels\n", surfaceType.c_str(), c.hemi == 0 ? "lh" : "rh",
                    c.label, static_cast<int>(c.preset), result.iou, result.centroidPx, result.rendered, result.expected);
        // A label buried in a sulcus may hardly show; every visible one must match
        if (result.expected > 200) {
            CHECK(result.iou >= kMinIoU);
            CHECK(result.centroidPx <= kMaxCentroidPx);
        }
    }
}

//=============================================================================================================
// View conventions
//=============================================================================================================

/** Where the centroid of a label's vertices projects. */
Eigen::Vector2f label_pixel(const Hemisphere& hemisphere, const std::string& name, const Eigen::Matrix4f& pvm)
{
    const std::vector<bool> inLabel = label_mask(hemisphere.annotation, name);
    Eigen::Vector3f sum = Eigen::Vector3f::Zero();
    int n = 0;
    for (std::size_t v = 0; v < inLabel.size(); ++v) {
        if (inLabel[v]) {
            sum += hemisphere.surface.rr().row(static_cast<Eigen::Index>(v)).transpose();
            ++n;
        }
    }
    return to_pixel(pvm, sum / static_cast<float>(std::max(n, 1)), kWidth, kHeight).head<2>();
}

/**
 * From the left the left hemisphere shows its lateral side with anterior on the left of the image, from the right
 * the right hemisphere shows its lateral side with anterior on the right; superior is up. From above and from below
 * anterior is up, as in MNE-Python's dorsal and ventral views; the left hemisphere is on the left of the image from above
 * and from behind, on the right from below and from the front.
 */
void test_view_conventions(const std::array<std::optional<Hemisphere>, 2>& hemispheres)
{
    for (int hemi = 0; hemi < 2; ++hemi) {
        const Hemisphere& hemisphere = *hemispheres[static_cast<std::size_t>(hemi)];
        const std::vector<bool> none(static_cast<std::size_t>(hemisphere.surface.rr().rows()), false);
        const ViewPreset side = hemi == 0 ? ViewPreset::Left : ViewPreset::Right;
        const ViewPreset other = hemi == 0 ? ViewPreset::Right : ViewPreset::Left;
        const Eigen::Matrix4f pvm = render_label(hemisphere, hemi, "white", none, side).second;
        const Eigen::Vector2f frontal = label_pixel(hemisphere, "rostralmiddlefrontal", pvm);
        const Eigen::Vector2f occipital = label_pixel(hemisphere, "lateraloccipital", pvm);
        const Eigen::Vector2f superior = label_pixel(hemisphere, "superiorparietal", pvm);
        const Eigen::Vector2f inferior = label_pixel(hemisphere, "inferiortemporal", pvm);
        std::printf("  %s from its side: rostral middle frontal at x %.0f, lateral occipital at x %.0f; superior parietal at y %.0f, inferior temporal at y %.0f\n",
                    hemi == 0 ? "lh" : "rh", frontal.x(), occipital.x(), superior.y(), inferior.y());
        CHECK(hemi == 0 ? frontal.x() < occipital.x() - 100.f : frontal.x() > occipital.x() + 100.f);
        CHECK(superior.y() < inferior.y() - 50.f);

        // From the side of the hemisphere its lateral surface faces the camera, the medial one does not
        const auto redCount = [&](const char* label, ViewPreset preset) {
            const std::vector<bool> red = red_pixels(render_label(hemisphere, hemi, "white", label_mask(hemisphere.annotation, label), preset).first);
            return std::count(red.begin(), red.end(), true);
        };
        const auto lateralFromSide = redCount("supramarginal", side);
        const auto medialFromSide = redCount("precuneus", side);
        const auto medialFromOther = redCount("precuneus", other);
        const auto lateralFromOther = redCount("supramarginal", other);
        std::printf("  %s supramarginal %td px from its side, %td px from the other; precuneus %td px from its side, %td px from the other\n", hemi == 0 ? "lh" : "rh",
                    lateralFromSide, lateralFromOther, medialFromSide, medialFromOther);
        CHECK(lateralFromSide > 1000 && lateralFromOther < 50);
        CHECK(medialFromOther > 1000 && medialFromSide < 50);

        // From above and from below anterior is up (MNE-Python's dorsal and ventral views); from the front superior is up
        const Eigen::Matrix4f top = render_label(hemisphere, hemi, "white", none, ViewPreset::Top).second;
        std::printf("  %s from above: rostral middle frontal at y %.0f, lateral occipital at y %.0f\n", hemi == 0 ? "lh" : "rh",
                    label_pixel(hemisphere, "rostralmiddlefrontal", top).y(), label_pixel(hemisphere, "lateraloccipital", top).y());
        CHECK(label_pixel(hemisphere, "rostralmiddlefrontal", top).y() < label_pixel(hemisphere, "lateraloccipital", top).y() - 100.f);
        const Eigen::Matrix4f bottom = render_label(hemisphere, hemi, "white", none, ViewPreset::Bottom).second;
        CHECK(label_pixel(hemisphere, "rostralmiddlefrontal", bottom).y() < label_pixel(hemisphere, "lateraloccipital", bottom).y() - 100.f);
        const Eigen::Matrix4f front = render_label(hemisphere, hemi, "white", none, ViewPreset::Front).second;
        CHECK(label_pixel(hemisphere, "superiorfrontal", front).y() < label_pixel(hemisphere, "inferiortemporal", front).y() - 50.f);
    }

    // The cameras of MNE-Python's dorsal and ventral views (mne.viz.Brain.show_view, _set_3d_view): azimuth 180, elevation
    // 0 or 180 put the camera on +z or -z, and with an elevation within 5 degrees of the poles the view up is +y
    OrbitCamera reference;
    reference.set_scene_size(0.2f);
    for (const auto& [preset, eye] : {std::pair{ViewPreset::Top, Eigen::Vector3f(0.f, 0.f, 1.f)}, std::pair{ViewPreset::Bottom, Eigen::Vector3f(0.f, 0.f, -1.f)}}) {
        PaneCamera pane;
        pane.preset = static_cast<int>(preset);
        const CameraMatrices matrices = reference.pane_view(pane, 1.f);
        std::printf("  preset %d: eye direction (%.3f, %.3f, %.3f), up (%.3f, %.3f, %.3f)\n", static_cast<int>(preset), matrices.eye.normalized().x(),
                    matrices.eye.normalized().y(), matrices.eye.normalized().z(), matrices.up.x(), matrices.up.y(), matrices.up.z());
        CHECK(matrices.eye.normalized().isApprox(eye, 1e-5f));
        CHECK(matrices.up.isApprox(Eigen::Vector3f::UnitY(), 1e-5f));
    }

    // Both hemispheres in one camera: no view is mirrored, so with anterior up the left hemisphere is on the left from
    // above and on the right from below; facing the subject (front) it is on the right, from behind on the left
    const auto lhCenter = Eigen::Vector3f(hemispheres[0]->surface.rr().colwise().mean().transpose());
    const auto rhCenter = Eigen::Vector3f(hemispheres[1]->surface.rr().colwise().mean().transpose());
    for (const auto& [preset, lhOnLeft] : {std::pair{ViewPreset::Front, false}, std::pair{ViewPreset::Top, true}, std::pair{ViewPreset::Bottom, false}, std::pair{ViewPreset::Back, true}}) {
        OrbitCamera camera;
        camera.set_scene_center(0.5f * (lhCenter + rhCenter));
        camera.set_scene_size(0.2f);
        PaneCamera pane;
        pane.preset = static_cast<int>(preset);
        const Eigen::Matrix4f pvm = camera.pane_view(pane, static_cast<float>(kWidth) / static_cast<float>(kHeight)).pvm();
        const float lhX = to_pixel(pvm, lhCenter, kWidth, kHeight).x();
        const float rhX = to_pixel(pvm, rhCenter, kWidth, kHeight).x();
        std::printf("  preset %d: lh at x %.0f, rh at x %.0f\n", static_cast<int>(preset), lhX, rhX);
        CHECK(lhOnLeft ? lhX < rhX : lhX > rhX);
    }
}

//=============================================================================================================
// Source estimates: SourceEstimateOverlay and BrainSceneView
//=============================================================================================================

/** The sources of a decimated source space: every kSourceStep-th vertex. */
std::vector<int> decimated_sources(std::size_t vertexCount)
{
    std::vector<int> sources;
    sources.reserve(vertexCount / kSourceStep + 1);
    for (int v = 0; v < static_cast<int>(vertexCount); v += kSourceStep) {
        sources.push_back(v);
    }
    return sources;
}

/** A source estimate of two samples: 0, then 1 on the sources in the label and 0 on the others. */
SourceEstimate label_estimate(const std::vector<int>& sources, const std::vector<bool>& inLabel)
{
    SourceEstimate stc;
    stc.vertices = Eigen::Map<const Eigen::VectorXi>(sources.data(), static_cast<Eigen::Index>(sources.size()));
    stc.data = Eigen::MatrixXd::Zero(static_cast<Eigen::Index>(sources.size()), 2);
    for (std::size_t k = 0; k < sources.size(); ++k) {
        stc.data(static_cast<Eigen::Index>(k), 1) = inLabel[static_cast<std::size_t>(sources[k])] ? 1.0 : 0.0;
    }
    stc.tmin = 0.f;
    stc.tstep = 0.01f;
    stc.times = Eigen::RowVectorXf::LinSpaced(2, 0.f, 0.01f);
    return stc;
}

/**
 * For every vertex whether its geodesically nearest source (Dijkstra over the edges of the surface) lies in the
 * label: the patches a value on the sources covers, independently of how the overlay interpolates.
 */
std::vector<bool> nearest_source_in_label(const FreeSurferSurface& surface, const std::vector<int>& sources, const std::vector<bool>& inLabel)
{
    const auto count = static_cast<std::size_t>(surface.rr().rows());
    std::vector<std::vector<int>> neighbours(count);
    for (Eigen::Index t = 0; t < surface.tris().rows(); ++t) {
        for (int k = 0; k < 3; ++k) {
            const int a = surface.tris()(t, k);
            const int b = surface.tris()(t, (k + 1) % 3);
            neighbours[static_cast<std::size_t>(a)].push_back(b);
            neighbours[static_cast<std::size_t>(b)].push_back(a);
        }
    }
    std::vector<float> distance(count, std::numeric_limits<float>::max());
    std::vector<int> owner(count, -1);
    using Entry = std::pair<float, int>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
    for (const int source : sources) {
        distance[static_cast<std::size_t>(source)] = 0.f;
        owner[static_cast<std::size_t>(source)] = source;
        queue.emplace(0.f, source);
    }
    while (!queue.empty()) {
        const auto [d, v] = queue.top();
        queue.pop();
        if (d > distance[static_cast<std::size_t>(v)]) {
            continue;
        }
        for (const int w : neighbours[static_cast<std::size_t>(v)]) {
            const float next = d + (surface.rr().row(v) - surface.rr().row(w)).norm();
            if (next < distance[static_cast<std::size_t>(w)]) {
                distance[static_cast<std::size_t>(w)] = next;
                owner[static_cast<std::size_t>(w)] = owner[static_cast<std::size_t>(v)];
                queue.emplace(next, w);
            }
        }
    }
    std::vector<bool> result(count, false);
    for (std::size_t v = 0; v < count; ++v) {
        result[v] = owner[v] >= 0 && inLabel[static_cast<std::size_t>(owner[v])];
    }
    return result;
}

/** The vertices the source estimate colours: those whose colour is not the grey of the cortex. */
std::vector<bool> coloured_vertices(const BrainSurface& surface)
{
    const GPUStream stream = surface.colorStream();
    const auto* colors = static_cast<const std::uint32_t*>(stream.data);
    std::vector<bool> coloured(surface.vertexCount(), false);
    for (std::size_t v = 0; v < coloured.size(); ++v) {
        const int r = static_cast<int>(colors[v] & 0xFFu);
        const int b = static_cast<int>((colors[v] >> 16) & 0xFFu);
        coloured[v] = r - b > 60;
    }
    return coloured;
}

double vertex_iou(const std::vector<bool>& a, const std::vector<bool>& b)
{
    int both = 0;
    int any = 0;
    for (std::size_t v = 0; v < a.size(); ++v) {
        both += a[v] && b[v] ? 1 : 0;
        any += a[v] || b[v] ? 1 : 0;
    }
    return any > 0 ? static_cast<double>(both) / static_cast<double>(any) : 0.0;
}

/** The mean position of the vertices of a mask, weighted by nothing. */
Eigen::Vector3f mean_position(const Eigen::MatrixX3f& positions, const std::vector<bool>& mask)
{
    Eigen::Vector3f sum = Eigen::Vector3f::Zero();
    int n = 0;
    for (std::size_t v = 0; v < mask.size(); ++v) {
        if (mask[v]) {
            sum += positions.row(static_cast<Eigen::Index>(v)).transpose();
            ++n;
        }
    }
    return sum / static_cast<float>(std::max(n, 1));
}

/** The pixels a source estimate colours with the hot colour map: red well above blue. */
std::vector<bool> hot_pixels(const Image& image)
{
    std::vector<bool> hot(static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height), false);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = image.pixel(x, y);
            hot[static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)] = c.r - c.b > 60;
        }
    }
    return hot;
}

/** A snapshot of one surface as it is, coloured by its source estimate colours, and its camera matrices. */
std::pair<Image, Eigen::Matrix4f> render_surface(const std::shared_ptr<BrainSurface>& brain, int hemi, ViewPreset preset)
{
    BrainSnapshot snapshot;
    snapshot.set_surface(std::string(hemi == 0 ? "lh" : "rh") + "_white", brain);
    snapshot.view().surfaceType = "white";
    snapshot.view().overlayMode = ModeSourceEstimate;
    snapshot.view().preset = static_cast<int>(preset);
    snapshot.view().zoom = 3.f;
    snapshot.set_background(Color::white());
    Image image = snapshot.render(kWidth, kHeight);
    return {std::move(image), snapshot.camera().pane_view(snapshot.view(), static_cast<float>(kWidth) / static_cast<float>(kHeight)).pvm()};
}

/**
 * The overlay spreads the value of a source estimate over the surface: a value on one source colours the source and
 * a patch centred on it, and the patch is drawn where the source projects. A value on the sources of a label colours
 * a region centred on the patches of those sources (the vertices nearest to them), drawn where they project.
 */
void test_overlay(const Hemisphere& hemisphere, int hemi, const char* label, ViewPreset preset)
{
    const std::vector<bool> inLabel = label_mask(hemisphere.annotation, label);
    const std::vector<int> sources = decimated_sources(inLabel.size());
    auto brain = std::make_shared<BrainSurface>();
    brain->fromSurface(hemisphere.surface);
    brain->setHemi(hemi);
    brain->setTissueType(BrainSurface::TissueBrain);
    const Eigen::MatrixX3f positions = brain->vertexPositions();
    SourceEstimateOverlay overlay;
    overlay.setStcData(label_estimate(sources, inLabel), hemi);
    overlay.computeInterpolationMatrix(brain.get(), hemi, 0.05);

    // One source: the source of the label nearest to the centroid of the label
    const Eigen::Vector3f labelCenter = mean_position(positions, inLabel);
    int source = -1;
    for (const int s : sources) {
        if (inLabel[static_cast<std::size_t>(s)] && (source < 0 || (positions.row(s).transpose() - labelCenter).norm() < (positions.row(source).transpose() - labelCenter).norm())) {
            source = s;
        }
    }
    std::vector<bool> only(inLabel.size(), false);
    only[static_cast<std::size_t>(source)] = true;
    overlay.setStcData(label_estimate(sources, only), hemi);
    // Up to 2, so the source itself is drawn red, not in the white of the top of the colour map
    overlay.setThresholds(0.0f, 0.25f, 2.0f);
    overlay.applyToSurface(brain.get(), 1);
    const std::vector<bool> patch = coloured_vertices(*brain);
    const Eigen::Vector3f sourcePosition = positions.row(source).transpose();
    const float patchOffsetMm = 1000.f * (mean_position(positions, patch) - sourcePosition).norm();
    const auto [onePatch, pvmOne] = render_surface(brain, hemi, preset);
    const Eigen::Vector2d drawnPatch = centroid(hot_pixels(onePatch), onePatch.width);
    const Eigen::Vector2d sourcePixel = to_pixel(pvmOne, sourcePosition, onePatch.width, onePatch.height).head<2>().cast<double>();
    const double patchOffsetPx = (drawnPatch - sourcePixel).norm();

    // The label
    overlay.setStcData(label_estimate(sources, inLabel), hemi);
    overlay.setThresholds(0.49f, 0.5f, 1.0f);
    overlay.applyToSurface(brain.get(), 1);
    const std::vector<bool> coloured = coloured_vertices(*brain);
    const std::vector<bool> patches = nearest_source_in_label(hemisphere.surface, sources, inLabel);
    const float labelOffsetMm = 1000.f * (mean_position(positions, coloured) - mean_position(positions, patches)).norm();
    const auto [image, pvm] = render_surface(brain, hemi, preset);
    const std::vector<bool> hot = hot_pixels(image);
    const MaskComparison drawn = compare(hot, rasterise_label(positions, hemisphere.surface.tris(), coloured, pvm, image.width, image.height), image.width);
    const MaskComparison anatomy = compare(hot, rasterise_label(positions, hemisphere.surface.tris(), patches, pvm, image.width, image.height), image.width);
    std::printf("  %s %s: one source colours %d vertices centred %.2f mm from it, drawn %.2f px from it; the label's sources colour %d vertices "
                "centred %.2f mm from their patches (IoU %.2f), drawn with IoU %.3f (%.2f px) as coloured, %.2f px from the patches\n",
                hemi == 0 ? "lh" : "rh", label, static_cast<int>(std::count(patch.begin(), patch.end(), true)), patchOffsetMm, patchOffsetPx,
                static_cast<int>(std::count(coloured.begin(), coloured.end(), true)), labelOffsetMm, vertex_iou(coloured, patches), drawn.iou, drawn.centroidPx,
                anatomy.centroidPx);
    CHECK(patch[static_cast<std::size_t>(source)]);
    CHECK(patchOffsetMm <= 2.0f);
    // A source in a sulcus is hidden from the camera and draws no pixel
    CHECK(std::isnan(patchOffsetPx) || patchOffsetPx <= 3.0);
    CHECK(labelOffsetMm <= 3.0f);
    CHECK(drawn.iou >= kMinIoUGraded && drawn.centroidPx <= kMaxCentroidPx);
}

/** Tasks handed over from the loading thread of the brain view, run when the test pumps them. */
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

/**
 * The brain view loads a source estimate of both hemispheres from STC files, active in one label, and draws the
 * vertices it colours where an independent rasteriser puts them for the camera of its single view, set to the
 * preset from the side of the hemisphere.
 */
void test_scene_view(const std::array<std::optional<Hemisphere>, 2>& hemispheres, const std::filesystem::path& scratch)
{
    struct Case
    {
        int hemi;
        const char* label;
    };
    for (const Case c : {Case{0, "superiortemporal"}, Case{1, "lateraloccipital"}}) {
        const Hemisphere& hemisphere = *hemispheres[static_cast<std::size_t>(c.hemi)];
        TaskQueue queue;
        BrainSceneTree tree;
        BrainSceneView view(queue.dispatcher());
        view.setTree(&tree);
        view.resize(RenderSurfaceSize{.width = kWidth, .height = kHeight, .pixel_width = kWidth, .pixel_height = kHeight, .device_pixel_ratio = 1.0});
        for (int hemi = 0; hemi < 2; ++hemi) {
            tree.addSurface("sample", hemi == 0 ? "lh" : "rh", "white", hemispheres[static_cast<std::size_t>(hemi)]->surface);
        }
        view.setActiveSurface("white");
        view.setHemiVisible(1 - c.hemi, false);

        // An estimate of the hemisphere in view only: the interpolation matrix of a hemisphere, with its sources
        // every 30 vertices and a cancel distance of 5 cm, holds about 50 million weights, and two of them would
        // take the test above 1.5 GB
        std::array<std::filesystem::path, 2> files;
        const Hemisphere& h = *hemispheres[static_cast<std::size_t>(c.hemi)];
        const std::vector<bool> active = label_mask(h.annotation, c.label);
        files[static_cast<std::size_t>(c.hemi)] = scratch / (std::string(c.label) + (c.hemi == 0 ? "-lh.stc" : "-rh.stc"));
        CHECK(label_estimate(decimated_sources(active.size()), active).write(files[static_cast<std::size_t>(c.hemi)]).has_value());
        int loaded = -1;
        view.callbacks().source_estimate_loaded = [&loaded](int numTimePoints) {
            loaded = numTimePoints;
        };
        CHECK(view.loadSourceEstimate(files[0], files[1]));
        for (int wait = 0; wait < 6000 && loaded < 0; ++wait) {
            if (!queue.pump()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }
        CHECK(loaded == 2);
        view.setSourceThresholds(0.49f, 0.5f, 1.0f);
        view.setTimePoint(1);

        // The single view from the side of the hemisphere, around its centre
        const Eigen::Vector3f center = hemisphere.surface.rr().colwise().mean().transpose();
        const ViewPreset side = c.hemi == 0 ? ViewPreset::Left : ViewPreset::Right;
        const Eigen::Quaternionf rotation = view_preset_rotation(static_cast<int>(side)) * perspective_preset_rotation().conjugate();
        view.setCameraFocusOverride(center, 0.12f);
        view.setInitialCameraRotation(rotation);
        const Image image = view.snapshot(kWidth, kHeight);
        OrbitCamera camera;
        camera.set_scene_center(center);
        camera.set_scene_size(0.12f);
        const Eigen::Matrix4f pvm = camera.single_view(rotation, view.zoomForTarget(-1), static_cast<float>(kWidth) / static_cast<float>(kHeight)).pvm();

        const auto surface = view.surfaces().find(std::string(c.hemi == 0 ? "lh" : "rh") + "_white");
        CHECK(surface != view.surfaces().end());
        if (surface == view.surfaces().end()) {
            continue;
        }
        const std::vector<bool> coloured = coloured_vertices(*surface->second);
        const std::vector<bool> inLabel = label_mask(hemisphere.annotation, c.label);
        const Eigen::MatrixX3f positions = surface->second->vertexPositions();
        const float offsetMm = 1000.f * (mean_position(positions, coloured) - mean_position(positions, inLabel)).norm();
        const MaskComparison drawn = compare(hot_pixels(image), rasterise_label(positions, hemisphere.surface.tris(), coloured, pvm, image.width, image.height), image.width);
        std::printf("  %s %s: %d coloured vertices centred %.2f mm from the label, drawn with IoU %.3f (%.2f px)\n", c.hemi == 0 ? "lh" : "rh", c.label,
                    static_cast<int>(std::count(coloured.begin(), coloured.end(), true)), offsetMm, drawn.iou, drawn.centroidPx);
        CHECK(offsetMm <= 3.0f);
        CHECK(drawn.iou >= kMinIoUGraded && drawn.centroidPx <= kMaxCentroidPx);
    }
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const std::filesystem::path data = data_root() / "mne-cpp-test-data";
    std::array<std::optional<Hemisphere>, 2> white;
    for (int hemi = 0; hemi < 2; ++hemi) {
        const std::string h = hemi == 0 ? "lh" : "rh";
        white[static_cast<std::size_t>(hemi)] = load_hemisphere(data / "subjects/sample/surf" / (h + ".white"), data / "subjects/sample/label" / (h + ".aparc.annot"));
    }
    if (!white[0] || !white[1]) {
        std::fprintf(stderr, "the white surfaces and aparc annotations of mne-cpp-test-data are missing in %s\n", data.string().c_str());
        return 1;
    }
    std::printf("BrainSnapshot, white surfaces:\n");
    test_snapshot_labels("white", white);
    std::printf("View conventions:\n");
    test_view_conventions(white);
    std::printf("SourceEstimateOverlay:\n");
    test_overlay(*white[0], 0, "superiortemporal", ViewPreset::Left);
    test_overlay(*white[1], 1, "lateraloccipital", ViewPreset::Right);
    test_overlay(*white[0], 0, "precuneus", ViewPreset::Right);
    std::printf("BrainSceneView:\n");
    const std::filesystem::path scratch = std::filesystem::temp_directory_path() / ("test_viz_brain_placement_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(scratch);
    test_scene_view(white, scratch);
    std::error_code removed;
    std::filesystem::remove_all(scratch, removed);

    if (const std::optional<std::filesystem::path> subjects = sample_subjects()) {
        for (const char* type : {"pial", "inflated"}) {
            std::array<std::optional<Hemisphere>, 2> hemispheres;
            for (int hemi = 0; hemi < 2; ++hemi) {
                const std::string h = hemi == 0 ? "lh" : "rh";
                hemispheres[static_cast<std::size_t>(hemi)] =
                    load_hemisphere(*subjects / "sample/surf" / (h + "." + type), *subjects / "sample/label" / (h + ".aparc.annot"));
            }
            std::printf("BrainSnapshot, %s surfaces:\n", type);
            test_snapshot_labels(type, hemispheres);
        }
    } else {
        std::printf("SKIP pial and inflated surfaces: the MNE sample data set is not installed\n");
    }

    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
