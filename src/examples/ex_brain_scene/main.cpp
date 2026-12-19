//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    3D scene data of the brain view: sensor-to-surface interpolation, electrodes, MRI slices, video overlay and layers,
 *           and the multimodal scene of MNE Analyze in a window of either backend.
 *
 * Runs without a GPU: it exercises the CPU side that feeds the renderer. With --show qt or --show sdl it opens the
 * multimodal scene of MNE Analyze - the orthogonal slices of an MRI volume, intracranial electrodes, a video overlay
 * and picking - in the toolkit-free brain scene view (BrainSceneView), hosted by a Qt RenderSurfaceView or an SDL
 * window; --frames N closes it after N frames, --png PATH writes a snapshot of it.
 * Geodesic distances on a 4 x 4 grid equal scipy.sparse.csgraph.dijkstra
 * (Manhattan distances); everything else is a closed form. Exits non-zero on
 * any mismatch. With MNE_CPP_FIGURE_DIR set, the interpolated grid with its
 * sensors, the sEEG lead with the picking ray and the MRI slice are rendered on
 * the CPU (BrainSnapshot) and written as a figure.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

#include <mne/base/base.h>
#include <mne/channels/channels.h>
#include <mne/connectivity/connectivity.h>
#include <mne/inv/inv.h>
#include <mne/mri/mri.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

/** @return Whether a picture shows more than its black background. */
bool any_of_rgb(const Image& image)
{
    for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4) {
        if (image.rgba[i] > 16 || image.rgba[i + 1] > 16 || image.rgba[i + 2] > 16) {
            return true;
        }
    }
    return false;
}


//=============================================================================================================
/**
 * Renders the example's scene data, each in a pane of its own, and writes them as a figure: the 4 x 4 grid
 * coloured by the interpolated values with the two sensors above it, the sEEG lead with the selected contact
 * and the ray that picks it, and the axial MRI slice.
 *
 * @param[in] vertices    Grid vertices, one grid unit per row.
 * @param[in] values      Interpolated value per vertex.
 * @param[in] sensors     Sensor positions in grid units.
 * @param[in] sensorValues Value of each sensor.
 * @param[in] electrodes  The lead.
 * @param[in] rayOrigin   Origin of the picking ray, in metres.
 * @param[in] slice       The axial MRI slice.
 */
