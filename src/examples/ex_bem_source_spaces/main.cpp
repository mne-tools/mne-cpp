//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    BEM surfaces, surface projection, ICP and source spaces (fwd), and epochs (core).
 *
 * Reads the sample BEM, source space and raw recording and compares what it finds with
 * MNE-Python 1.11 (read_bem_surfaces, _project_onto_surface, read_source_spaces,
 * find_events, Epochs). The ICP part recovers a known rigid transform.
 * Exits non-zero on any mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/channels/channels.h>
#include <mne/core/core.h>
#include <mne/fs/fs.h>
#include <mne/fwd/fwd.h>
#include <mne/inv/inv.h>
#include <mne/io/io.h>
#include <mne/mri/mri.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <numbers>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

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

bool near(double value, double expected, double relTol)
{
    return std::fabs(value - expected) <= relTol * std::fabs(expected);
}

//=============================================================================================================
/**
 * Copies @p part into @p figure with its top-left corner at (@p x, @p y), clipped to its own size.
 *
 * @param[in, out] figure   The figure.
 * @param[in]      part     A figure drawn on its own.
 * @param[in]      x        Left edge in the figure.
 * @param[in]      y        Top edge in the figure.
 */
void place(viz::DisplayList& figure, const viz::DisplayList& part, double x, double y)
{
    const viz::Affine2D shift{1.0, 0.0, 0.0, 1.0, x, y};
    const viz::Clip bounds{viz::Rect{0.0, 0.0, part.width, part.height}, shift};
    figure.commands.reserve(figure.commands.size() + part.commands.size());
    for (viz::Command command : part.commands) {
        command.transform = command.transform * shift;
        for (viz::Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        command.clips.push_back(bounds);
        figure.commands.push_back(std::move(command));
    }
}

//=============================================================================================================
/**
 * Writes the inner skull with the sources of the source space, those filter_source_spaces() keeps and those it
 * drops, from the front, the left and above.
 *
 * @param[in] skull    The inner skull, MRI coordinates.
 * @param[in] src      The source space, MRI coordinates.
 * @param[in] kept     The filtered source spaces, for which sources are in use.
 */
void write_source_space_figure(const BEMSurface& skull, const SourceSpaces& src, const std::vector<std::unique_ptr<SourceSpace>>& kept)
{
    std::vector<Vector3f> inside;
    std::vector<Vector3f> dropped;
    // Where the figure puts the sources, in MRI coordinates: every dropped one and every tenth kept one
    viz::FigurePlacement placement;
    for (int h = 0; h < src.size() && h < static_cast<int>(kept.size()); ++h) {
        const SourceSpace& space = src[h];
        inside.reserve(inside.size() + static_cast<std::size_t>(space.nuse));
        for (const VertexIndex vertexIndex : space.vertno) {
            const int vertex = vertexIndex.value();
            const bool keep = vertex < kept[static_cast<std::size_t>(h)]->inuse.size() && kept[static_cast<std::size_t>(h)]->inuse(vertex) != 0;
            (keep ? inside : dropped).push_back(space.rr.row(vertex).transpose());
            if (!keep || inside.size() % 10 == 0) {
                placement.add(keep ? "kept" : "dropped").on_vertex(h, vertexIndex).at(Position(space.rr.row(vertex).transpose(), space.coord_frame));
            }
        }
    }
    viz::BrainSnapshot snapshot;
    auto mesh = std::make_shared<viz::BrainSurface>();
    mesh->fromBemSurface(skull, viz::Color{230, 150, 90, 255});
    mesh->setTissueType(viz::BrainSurface::TissueInnerSkull);
    snapshot.set_surface("bem_inner_skull", mesh);
    const viz::Color blue{90, 150, 240};
    const viz::Color red{240, 50, 40};
    snapshot.set_surface("srcsp_kept", viz::MeshFactory::createBatchedSpheres(inside, 0.0011f, blue));
    snapshot.set_surface("srcsp_dropped", viz::MeshFactory::createBatchedSpheres(dropped, 0.0018f, red));
    snapshot.view().visibility.lh = snapshot.view().visibility.rh = false;
    snapshot.view().visibility.sourceSpace = true;
    snapshot.view().bemShader = viz::ShaderMode::Holographic;

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    constexpr double kView = 320.0;
    constexpr double kHeight = 330.0;
    constexpr double kLegend = 34.0;
    viz::Canvas canvas(3.0 * kView, kLegend + kHeight, viz::Color::black());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    const viz::Color text{230, 230, 230};
    const std::array<std::pair<viz::Color, std::string>, 3> legend{{{{230, 150, 90, 255}, std::format("inner skull ({} triangles)", skull.ntri)},
                                                                    {blue, std::format("{} sources kept", inside.size())},
                                                                    {red, std::format("{} sources closer than 5 mm to the skull", dropped.size())}}};
    double x = 12.0;
    for (const auto& [color, label] : legend) {
        canvas.set_pen(color);
        canvas.set_brush(viz::Brush::solid(color));
        canvas.draw_ellipse({x + 6.0, kLegend / 2.0}, 6.0, 6.0);
        canvas.set_pen(text);
        canvas.draw_text(viz::Rect{x + 18.0, 0.0, 400.0, kLegend}, viz::Align::Left | viz::Align::VCenter, label);
        x += 40.0 + metrics.advance(font, label);
    }
    const std::array<std::pair<viz::ViewPreset, const char*>, 3> views{{{viz::ViewPreset::Front, "from the front"}, {viz::ViewPreset::Left, "from the left"}, {viz::ViewPreset::Top, "from above"}}};
    for (std::size_t v = 0; v < views.size(); ++v) {
        snapshot.view().preset = static_cast<int>(views[v].first);
        const auto image = std::make_shared<const viz::Image>(snapshot.render(static_cast<int>(kView), static_cast<int>(kHeight), 2.0));
        canvas.draw_image(viz::Rect{static_cast<double>(v) * kView, kLegend, kView, kHeight}, image, true);
        canvas.set_pen(text);
        canvas.draw_text(viz::Rect{static_cast<double>(v) * kView, kLegend + 4.0, kView, 24.0}, viz::Align::Center, views[v].second);
    }
    const std::filesystem::path figure = viz::FigureWriter::save(canvas.take(), "bem_source_space",
                                                                 std::format("The inner skull of the BEM and the {} sources of the oct-6 source space in MRI coordinates: "
                                                                             "filter_source_spaces() keeps the {} inside the skull and at least 5 mm from it (blue) and drops "
                                                                             "{} (red), as mne does for mindist=5.",
                                                                             inside.size() + dropped.size(), inside.size(), dropped.size()));
    placement.save(figure);
}

//=============================================================================================================
/**
 * Runs the ICP of the example again, one iteration at a time from a rough start, and writes, per iteration, the
 * RMS distance of the points to the surface and the error of the transform against the known one.
 *
 * @param[in] surface   The surface the points are fitted to.
 * @param[in] points    The points, head coordinates.
 * @param[in] start     The starting transform.
 * @param[in] trueRot   The rotation the points were moved by.
 * @param[in] trueMove  The translation the points were moved by.
 */
void write_icp_figure(const std::shared_ptr<SurfaceProjector>& surface, const MatrixXf& points, const mne::Transform& start, const Matrix3f& trueRot,
                      const Vector3f& trueMove)
{
    std::vector<double> iterations;
    std::array<std::vector<double>, 3> curves; // RMS distance (mm), rotation error (deg), translation error (mm)
    mne::Transform trans = start;
    const Log::Level previous = Log::set_level(Log::Level::Critical); // one message per iteration otherwise
    constexpr int kMaxIterations = 100;
    for (int iteration = 0; iteration <= kMaxIterations; ++iteration) {
        MatrixXf onSurface;
        VectorXi triangle;
        VectorXf distance;
        const MatrixXf moved = trans.apply_trans(MatrixX3f(points));
        if (!surface->find_closest_on_surface(moved, static_cast<int>(moved.rows()), onSurface, triangle, distance)) {
            break;
        }
        iterations.push_back(iteration);
        curves[0].push_back(1000.0 * std::sqrt(distance.squaredNorm() / static_cast<double>(distance.size())));
        curves[1].push_back(AngleAxisf(trueRot.transpose() * trans.rot()).angle() * 180.0 / std::numbers::pi);
        curves[2].push_back(1000.0 * (trans.move() - trueMove).norm());
        const Vector3f before = trans.move();
        float rmse = 0.0f;
        if (iteration == kMaxIterations || !Coregistration::performIcp(surface, points, trans, rmse, false, 1, 1e-6f) || (trans.move() - before).norm() < 1e-8f) {
            break;
        }
    }
    Log::set_level(previous);
    if (iterations.size() < 2) {
        return;
    }

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    constexpr double kWidth = 320.0;
    constexpr double kHeight = 380.0;
    viz::DisplayList figure{3.0 * kWidth, kHeight, viz::Color::white(), {}};
    const std::array<std::pair<const char*, const char*>, 3> panels{{{"distance to the skull (RMS)", "mm"}, {"rotation error", "degrees"}, {"translation error", "mm"}}};
    const std::array<viz::Color, 3> colors{viz::Color{30, 100, 200}, viz::Color{200, 60, 40}, viz::Color{40, 150, 70}};
    for (std::size_t p = 0; p < panels.size(); ++p) {
        viz::LineChart chart;
        chart.add_series(iterations, curves[p], {}, colors[p]);
        chart.set_title(panels[p].first);
        chart.set_x_label("ICP iteration");
        chart.set_y_label(panels[p].second);
        place(figure, chart.render(kWidth, kHeight, metrics, font), static_cast<double>(p) * kWidth, 0.0);
    }
    viz::FigureWriter::save(figure, "icp_convergence",
                            std::format("ICP of the {} points onto the inner skull from the identity, without the alignment of the matched "
                                        "points (which is exact for these noise-free points): the RMS distance to the surface falls from "
                                        "{:.2f} mm to {:.3f} mm and the transform reaches the known one within {:.3f} degrees and {:.3f} mm after "
                                        "{} iterations.",
                                        points.rows(), curves[0].front(), curves[0].back(), curves[1].back(), curves[2].back(), iterations.back()));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves
    CommandLineParser parser;
    parser.add_option({{"data"}, "MNE-CPP test data <dir>.", "dir", appDir + "/../resources/data/mne-cpp-test-data"});
    parser.add_option({{"ctf"}, "CTF raw file stored at compensation grade 3.", "file", MNE_CTF_FILE});
    parser.add_option({{"sss"}, "Raw file with an SSS processing record.", "file", MNE_SSS_FILE});
    parser.process(argc, argv, "ex_bem_source_spaces", MNE_CPP_VERSION);
    const std::string data = parser.value("data");
    const std::string ctfPath = parser.value("ctf");
    const std::string sssPath = parser.value("sss");
    const std::string layoutDir = appDir + "/../resources/general/2DLayouts";
    const TemporaryDirectory tmp("ex_bem_source_spaces");
    bool ok = tmp.is_valid();

    //! [mne_bem_usage]
    const std::string bemPath = data + "/subjects/sample/bem/sample-5120-bem.fif";
    BEMSurfaceSet bem(path_from_utf8(bemPath)); // one BEMSurface per BEM layer
    const BEMSurface& innerSkull = bem[0];
    //! [mne_bem_usage]
    // mne.read_bem_surfaces: 1 surface, id 1 (inner skull), 2562 vertices, 5120 triangles
    ok &= expect(bem.size() == 1 && innerSkull.id == FIFFV_BEM_SURF_ID_BRAIN && innerSkull.np == 2562 && innerSkull.ntri == 5120 && (innerSkull.rr.row(0) - RowVector3f(0.0006128f, -0.007984f, 0.103732f)).norm() < 1e-6f && (innerSkull.nn.row(0) - RowVector3f(0.05623665f, -0.1050898f, 0.99287134f)).norm() < 1e-5f && BEMSurface::id_name(innerSkull.id) == "Brain",
                 "BEMSurfaceSet/BEMSurface: inner skull with 2562 vertices and normals like mne.read_bem_surfaces");

    //! [mne_project_to_surface_usage]
    SurfaceProjector projector(innerSkull);
    MatrixXf points(2, 3);
    points << 0.0f, 0.0f, 0.12f, 0.05f, 0.01f, 0.03f; // one point outside, one inside the skull
    MatrixXf onSurface;
    VectorXi triangle;
    VectorXf distance;
    projector.find_closest_on_surface(points, points.rows(), onSurface, triangle, distance);
    //! [mne_project_to_surface_usage]
    // Exact point-to-triangle distance over all 5120 triangles (numpy on mne.read_bem_surfaces):
    // triangle 1037 at 14.6163 mm, and 11.5561 mm on the edge shared by triangles 3143 and 3172.
    // For the first point mne's _project_onto_surface returns a point on the plane of triangle 1038
    // but outside the triangle (barycentric weights 1.2 and -0.39), so it is not on the surface.
    ok &= expect(triangle(0) == 1037 && (triangle(1) == 3143 || triangle(1) == 3172) && (onSurface.row(0) - RowVector3f(-5.97378269e-05f, 1.14249234e-03f, 0.105428493f)).norm() < 1e-6f && (onSurface.row(1) - RowVector3f(0.060674f, 0.01416721f, 0.02850214f)).norm() < 1e-6f && near(distance(0), 0.014616349831736736, 1e-5) && near(distance(1), 0.011556106943744577, 1e-5),
                 "SurfaceProjector: closest triangles, points and distances match an exhaustive search");

    // Head shape points: every 20th inner-skull vertex moved by a known rigid transform.
    const Matrix3f trueRot = AngleAxisf(0.05f, Vector3f(0.2f, 1.0f, 0.3f).normalized()).toRotationMatrix();
    const Vector3f trueMove(0.004f, -0.003f, 0.006f);
    MatrixXf headShape(innerSkull.np / 20 + 1, 3);
    for (int i = 0; i < headShape.rows(); ++i) {
        headShape.row(i) = (trueRot.transpose() * (innerSkull.rr.row(20 * i).transpose() - trueMove)).transpose();
    }

    //! [mne_icp_usage]
    // 1. Rough start from three matched points (e.g. the fiducials)
    Matrix4f start;
    MatrixXf mriPoints(3, 3);
    mriPoints << innerSkull.rr.row(0), innerSkull.rr.row(20), innerSkull.rr.row(40);
    Coregistration::fitMatchedPoints(headShape.topRows(3), mriPoints, start);
    mne::Transform headToMri(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, start);
    // 2. Drop head shape points further than 10 mm from the surface, then refine with ICP
    auto surface = std::make_shared<SurfaceProjector>(innerSkull);
    VectorXi take;
    MatrixXf kept;
    Coregistration::discard3DPointOutliers(surface, headShape, headToMri, take, kept, 0.01f);
    float rmse = 0.0f;
    Coregistration::performIcp(surface, kept, headToMri, rmse, false, 50, 1e-6f);
    //! [mne_icp_usage]
    ok &= expect(take.size() == headShape.rows() && (headToMri.rot() - trueRot).norm() < 1e-3f && (headToMri.move() - trueMove).norm() < 1e-4f && rmse < 1e-4f,
                 "fitMatchedPoints/discard3DPointOutliers/performIcp recover the known head-to-MRI transform");

    //! [mne_source_spaces_usage]
    const std::string srcPath = data + "/subjects/sample/bem/sample-oct-6-src.fif";
    const SourceSpaces src(path_from_utf8(srcPath)); // with normals, triangle data and patches
    const auto& lh = dynamic_cast<const SourceSpaceHemisphere&>(src[0]);
    std::vector<std::vector<VertexIndex>> vertno = src.get_vertno(); // used vertices per hemisphere
    //! [mne_source_spaces_usage]
    // mne.read_source_spaces: lh 155407 vertices, 4098 in use (8192 used triangles), vertno 14, 54, 59; rh 156866 / 4098
    ok &= expect(src.size() == 2 && lh.np == 155407 && lh.nuse == 4098 && lh.nuse_tri == 8192 && lh.coord_frame == FIFFV_COORD_MRI && vertno[0].size() >= 3 && vertno[0][0] == VertexIndex(14) && vertno[0][1] == VertexIndex(54) && vertno[0][2] == VertexIndex(59) && src[1].np == 156866 && vertno[1].size() == 4098 && lh.pinfo.size() == 4098,
                 "SourceSpaces/SourceSpaceHemisphere: oct-6 source space with patches like mne.read_source_spaces");

    // The aparc labels of sample, as mne.read_labels_from_annot reads them
    std::vector<Label> aparc;
    std::vector<RowVector4i> aparcColors;
    for (int hemi = 0; hemi < 2; ++hemi) {
        FreeSurferAnnotation annotation;
        FreeSurferSurface surface;
        if (FreeSurferAnnotation::read(path_from_utf8(data + (hemi == 0 ? "/subjects/sample/label/lh.aparc.annot" : "/subjects/sample/label/rh.aparc.annot")), annotation) && FreeSurferSurface::read("sample", hemi, "white", path_from_utf8(data + "/subjects"), surface, false)) {
            annotation.toLabels(surface, aparc, aparcColors);
        }
    }
    const auto aparcIndex = [&aparc](std::string_view name) {
        return static_cast<int>(std::distance(aparc.begin(), std::ranges::find(aparc, std::string(name), &Label::name)));
    };
    //! [label_adjacency_usage]
    // Which cortical regions touch along the triangles of the oct-6 source space (mne.label_adjacency)
    const Expected<SparseMatrix<int>> touching = label_adjacency(aparc, src);
    //! [label_adjacency_usage]
    // The superior temporal gyrus touches the transverse temporal gyrus (Heschl's), not the lateral occipital cortex
    ok &= expect(touching && touching->coeff(aparcIndex("superiortemporal-lh"), aparcIndex("transversetemporal-lh")) == 1 && touching->coeff(aparcIndex("superiortemporal-lh"), aparcIndex("lateraloccipital-lh")) == 0,
                 std::format("label_adjacency: {} aparc labels, superior temporal touches transverse temporal, not lateral occipital", aparc.size()));

    // The volume source space and the atlas are in the MNE sample data, next to the test data
    const std::filesystem::path sampleSubjects = path_from_utf8(data).parent_path() / "MNE-sample-data" / "subjects" / "sample";
    if (std::filesystem::exists(sampleSubjects / "bem" / "volume-7mm-src.fif") && std::filesystem::exists(sampleSubjects / "mri" / "aparc+aseg.mgz")) {
        //! [volume_label_adjacency_usage]
        // Which subcortical regions touch, in the 7 mm volume source space and aparc+aseg (mne.volume_label_adjacency)
        const Expected<SourceSpaces> volume = SourceSpaces::read(sampleSubjects / "bem" / "volume-7mm-src.fif");
        const Expected<VolumeLabelAdjacency> regions = volume ? volume_label_adjacency(*volume, sampleSubjects / "mri" / "aparc+aseg.mgz", {"Left-Hippocampus", "Left-Amygdala", "Right-Hippocampus"})
                                                              : Expected<VolumeLabelAdjacency>(std::unexpected(volume.error()));
        //! [volume_label_adjacency_usage]
        // The left hippocampus touches the left amygdala, not the right hippocampus
        ok &= expect(regions && regions->adjacency.coeff(0, 1) == 1 && regions->adjacency.coeff(0, 2) == 0 && !regions->vertices[0].empty(),
                     "volume_label_adjacency: Left-Hippocampus touches Left-Amygdala, not Right-Hippocampus");
    }

    //! [mne_source_space_load_surface]
    // A FreeSurfer surface with its curvature and the volume geometry from the file footer
    const auto white = SourceSpace::load_surface(path_from_utf8(data + "/subjects/sample/surf/lh.white"), path_from_utf8(data + "/subjects/sample/surf/lh.curv"));
    const MRIVolume& geometry = *white->vol_geom; // sizes and centre in mm, as in the file
    //! [mne_source_space_load_surface]
    // nibabel.freesurfer.read_geometry(read_metadata=True): 155407 vertices, 310810 triangles, volume 256^3,
    // cras (-5.27361, 9.03909, -27.288) mm; read_morph_data(lh.curv).sum() = -5976.48
    ok &= expect(white && white->np == 155407 && white->ntri == 310810 && geometry.rasGood && geometry.width == 256 && geometry.depth == 256 && near(geometry.c_ras[0], -5.27361298, 1e-3) && near(geometry.c_ras[2], -27.28796387, 1e-3) && near(white->curv.cast<double>().sum(), -5976.4834, 1e-5),
                 "SourceSpace::load_surface reads lh.white like nibabel read_geometry");

    //! [mne_source_space_setup_usage]
    // The points of an oct-6 source space: a subdivided octahedron, as mne.setup_source_space(spacing="oct6") maps
    // onto ?h.sphere; and the nearest source of every vertex of lh.white along the surface (the patches)
    const Expected<SourceSpacing> oct6 = SourceSpacing::parse("oct6");
    Eigen::MatrixX3d octahedron;
    Eigen::MatrixX3i octTris;
    tessellate_octahedron(oct6->grade, octahedron, octTris);
    std::vector<int> sources;
    for (const VertexIndex v : vertno[0]) {
        sources.push_back(v.value());
    }
    VectorXi nearest;
    VectorXd along;
    nearest_sources_on_surface(white->rr.cast<double>(), white->itris, sources, nearest, along);
    //! [mne_source_space_setup_usage]
    // 4^6 + 2 = 4098 points and 8 * 4^5 = 8192 triangles; the nearest sources equal those of the file's patches
    ok &= expect(octahedron.rows() == oct6->sources_per_hemisphere() && octahedron.rows() == 4098 && octTris.rows() == 8192 && nearest == lh.nearestVertIdx(),
                 "tessellate_octahedron and nearest_sources_on_surface give the points and patches of the oct-6 source space");

    //! [mne_source_space_filter]
    // Drop sources outside the inner skull or closer than 5 mm to it (mne make_forward_solution(mindist=5))
    std::vector<std::unique_ptr<SourceSpace>> spaces;
    SourceSpace::read_source_spaces(path_from_utf8(srcPath), spaces);
    const mne::Transform mriHeadT = read_trans(path_from_utf8(data + "/MEG/sample/all-trans.fif"), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
    SourceSpace::filter_source_spaces(0.005f, path_from_utf8(data + "/subjects/sample/bem/sample-5120-bem.fif"), mriHeadT, spaces, nullptr, true);
    //! [mne_source_space_filter]
    // mne.source_space._source_space._filter_source_spaces(inner skull, limit=5.0): 3732 and 3766 sources left
    ok &= expect(spaces.size() == 2 && spaces[0]->nuse == 3732 && spaces[1]->nuse == 3766,
                 "SourceSpace::filter_source_spaces keeps the sources mne keeps at mindist 5 mm");

    if (viz::FigureWriter::enabled()) {
        write_source_space_figure(innerSkull, src, spaces);
        write_icp_figure(surface, kept, mne::Transform(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, Matrix4f::Identity()), trueRot, trueMove);
    }

    //! [epochs_read_usage]
    const Raw raw = read_raw_fif(data + "/MEG/sample/sample_audvis_trunc_raw.fif").value();
    const Events events = Events::find_events(raw).value(); // rising edges on STI 014
    // Epochs of event 1 from -100 to 300 ms, no rejection
    Epochs epochs = Epochs::readEpochs(raw, events.events, -0.1f, 0.3f, 1, {});
    const EpochData& firstEpoch = *epochs.front();
    Evoked evoked = epochs.average(raw.info, raw.first_samp, raw.last_samp);
    //! [epochs_read_usage]
    // mne.Epochs(event_id=1, tmin=-0.1, tmax=0.3, baseline=None, proj=False): 6 epochs of 376 x 121, MEG 0113 first sample -2.4857e-11 T/m
    ok &= expect(epochs.size() == 6 && firstEpoch.eventSample == 14385 && firstEpoch.data.rows() == 376 && firstEpoch.data.cols() == 121 && near(firstEpoch.data(0, 0), -2.4856977661053185e-11, 1e-6) && near(firstEpoch.data.topRows(306).norm(), 2.312112435473983e-09, 1e-6),
                 "Epochs/EpochData: 6 epochs of event 1 match mne.Epochs");
    // mne Epochs.average(): |MEG| = 1.9923e-09 over 6 epochs, times from -99.898 to 299.693 ms with 0 at sample 30
    ok &= expect(evoked.nave == 6 && near(evoked.data.topRows(306).norm(), 1.992333437051348e-09, 1e-6) && evoked.times.size() == 121 && near(evoked.times[0], -0.09989760657919393, 1e-6) && near(evoked.times[120], 0.2996928197375818, 1e-6) && evoked.times[30] == 0.0f,
                 "Epochs::average matches mne Epochs.average");

    //! [epochs_rejection_usage]
    // Peak-to-peak rejection like mne.Epochs(reject=...): flagged epochs stay in the list with bReject set
    const std::map<std::string, double> reject{{"grad", 5300e-13}, {"eeg", 53e-6}};
    Epochs checked = Epochs::readEpochs(raw, events.events, -0.1f, 0.3f, 1, reject);
    std::vector<int> keptEpochs;
    for (int i = 0; i < std::ssize(checked); ++i) {
        if (!checked.at(i)->bReject) {
            keptEpochs.push_back(i);
        }
    }
    const bool firstIsClean = !Epochs::checkForArtifact(firstEpoch.data, raw.info, reject);
    //! [epochs_rejection_usage]
    // mne.Epochs(reject=dict(grad=5300e-13, eeg=53e-6)).selection = events 2, 10, 14, 19 = epochs 0, 2, 3, 4 of 6
    // (largest gradiometer peak-to-peak 37 to 63 pT/m, EEG 44 to 57 uV)
    ok &= expect(keptEpochs == std::vector<int>{0, 2, 3, 4} && firstIsClean,
                 "Epochs rejection keeps the epochs mne.Epochs(reject=...) keeps");

    //! [ctf_compensation_usage]
    // Read a third-order gradiometer recording and switch it to grade 0 (uncompensated)
    Raw ctfRaw = read_raw_fif(ctfPath).value();
    const std::vector<Compensation>& ctfComps = ctfRaw.info.comps; // grades 1, 2, 3 and two 4D kinds
    const auto third = std::ranges::find_if(ctfComps, [](const Compensation& c) { return c.kind == 3; });
    const int storedGrade = ctfRaw.info.get_current_comp();
    ctfRaw.activate_projections();
    const bool switched = ctfRaw.apply_gradient_compensation(0).has_value();
    MatrixXd ctf, ctfTimes;
    const bool readCtf = ctfRaw.read_raw_segment(ctf, ctfTimes);
    //! [ctf_compensation_usage]
    // raw.apply_gradient_compensation(0): sum |MEG| over the 7 MEG channels 2.45885e-10 (1.47942e-11 as stored)
    ok &= expect(ctfComps.size() == 5 && storedGrade == 3 && switched && readCtf && third != ctfComps.end() && third->data.data.rows() == 7 && near(ctf.topRows(7).cwiseAbs().sum(), 2.4588499274586883e-10, 1e-5),
                 "Compensation: grade 3 -> 0 like raw.apply_gradient_compensation");

    //! [mne_average_description_usage]
    // An MNE-C averaging description (mne_process_raw --ave): one category, run on the raw recording
    AverageDescription averaging;
    averaging.comment = "Average";
    AverageCategory leftCategory; // name, events, tmin/tmax, baseline
    leftCategory.comment = "Left Auditory";
    leftCategory.events = {1};
    leftCategory.tmin = -0.1f;
    leftCategory.tmax = 0.3f;
    leftCategory.bmin = -0.1f;
    leftCategory.bmax = 0.0f;
    leftCategory.doBaseline = true;
    averaging.categories.push_back(leftCategory);
    const RejectionParams& rejection = averaging.rej; // MNE-C defaults unless set (EEG 100 uV, ...)
    std::string log;
    const EvokedSet averages = EvokedSet::computeAverages(raw, averaging, events.events, log);
    //! [mne_average_description_usage]
    // mne.Epochs(event_id=1, tmin=-0.1, tmax=0.3, baseline=(-0.1, 0)).average(): 6 epochs, |MEG| 6.59483e-10, EEG 001 at 0 s 2.54684e-06
    // (no epoch exceeds the MNE-C defaults: largest magnetometer peak-to-peak 2.97 pT of 3 pT)
    const bool averaged = averaging.categories.size() == 1 && rejection.eegReject == 100e-6f && averages.evoked.size() == 1;
    ok &= expect(averaged && averages.evoked[0].nave == 6 && averages.evoked[0].data.cols() == 121 && near(averages.evoked[0].data.topRows(306).norm(), 6.594826869001341e-10, 1e-5) && near(averages.evoked[0].data(315, 30), 2.546838729260386e-06, 1e-5),
                 "AverageDescription: one category averages like mne.Epochs with a baseline");

    //! [mne_cov_description_usage]
    // An MNE-C covariance description (mne_process_raw --cov): pre-stimulus data of events 1 and 2
    CovDescription covariance;
    covariance.rej.megGradReject = covariance.rej.megMagReject = covariance.rej.eogReject = 0.0f; // EEG limit only
    covariance.rej.eegReject = 46.5e-6f;
    CovDefinition preStim;
    preStim.events = {1, 2};
    preStim.tmin = -0.2f;
    preStim.tmax = 0.0f;
    covariance.defs.push_back(preStim);
    const Covariance noiseCov = Covariance::compute_from_epochs(raw, events.events, {1, 2}, preStim.tmin, preStim.tmax, preStim.bmin, preStim.bmax, preStim.doBaseline,
                                                                covariance.removeSampleMean, preStim.ignore, preStim.delay, &covariance.rej);
    //! [mne_cov_description_usage]
    // mne.compute_covariance(mne.Epochs(event_id=[1, 2], tmin=-0.2, tmax=0, baseline=None, reject=dict(eeg=46.5e-6)),
    // keep_sample_mean=False, rank="full"): 6 of 12 epochs kept, nfree 365, C[EEG001, EEG001] = 9.431970843797748e-11
    const int eeg001 = mne::index_of(noiseCov.names, "EEG 001");
    ok &= expect(noiseCov.nfree == 365 && near(noiseCov.data(eeg001, eeg001), 9.431970843797748e-11, 1e-6),
                 std::format("CovDescription: pre-stimulus windows with EEG rejection give nfree {} like mne.compute_covariance", noiseCov.nfree));

    //! [mne_sss_data_usage]
    auto sss = SSSInfo::read(path_from_utf8(sssPath)); // the SSS block written by mne.preprocessing.maxwell_filter
    //! [mne_sss_data_usage]
    // maxwell_filter(origin=(0, 0, 0.04), int_order=8, ext_order=3): head frame, 306 channels, 70 of 80 internal and 15 external components
    ok &= expect(sss && sss->job == FIFFV_SSS_JOB_FILTER && sss->coord_frame == FIFFV_COORD_HEAD && sss->nchan == 306 && sss->in_order == 8 && sss->out_order == 3 && sss->in_nuse == 70 && sss->out_nuse == 15 && std::fabs(sss->origin[2] - 0.04f) < 1e-7f,
                 "SSSInfo: Maxwell filter parameters like info['proc_history'] of the fixture");

    const std::filesystem::path eveName = tmp.file_path("audvis-eve.fif");
    const bool eventsWritten = write_events_fif(eveName, events).has_value();
    const MatrixXi eventsBack = read_events(eveName).value().events;
    std::vector<Projection> projs = raw.info.projs; // stored inactive in the raw file
    Projection::activate_projs(projs);
    MatrixXd ssp; // like mne._fiff.proj.make_projector(info['projs'], ch_names, bads)
    const int nProj = Projection::make_projector(projs, raw.info.ch_names, ssp, raw.info.bads);
    // mne.find_events: 25 events, first at sample 13988 with code 2; make_projector: 4 vectors, trace 372 of 376
    ok &= expect(eventsWritten && eventsBack.rows() == 25 && eventsBack(0, 0) == 13988 && eventsBack(0, 2) == 2 && nProj == 4 && near(ssp.trace(), 372.0, 1e-9) && near(ssp.norm(), 19.28730152198591, 1e-9),
                 "Events/Projection: event file round trip and SSP projector like mne.find_events / make_projector");

    //! [mne_surface_usage]
    // Total solid angle seen from a point: 4 pi inside a closed surface, 0 outside
    auto skull = MeshSurface::read_bem_surface2(path_from_utf8(bemPath), FIFFV_BEM_SURF_ID_BRAIN, true);
    skull->compute_surface_cm();
    const double inside = skull->sum_solids(Map<const Vector3f>(skull->cm)) / (4.0 * std::numbers::pi);
    const double outside = skull->sum_solids(Vector3f(0.0f, 0.0f, 0.2f)) / (4.0 * std::numbers::pi);

    // The extent of the same surface in the BEM model read above
    const Vector3f lowCorner = innerSkull.rr.colwise().minCoeff();
    const Vector3f highCorner = innerSkull.rr.colwise().maxCoeff();
    //! [mne_surface_usage]
    // mne.surface._get_solids (which returns the solid angle / 2): 0.5 at the centroid, 0 at (0, 0, 200) mm;
    // bounding box -66.7 ... 105.8 mm, centroid (0.67, -10.01, 44.26) mm
    ok &= expect(near(inside, 1.0, 1e-6) && std::fabs(outside) < 1e-6 && (Map<const Vector3f>(skull->cm) - Vector3f(0.00067339f, -0.01001356f, 0.04426273f)).norm() < 1e-6f,
                 "MeshSurface: solid angles show the inner skull is closed, like mne._get_solids");
    ok &= expect(innerSkull.id == FIFFV_BEM_SURF_ID_BRAIN && innerSkull.np == 2562 && near(std::max(lowCorner.cwiseAbs().maxCoeff(), highCorner.cwiseAbs().maxCoeff()), 0.10576099902391434, 1e-6) && (lowCorner - Vector3f(-0.0667366f, -0.0880172f, -0.0445037f)).norm() < 1e-6f,
                 "BEMSurfaceSet/BEMSurface: the inner skull and its extent, like mne.read_bem_surfaces");

    //! [mne_derivation_usage]
    // A bipolar EOG-like montage in MNE-C's text syntax, applied to channels read from the raw data
    const std::filesystem::path montage = tmp.file_path("montage.txt");
    {
        std::ofstream montageFile(montage);
        montageFile << "\"EEG 001-EEG 002\" = \"EEG 001\" - \"EEG 002\"\n";
        ok &= montageFile.good();
    }
    const std::vector<DerivationRule> derivations = ChannelDerivation::readDefinitionFile(montage);
    RowVectorXi inputs(2);
    inputs << mne::index_of(raw.info.ch_names, "EEG 001"), mne::index_of(raw.info.ch_names, "EEG 002");
    MatrixXd inputData, inputTimes;
    ok &= raw.read_raw_segment(inputData, inputTimes, raw.first_samp + 2990, raw.first_samp + 3014, inputs);
    const auto [derived, derivedNames] = ChannelDerivation::apply(inputData, {"EEG 001", "EEG 002"}, derivations);
    //! [mne_derivation_usage]
    // The derived channel is the difference of its inputs
    ok &= expect(derivations.size() == 1 && derivedNames == StringList{"EEG 001-EEG 002"} && derived.row(0).isApprox(inputData.row(0) - inputData.row(1), 1e-6),
                 "ChannelDerivation/DerivationRule: MNE-C montage file applied to channels read from the raw data");

    //! [mne_layout_usage]
    // The Neuromag Vectorview layout: one viewport per channel
    auto layout = Layout::read(path_from_utf8(layoutDir + "/Vectorview-all.lout"));
    const std::map<std::string, Eigen::Vector2d> positions = layout->channelPositions();                                  // lower-left corners, keyed "MEG 0113"
    const int leftHalf = layout->confine(Eigen::AlignedBox2d(Eigen::Vector2d(-85.0, -83.0), Eigen::Vector2d(0.0, 75.0))); // zoom to the left half
    const int shownTriplet = layout->matchPorts({"MEG 0113", "MEG 0112", "MEG 0111"});
    //! [mne_layout_usage]
    // mne.channels.read_layout("Vectorview-all.lout", scale=False): 306 viewports in -85 ... 90 x -83 ... 75, MEG 0113 at (-73.4162, 33.4167); 138 boxes left of x = 0
    ok &= expect(layout && layout->ports.size() == 306 && (positions.at("MEG 0113") - Eigen::Vector2d(-73.416206, 33.416687)).lpNorm<1>() < 1e-4 && leftHalf == 138 && shownTriplet == 3,
                 "Layout/LayoutPort: Vectorview layout like mne.channels.read_layout, zoom and channel matching");

    //! [mne_morph_map_usage]
    // Morph map between the registered spheres of two subjects: every vertex of "large" is a
    // barycentric blend of the three corners of the "small" triangle it falls into.
    const std::string subjectsDir = MNE_MORPH_SUBJECTS_DIR;
    FreeSurferSurface smallSphere;
    FreeSurferSurface largeSphere;
    FreeSurferSurface::read(path_from_utf8(subjectsDir + "/small/surf/lh.sphere.reg"), smallSphere, false);
    FreeSurferSurface::read(path_from_utf8(subjectsDir + "/large/surf/lh.sphere.reg"), largeSphere, false);
    MorphMap smallToLarge = MorphMap::compute(smallSphere.rr(), smallSphere.tris(), largeSphere.rr());
    smallToLarge.from_subj = "small";
    smallToLarge.to_subj = "large";
    smallToLarge.hemi = 0;
    const std::filesystem::path mapFile = tmp.file_path("small-large-morph.fif");
    MorphMap::write(mapFile, {&smallToLarge});
    const auto reread = MorphMap::read(mapFile, "small", "large", 0);
    const Eigen::SparseMatrix<double> weights = reread->toEigen(); // 642 x 162, feeds mne::SourceMorph
    //! [mne_morph_map_usage]
    // mne.read_morph_map("small", "large"): vertex 0 of "large" = 0.4372 * v0 + 0.3726 * v42 + 0.1902 * v51 of "small"
    ok &= expect(weights.rows() == 642 && weights.cols() == 162 && std::abs(weights.coeff(0, 0) - 0.43720984) < 1e-5 && std::abs(weights.coeff(0, 42) - 0.37262118) < 1e-5 && std::abs(weights.coeff(0, 51) - 0.19016896) < 1e-5,
                 "MorphMap: sphere-registered morph map like mne.read_morph_map, saved and reloaded");

    std::println("{}", ok ? "All mne checks passed." : "mne checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