void writeSceneFigure(const MatrixX3f& vertices, const VectorXf& values, const MatrixX3f& sensors, const Vector2f& sensorValues,
                      const ElectrodeObject& electrodes, const Vector3f& rayOrigin, const MRISliceObject& slice)
{
    constexpr float kUnit = 0.01f; // one grid unit drawn as 1 cm
    const float low = sensorValues.minCoeff();
    const float range = std::max(sensorValues.maxCoeff() - low, 1e-6f);
    const auto colorOf = [&](float value) {
        return map_color(Colormap::Viridis, std::clamp((value - low) / range, 0.0f, 1.0f));
    };

    // The grid, two triangles per cell, coloured by the interpolated values
    MatrixX3i triangles(18, 3);
    int t = 0;
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) {
            const int v = 4 * j + i;
            triangles.row(t++) << v, v + 1, v + 5;
            triangles.row(t++) << v, v + 5, v + 4;
        }
    }
    auto grid = std::make_shared<BrainSurface>();
    grid->createFromData(vertices * kUnit, triangles, Color{180, 180, 180});
    grid->setHemi(0);
    std::vector<std::uint32_t> colors(static_cast<std::size_t>(values.size()));
    for (Index v = 0; v < values.size(); ++v) {
        colors[static_cast<std::size_t>(v)] = pack_abgr(colorOf(values(v)).r, colorOf(values(v)).g, colorOf(values(v)).b);
    }
    grid->applySourceEstimateColors(colors);

    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    const Color text{51, 51, 51};
    constexpr double kSize = 400.0;
    constexpr double kTitle = 30.0;
    Canvas canvas(3 * kSize, kTitle + kSize, Color::white());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    const auto drawPane = [&](BrainSnapshot& snapshot, int pane, const std::string& title) {
        const auto image = std::make_shared<const Image>(snapshot.render(static_cast<int>(kSize), static_cast<int>(kSize), 2.0));
        const double left = pane * kSize;
        canvas.draw_image(Rect{left, kTitle, kSize, kSize}, image, true);
        canvas.set_pen(text);
        canvas.draw_text(Rect{left, 0.0, kSize, kTitle}, Align::HCenter | Align::VCenter, title);
    };

    BrainSnapshot interpolation;
    interpolation.set_surface("lh_pial", grid);
    for (Index s = 0; s < sensors.rows(); ++s) {
        const Vector3f position = sensors.row(s).transpose() * kUnit;
        interpolation.set_surface(std::format("dig_extra_sensor_{}", s), MeshFactory::createSphere(position, 0.0015f, colorOf(sensorValues(s)), 3));
        interpolation.set_surface(std::format("dig_extra_link_{}", s), MeshFactory::createCylinder(position, Vector3f(position.x(), position.y(), 0.0f), 0.0002f, Color{90, 90, 90}));
    }
    interpolation.view().overlayMode = ModeSourceEstimate;
    interpolation.view().visibility.dig = interpolation.view().visibility.digExtra = true;
    interpolation.view().preset = static_cast<int>(ViewPreset::Perspective);
    interpolation.set_camera(Vector3f(0.015f, 0.015f, 0.002f), 0.045f);
    interpolation.set_background(Color::white());
    drawPane(interpolation, 0, std::format("interpolation from {:g} to {:g} (sensors)", sensorValues(0), sensorValues(1)));

    BrainSnapshot lead;
    lead.scene().electrodes = &electrodes;
    lead.set_surface("dig_extra_ray", MeshFactory::createCylinder(Vector3f(rayOrigin.x(), rayOrigin.y(), 0.02f), Vector3f(rayOrigin.x(), rayOrigin.y(), 0.0035f), 0.0002f, Color{230, 120, 20}));
    lead.view().visibility.dig = lead.view().visibility.digExtra = true;
    lead.view().preset = static_cast<int>(ViewPreset::Front);
    const Vector3f leadCenter = 0.5f * (electrodes.boundingBoxMin() + electrodes.boundingBoxMax());
    lead.set_camera(Vector3f(leadCenter.x(), leadCenter.y(), leadCenter.z() + 0.006f), 0.03f);
    lead.set_background(Color::white());
    drawPane(lead, 1, std::format("sEEG lead, the ray picks {}", electrodes.selectedContact()));

    // The slice as a brain view draws it, opaque
    BrainSliceLayer layer;
    layer.image = BrainTextureView{&slice.image(), slice.revision()};
    layer.quad = slice.quad();
    layer.opacity = 1.0f;
    layer.window_center = slice.windowCenter();
    layer.window_width = slice.windowWidth();
    BrainSnapshot mri;
    mri.scene().slices.push_back(layer);
    mri.view().preset = static_cast<int>(ViewPreset::Perspective);
    mri.set_camera(Vector3f::Zero(), 0.26f);
    mri.set_background(Color::black()); // as in the brain view; the slice is see-through where it is dark
    drawPane(mri, 2, "axial MRI slice at z = 0 mm");

    FigureWriter::save(canvas.take(), "scene_data",
                       std::format("Left: the 4 x 4 grid coloured by the values interpolated from the two sensors above vertices 0 and 15 (vertex 5 = {:g}); "
                                   "middle: the 4-contact sEEG lead with {} selected by the ray cast down through it; right: the axial slice of the "
                                   "phantom volume, spanning -128 to 128 mm.",
                                   values(5), electrodes.selectedContact()));
}

//=============================================================================================================
/**
 * @return A phantom MRI volume of 128^3 voxels of 2 mm around the origin: head, brain and two ventricles as
 * ellipsoids of 8-bit grey values.
 */
std::unique_ptr<MRIVolume> phantomVolume()
{
    constexpr int kSize = 128;
    auto volume = std::make_unique<MRIVolume>();
    volume->version = MRI_MGH_VERSION;
    volume->width = kSize;
    volume->height = kSize;
    volume->depth = kSize;
    volume->nframes = 1;
    volume->xsize = 2.0f;
    volume->ysize = 2.0f;
    volume->zsize = 2.0f;
    volume->slices.resize(kSize);
    // Grey value and semi-axes in voxels; the ventricles sit left and right of the centre
    struct Ellipsoid
    {
        unsigned char grey;
        float x;
        float rx;
        float ry;
        float rz;
    };
    constexpr std::array<Ellipsoid, 4> kParts = {Ellipsoid{90, 64.0f, 50.0f, 60.0f, 56.0f}, Ellipsoid{170, 64.0f, 43.0f, 53.0f, 48.0f},
                                                 Ellipsoid{40, 56.0f, 4.0f, 15.0f, 8.0f}, Ellipsoid{40, 72.0f, 4.0f, 15.0f, 8.0f}};
    for (int z = 0; z < kSize; ++z) {
        MRISlice& slice = volume->slices[static_cast<std::size_t>(z)];
        slice.width = kSize;
        slice.height = kSize;
        slice.pixelFormat = FIFFV_MRI_PIXEL_BYTE;
        slice.pixels.assign(static_cast<std::size_t>(kSize) * kSize, 0);
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                for (const Ellipsoid& part : kParts) {
                    const float dx = (static_cast<float>(x) - part.x) / part.rx;
                    const float dy = (static_cast<float>(y) - 64.0f) / part.ry;
                    const float dz = (static_cast<float>(z) - 64.0f) / part.rz;
                    if (dx * dx + dy * dy + dz * dz <= 1.0f) {
                        slice.pixels[static_cast<std::size_t>(y) * kSize + static_cast<std::size_t>(x)] = part.grey;
                    }
                }
            }
        }
    }
    return volume;
}

//=============================================================================================================
/**
 * @return Intracranial electrodes around the phantom: two sEEG depth leads through the brain and an ECoG grid on it.
 */
IEEGImplantation phantomElectrodes()
{
    std::vector<IEEGContact> contacts;
    for (int k = 0; k < 8; ++k) {
        const float step = 0.005f * static_cast<float>(k);
        IEEGContact left;
        left.name = "LA" + std::to_string(k + 1);
        left.position = Vector3f(-0.06f + step, 0.01f, 0.02f);
        IEEGContact right;
        right.name = "RH" + std::to_string(k + 1);
        right.position = Vector3f(0.06f - step, -0.02f, 0.0f);
        contacts.push_back(left);
        contacts.push_back(right);
    }
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            IEEGContact grid;
            grid.name = "G" + std::to_string(4 * row + column + 1);
            grid.position = Vector3f(-0.015f + 0.01f * static_cast<float>(column), -0.015f + 0.01f * static_cast<float>(row), 0.1f);
            contacts.push_back(grid);
        }
    }
    return IEEGImplantation(contacts);
}

//=============================================================================================================
/**
 * @param[in] width    Width in pixels.
 * @param[in] height   Height in pixels.
 *
 * @return A synthetic camera frame: a warm gradient with a grid, standing in for an operating-room video.
 */
Image videoFrame(int width, int height)
{
    Image frame = Image::transparent(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const bool line = x % 16 == 0 || y % 16 == 0;
            const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4;
            frame.rgba[i] = line ? 255 : static_cast<std::uint8_t>(150 + (105 * x) / width);
            frame.rgba[i + 1] = line ? 255 : static_cast<std::uint8_t>(90 + (80 * y) / height);
            frame.rgba[i + 2] = line ? 255 : 70;
            frame.rgba[i + 3] = 255;
        }
    }
    return frame;
}

//=============================================================================================================
/**
 * Shows the multimodal scene of MNE Analyze in a window of one backend.
 *
 * @param[in] backend   "qt" or "sdl".
 * @param[in] frames    Frames to draw before closing; -1 to run until the window closes.
 * @param[in] png       Snapshot file to write; empty for none.
 *
 * @return The exit code.
 */
int showMultimodalScene(const std::string& backend, int frames, const std::filesystem::path& png)
{
    //! [brain_scene_view_window_usage]
    // The multimodal scene of MNE Analyze: the slices of an MRI volume, intracranial electrodes and a video overlay
    const std::unique_ptr<MRIVolume> volume = phantomVolume();
    const std::vector<MRISliceObject> slices = MRISliceObject::orthogonal(*volume, Vector3f::Zero());
    ElectrodeObject electrodes;
    electrodes.setImplantation(phantomElectrodes());

    BrainSceneView view; // nothing loads on a worker here; a view that streams takes the host's dispatcher
    for (std::size_t i = 0; i < slices.size(); ++i) {
        view.setSlice(static_cast<int>(i), &slices[i]);
    }
    view.setElectrodes(&electrodes);
    view.setVideoOverlayEnabled(true);
    view.setVideoOverlayFocusPosition(Vector3f(0.1f, 0.02f, 0.07f));
    view.setVideoOverlaySize(0.07f);
    view.pushVideoOverlayFrame(videoFrame(160, 120));
    view.setCameraFocusOverride(Vector3f::Zero(), 0.26f);
    view.callbacks().picked = [](const PickResult& pick) {
        std::println("picked {}: {}", static_cast<int>(pick.kind), pick.label);
    };
    //! [brain_scene_view_window_usage]
    if (!png.empty()) {
        // The same frame in software, as the documentation shows it
        if (!view.savePng(png, 960, 640)) {
            std::println(stderr, "Cannot write {}", png.string());
            return EXIT_FAILURE;
        }
        std::println("Wrote {}", png.string());
    }
    return backend.empty() ? EXIT_SUCCESS : show_brain_scene(backend.c_str(), view, frames);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    std::string backend;
    int frames = -1;
    std::filesystem::path png;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "--show" && i + 1 < args.size()) {
            backend = args[++i];
        } else if (arg == "--frames" && i + 1 < args.size()) {
            frames = mne::to_int(args[++i]).value_or(0);
        } else if (arg == "--png" && i + 1 < args.size()) {
            png = args[++i];
        }
    }
    if (!backend.empty() || !png.empty()) {
        return showMultimodalScene(backend, frames, png);
    }
    bool ok = true;

    // 4 x 4 vertex grid with 1 mm spacing, 4-connected; vertex v = 4 * row + column
    MatrixX3f vertices(16, 3);
    std::vector<VectorXi> neighbors(16);
    for (int v = 0; v < 16; ++v) {
        const int i = v % 4;
        const int j = v / 4;
        vertices.row(v) << static_cast<float>(i), static_cast<float>(j), 0.0f;
        std::vector<int> nb;
        if (i > 0)
            nb.push_back(v - 1);
        if (i < 3)
            nb.push_back(v + 1);
        if (j > 0)
            nb.push_back(v - 4);
        if (j < 3)
            nb.push_back(v + 4);
        neighbors[v] = Map<VectorXi>(nb.data(), static_cast<Index>(nb.size()));
    }

    //! [geometry_info_usage]
    MatrixX3f sensors(2, 3);
    sensors << -0.2f, 0.1f, 0.5f, // above vertex 0
        3.1f, 2.9f, 0.4f;         // above vertex 15
    // Sensors and mesh in one coordinate frame; sensors of another frame are an error, not a wrong projection
    std::vector<VertexIndex> projected = GeometryInfo::projectSensors(PositionSet(vertices, FIFFV_COORD_MRI), PositionSet(sensors, FIFFV_COORD_MRI)).value(); // nearest vertex per sensor
    std::shared_ptr<MatrixXd> distances = GeometryInfo::scdc(vertices, neighbors, projected);                                                                 // geodesic: n_vertices x n_sensors
    //! [geometry_info_usage]
    // scipy.sparse.csgraph.dijkstra on the same graph: Manhattan distances to vertices 0 and 15
    ok &= expect(projected == std::vector<VertexIndex>{VertexIndex(0), VertexIndex(15)} && distances->rows() == 16 && (*distances)(5, 0) == 2.0 && (*distances)(5, 1) == 4.0 && (*distances)(3, 0) == 3.0 && (*distances)(3, 1) == 3.0,
                 "GeometryInfo projects the sensors onto vertices 0 and 15; geodesic distances match scipy");

    //! [interpolation_usage]
    std::shared_ptr<SparseMatrix<float>> weights = MeshInterpolation::createInterpolationMat(projected, distances, MeshInterpolation::linear); // inverse-distance weights
    const VectorXf atVertices = MeshInterpolation::interpolateSignal(*weights, Vector2f(1.0f, 4.0f));                                          // one value per sensor
    //! [interpolation_usage]
    // vertex 5: weights 1/2 and 1/4, normalised to 2/3 and 1/3 -> 1 * 2/3 + 4 * 1/3 = 2; vertex 3 is equidistant -> 2.5
    ok &= expect(std::fabs(atVertices(0) - 1.0f) < 1e-6f && std::fabs(atVertices(15) - 4.0f) < 1e-6f && std::fabs(atVertices(5) - 2.0f) < 1e-6f && std::fabs(atVertices(3) - 2.5f) < 1e-6f,
                 std::format("MeshInterpolation: sensors kept, vertex 5 = {:g}, vertex 3 = {:g}", atVertices(5), atVertices(3)));

    //! [electrode_object_usage]
    std::vector<IEEGContact> shaft(4); // LH1..LH4, 3.5 mm apart: grouped into the sEEG depth lead "LH"
    for (int k = 0; k < 4; ++k) {
        shaft[k].name = "LH" + std::to_string(k + 1);
        shaft[k].position = Eigen::Vector3f(0.010f + 0.0035f * float(k), -0.020f, 0.005f); // surface RAS, metres
    }
    ElectrodeObject electrodes; // a view of the implantation, drawn by BrainSceneView::setElectrodes()
    electrodes.setImplantation(IEEGImplantation(shaft));
    electrodes.selectContact("LH3");
    float contactDistance = 0.0f;
    const int pickedContact = electrodes.intersect(Vector3f(0.017f, -0.020f, 1.0f), Vector3f(0.0f, 0.0f, -1.0f), contactDistance);
    //! [electrode_object_usage]
    ok &= expect(electrodes.totalContactCount() == 4 && electrodes.selectedContact() == "LH3" && electrodes.contactStreams().instanceCount == 4 && electrodes.bodyStreams().instanceCount == 1 && electrodes.contactLabel(pickedContact) == "LH3 (depth lead LH)",
                 "ElectrodeObject: 4 contacts on one shaft, a ray through LH3 picks it");

    //! [slice_object_usage]
    const std::unique_ptr<MRIVolume> volume = phantomVolume();                                  // head, brain and two ventricles in 2 mm voxels
    std::vector<MRISliceObject> slices = MRISliceObject::orthogonal(*volume, Vector3f::Zero()); // axial, coronal, sagittal
    MRISliceObject& slice = slices.front();
    slice.setWindowLevel(0.4f, 0.8f);                        // intensity window, 0 to 1
    const std::array<float, 20> quad = slice.quad();         // 4 corners x (x, y, z, u, v), metres
    const Vector3f centre = slice.voxelAt(Vector3f::Zero()); // the voxel a pick at the origin lands on
    //! [slice_object_usage]
    const auto spans = [&quad](int axis) {
        return std::abs(std::abs(quad[static_cast<std::size_t>(axis)]) - 0.128f) < 1e-5f && std::abs(std::abs(quad[15 + static_cast<std::size_t>(axis)]) - 0.128f) < 1e-5f;
    };
    ok &= expect(slices.size() == 3 && slice.orientation() == SliceOrientation::Axial && spans(0) && spans(1) && std::abs(quad[2]) < 1e-6f && quad[18] == 1.0f &&
                     centre.isApprox(Vector3f::Constant(64.0f)) && slice.windowWidth() == 0.8f,
                 "MRISliceObject: the axial slice through the centre spans [-128, 128] mm in x and y at z = 0");

    //! [video_overlay_usage]
    BrainSceneView videoView; // the video overlay is part of the brain scene; a frame is uploaded once per change
    videoView.setVideoOverlayEnabled(true);
    videoView.setVideoOverlayFocusPosition(Vector3f(0.0f, 0.0f, 0.08f));
    videoView.setVideoOverlaySize(0.05f);
    videoView.pushVideoOverlayFrame(videoFrame(64, 48));
    videoView.pushVideoOverlayFrame(Image{}); // empty frames are ignored
    //! [video_overlay_usage]
    GPUFrameTarget videoTarget;
    videoTarget.pixel_width = 320;
    videoTarget.pixel_height = 240;
    const GPUFrame videoFrameDrawn = videoView.frame(videoTarget);
    const std::size_t videoDraws = videoFrameDrawn.passes.empty() ? 0 : videoFrameDrawn.passes.front().draws.size();
    ok &= expect(videoView.isVideoOverlayEnabled() && videoDraws >= 1 && any_of_rgb(videoView.snapshot(160, 120)),
                 "BrainSceneView draws the video overlay of the first frame and ignores the empty one");

    //! [multimodal_scene_usage]
    SceneState scene; // the layers, time cursor and picks the views share
    scene.registerBoundsFn(SceneLayerKind::Electrode, [](const SceneLayer& layer, Vector3f& bbMin, Vector3f& bbMax) {
        const auto* object = static_cast<const ElectrodeObject*>(layer.payload.get());
        const Eigen::MatrixX3f positions = object->implantation().positions();
        bbMin = positions.colwise().minCoeff().transpose();
        bbMax = positions.colwise().maxCoeff().transpose();
        return true;
    });
    SceneLayer layer;
    layer.id = "seeg_LH";
    layer.kind = SceneLayerKind::Electrode;
    auto payload = std::make_shared<ElectrodeObject>();
    payload->setImplantation(electrodes.implantation());
    layer.payload = payload;
    scene.addLayer(layer);
    scene.setOverlayThresholds(2.0f, 4.0f, 8.0f);
    Vector3f bbMin;
    Vector3f bbMax;
    scene.worldBounds(bbMin, bbMax); // union over visible layers with a bounds function
    //! [multimodal_scene_usage]
    ok &= expect(scene.layers().size() == 1 && bbMin.isApprox(Vector3f(0.010f, -0.020f, 0.005f)) && bbMax.isApprox(Vector3f(0.0205f, -0.020f, 0.005f)) && scene.overlayFmid() == 4.0f,
                 "SceneState bounds equal the electrode extent");
    scene.setLayerVisible("seeg_LH", false);
    scene.worldBounds(bbMin, bbMax);
    ok &= expect(bbMin == Vector3f::Constant(-1.0f) && bbMax == Vector3f::Constant(1.0f), "Hiding the only layer falls back to the unit cube");

    //! [pick_result_usage]
    // A picker reports the contact under the cursor; the host reads the most recent pick back
    const bool hitBefore = is_hit(scene.lastPick());
    PickResult contactPick;
    contactPick.kind = PickKind::ElectrodeContact;
    contactPick.sourceId = "seeg_LH";
    const IEEGContact& first = electrodes.implantation().contacts().front();
    contactPick.world = first.position;
    contactPick.label = first.name;
    contactPick.value = 3.5f;
    contactPick.timeSample = 120;
    scene.reportPick(contactPick);
    const PickResult& lastPick = scene.lastPick();
    //! [pick_result_usage]
    ok &= expect(!hitBefore && is_hit(lastPick) && lastPick.sourceId == "seeg_LH" && lastPick.world.isApprox(Vector3f(0.010f, -0.020f, 0.005f)) && lastPick.value == 3.5f &&
                     lastPick.objectId == -1,
                 "SceneState keeps the reported contact pick");

    //! [brain_surface_usage]
    // A 2 x 2 cm flat patch at z = 0 (metres), picked by a ray cast straight down
    MatrixX3f patchVertices(4, 3);
    patchVertices << 0.0f, 0.0f, 0.0f, 0.02f, 0.0f, 0.0f, 0.02f, 0.02f, 0.0f, 0.0f, 0.02f, 0.0f;
    MatrixX3i patchTriangles(2, 3);
    patchTriangles << 0, 1, 2, 0, 2, 3;
    BrainSurface patch;
    patch.createFromData(patchVertices, patchTriangles, Color{160, 160, 164});
    patch.setHemi(0);
    float hitDistance = 0.0f;
    int hitVertex = -1;
    const bool picked = patch.intersects(Eigen::Vector3f(0.019f, 0.019f, 0.05f), Eigen::Vector3f(0.0f, 0.0f, -1.0f), hitDistance, hitVertex);
    const VertexData& corner = patch.vertexDataRef().at(2); // interleaved position, normal and packed ABGR colour
    //! [brain_surface_usage]
    ok &= expect(picked && std::abs(hitDistance - 0.05f) < 1e-6f && hitVertex == 2 && corner.pos == Eigen::Vector3f(0.02f, 0.02f, 0.0f) && std::abs(std::abs(corner.norm.z()) - 1.0f) < 1e-6f,
                 "BrainSurface: a downward ray hits the patch 5 cm below, nearest vertex 2");

    //! [mesh_factory_usage]
    // A 5 mm marker sphere above the patch and a 2 cm rod along x, both ready for the renderer
    const auto marker = MeshFactory::createSphere(Eigen::Vector3f(0.01f, 0.01f, 0.05f), 0.005f, Color{255, 0, 0, 255}, 1);
    const auto rod = MeshFactory::createCylinder(Eigen::Vector3f::Zero(), Eigen::Vector3f(0.02f, 0.0f, 0.0f), 0.001f, Color{0, 0, 255, 255});
    Eigen::Vector3f markerMin;
    Eigen::Vector3f markerMax;
    marker->boundingBox(markerMin, markerMax);
    //! [mesh_factory_usage]
    ok &= expect(static_cast<int>(marker->vertexCount()) == MeshFactory::sphereVertexCount(1) && rod->indexCount() > 0 && std::abs(markerMax.z() - 0.055f) < 1e-4f,
                 "MeshFactory: the marker sphere spans 5 mm around its centre, the rod has triangles");

    //! [source_estimate_overlay_usage]
    // Source estimate on vertices 0 and 2 only; the others stay cortex grey
    MatrixXd activity(2, 1);
    activity << 1.0, 0.1;
    SourceEstimateOverlay sourceOverlay;
    sourceOverlay.setStcData(SourceEstimate(activity, {VertexIndex(0), VertexIndex(2)}, 0.0f, 0.001f), 0);
    sourceOverlay.setThresholds(0.2f, 0.5f, 1.0f);
    sourceOverlay.applyToSurface(&patch, 0); // no interpolation matrix: values land on their own vertices
    //! [source_estimate_overlay_usage]
    const uint32_t grey = pack_abgr(0xAA, 0xAA, 0xAA) & 0x00FFFFFFu;
    const uint32_t peak = patch.colorsRef().at(0) & 0x00FFFFFFu;
    ok &= expect(sourceOverlay.numTimePoints() == 1 && peak == (pack_abgr(255, 255, 255) & 0x00FFFFFFu) && (patch.colorsRef().at(2) & 0x00FFFFFFu) == grey &&
                     (patch.colorsRef().at(1) & 0x00FFFFFFu) == grey,
                 "SourceEstimateOverlay: the peak is white on Hot, sub-threshold vertices keep the cortex grey");

    //! [source_color_usage]
    // A signed estimate is drawn two-sided, as MNE-Python's stc.plot(): limits of |value| (clim="auto"), the sign in
    // the colour, transparent between -lower and lower
    const std::vector<double> signedValues{-4.0, -1.0, 0.5, 2.0, 3.0};
    const std::string signedMap(auto_source_colormap(true));
    const SourceColorLimits signedLimits = separate_source_color_limits(auto_source_color_limits(signedValues, is_two_sided_colormap(signedMap)));
    const Color strongestNegative = source_color(signedMap, signedLimits, -4.0);
    const Color faint = source_color(signedMap, signedLimits, 0.5);
    //! [source_color_usage]
    ok &= expect(signedMap == "mne" && strongestNegative == (Color{0, 255, 255, 255}) && faint.a == 0,
                 "source_color: the strongest negative value is the cyan end of mne, a weak one transparent");

    //! [dipole_object_usage]
    Dipole dipoles;
    ECD strong;
    strong.rd = Vector3f(0.0f, 0.0f, 0.05f);
    strong.Q = Vector3f(0.0f, 0.0f, 20e-9f);
    ECD weak;
    weak.rd = Vector3f(0.03f, 0.0f, 0.05f);
    weak.Q = Vector3f(10e-9f, 0.0f, 0.0f);
    dipoles.push_back(strong);
    dipoles.push_back(weak);
    DipoleObject dipoleGlyphs;
    dipoleGlyphs.load(dipoles); // one cone per dipole, scaled by moment
    float dipoleDistance = 0.0f;
    const int pickedDipole = dipoleGlyphs.intersect(Vector3f(0.03f, 0.0f, 0.2f), Vector3f(0.0f, 0.0f, -1.0f), dipoleDistance);
    //! [dipole_object_usage]
    ok &= expect(dipoleGlyphs.instanceCount() == 2 && pickedDipole == 1 && dipoleDistance > 0.13f && dipoleDistance < 0.15f,
                 std::format("DipoleObject: a ray through the second dipole picks index {} at {:g} m", pickedDipole, dipoleDistance));

    //! [render_streams_usage]
    // What a renderer uploads: CPU streams with generations, cached under the renderable's key
    const GPUStream patchGeometry = patch.geometryStream();
    const InstancedStreams glyphStreams = dipoleGlyphs.streams();
    const RenderKey& patchKey = patch.renderKey();
    //! [render_streams_usage]
    ok &= expect(patchGeometry.bytes == 4 * sizeof(VertexData) && glyphStreams.instanceCount == 2 && patchKey.id() != nullptr,
                 "Render streams: four patch vertices, two dipole instances, a live render key");

    //! [network_object_usage]
    ConnectivityNetwork graph("coherence");
    for (int i = 0; i < 3; ++i) {
        graph.add_node(Vector3f::Constant(0.01f * static_cast<float>(i)));
    }
    graph.add_edge(NetworkEdge(0, 1, MatrixXd::Constant(1, 1, 0.9)));
    graph.add_edge(NetworkEdge(1, 2, MatrixXd::Constant(1, 1, 0.3)));
    NetworkObject networkGlyphs;
    networkGlyphs.load(graph, "viridis"); // spheres for nodes, cylinders for edges
    const int edgesAll = networkGlyphs.edgeInstanceCount();
    networkGlyphs.setThreshold(0.5); // keep only the strong 0-1 link
    //! [network_object_usage]
    ok &= expect(edgesAll == 2 && networkGlyphs.edgeInstanceCount() == 1 && networkGlyphs.nodeInstanceCount() == 2,
                 "NetworkObject: thresholding at 0.5 leaves one edge and its two nodes");

    //! [polyline_object_usage]
    // Head-position track: N points draw N - 1 tube segments; repeated positions are skipped
    PolylineObject track;
    track.setPoints({Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.001f, 0.0f, 0.0f), Vector3f(0.002f, 0.001f, 0.0f)});
    track.setRadius(0.0005f);
    track.setGradient(Color{0, 0, 255, 255}, Color{255, 0, 0, 255}); // oldest to newest
    //! [polyline_object_usage]
    ok &= expect(track.hasData() && track.instanceCount() == 2, "PolylineObject: four positions with one repeat give two segments");

    //! [view_state_usage]
    // A pane's camera, shaders and layer visibility survive a restart through any SettingsStore
    MemorySettingsStore viewSettings; // FileSettingsStore keeps the same keys in a file
    SubView pane = SubView::defaultForIndex(2);
    pane.surfaceType = "inflated";
    pane.visibility.setObjectVisible("dipoles", false);
    pane.save(viewSettings, "multi2_");
    SubView restored;
    restored.load(viewSettings, "multi2_");
    //! [view_state_usage]
    ok &= expect(restored.surfaceType == "inflated" && restored.brainShader == pane.brainShader && !restored.visibility.isObjectVisible("dipoles"),
                 "SubView: surface, shader and visibility round-trip through a settings store");

    //! [data_loader_usage]
    // The Neuromag helmet shipped with MNE-CPP, shifted 4 cm up as a device-to-head transform would
    Eigen::Matrix4f devToHead = Eigen::Matrix4f::Identity();
    devToHead(2, 3) = 0.04f;
    const auto helmet = BrainDataLoader::loadHelmetSurface(mne::resource_path("general/sensorSurfaces/306m.fif"), devToHead, true);
    const BrainDataLoader::SensorLoadResult noSensors = BrainDataLoader::loadSensors("missing.fif"); // reports, never throws
    //! [data_loader_usage]
    Eigen::Vector3f helmetMin;
    Eigen::Vector3f helmetMax;
    if (helmet) {
        helmet->boundingBox(helmetMin, helmetMax);
    }
    ok &= expect(helmet && helmet->vertexCount() > 0 && helmetMax.z() > 0.04f && !noSensors.hasInfo,
                 "BrainDataLoader: the helmet loads and moves with the transform; a missing file yields no sensors");

    //! [multi_view_layout_usage]
    PaneLayout layout; // the panes of a multi-pane brain view
    layout.set_split_x(0.25f);
    const PixelSize canvas{800, 600};
    const PixelRect left = layout.slot_rect(0, 2, canvas);
    const PixelRect bottomRight = layout.slot_rect(2, 3, canvas);
    const SplitterHit onBar = layout.hit_test_splitter(Point{200.0, 300.0}, 2, canvas);
    //! [multi_view_layout_usage]
    ok &= expect(left == PixelRect{0, 0, 200, 600} && bottomRight == PixelRect{200, 300, 600, 300} && onBar == SplitterHit::Vertical,
                 "PaneLayout: a 25 % split puts the bar at x = 200");

    //! [sensor_field_mapper_usage]
    // Contour spacing for a field map spanning +-120 fT with about 10 lines
    const float contourSpacing = SensorFieldMapper::contourStep(-120e-15f, 120e-15f, 10);
    std::map<std::string, std::shared_ptr<BrainSurface>> sceneSurfaces;
    sceneSurfaces.emplace("bem_inner_skull", std::make_shared<BrainSurface>());
    sceneSurfaces.emplace("bem_head", std::make_shared<BrainSurface>());
    const std::string headKey = SensorFieldMapper::findHeadSurfaceKey(sceneSurfaces); // where EEG maps are drawn
    //! [sensor_field_mapper_usage]
    ok &= expect(std::abs(contourSpacing - 50e-15f) < 1e-20f && headKey == "bem_head", "SensorFieldMapper: 50 fT contours, EEG map on bem_head");

    //! [brain_view_usage]
    BrainSceneTree tree; // the objects of the scene, listed by any item tree view
    BrainSceneView view; // draws in any host: qt::RenderSurfaceView, sdl::SDLHost, or snapshot() in software
    view.setTree(&tree);
    // An electrode in head coordinates, which the view moves to MRI with its head to MRI transform
    ok &= tree.addSensors("EEG", std::vector<BrainSceneTree::Sensor>{{"EEG 001", {Vector3f(0.0f, 0.0f, 0.09f), 0.004f, std::nullopt}, Color{0, 200, 220}}}, FIFFV_COORD_HEAD).has_value();
    view.setViewCount(2); // two panes, each with its own camera and render state
    const bool twoPanes = view.viewCount() == 2 && view.viewMode() == BrainSceneView::MultiView;
    view.setVisualizationEditTarget(1);
    view.setShaderMode("Holographic");                                                                   // only the second pane
    view.setLiveMarkers({BrainMarker{Vector3f(0.0f, 0.08f, 0.04f), Color{255, 255, 0}, 0.003f, false}}); // transient, does not move the camera
    const Image picture = view.snapshot(320, 200);
    view.clearLiveMarkers();
    view.setViewCount(1);
    //! [brain_view_usage]
    ok &= expect(twoPanes && view.viewCount() == 1 && view.shaderModeForTarget(1) == "Holographic" && any_of_rgb(picture),
                 "BrainSceneView switches between two panes and a single view and draws the sensor in software");

    if (FigureWriter::enabled()) {
        writeSceneFigure(vertices, atVertices, sensors, Vector2f(1.0f, 4.0f), electrodes, Vector3f(0.017f, -0.020f, 1.0f), slice);
    }

    std::println("{}", ok ? "All 3D scene checks passed." : "3D scene checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
