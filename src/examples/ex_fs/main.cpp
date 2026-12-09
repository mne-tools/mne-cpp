//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    FreeSurfer library: surfaces, curvature, parcellations, labels and an atlas volume.
 *
 * Reads the sample subject of the MNE-CPP test data and compares counts and
 * values with nibabel and MNE-Python 1.11 (read_geometry, read_morph_data,
 * read_annot, read_label, read_labels_from_annot). The atlas lookup runs on a
 * small MGH volume written by the example. Exits non-zero on any mismatch.
 * With MNE_CPP_FIGURE_DIR set, it also writes the parcellation on the inflated surfaces of the MNE sample data
 * and the curvature histogram as figures.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/fs/fs.h>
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
#include <functional>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <map>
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

//=============================================================================================================
/**
 * Writes a 4x4x4 uchar MGH volume with 2 mm voxels whose voxel (0,0,0) sits at RAS (-4,-4,-4) mm.
 */
bool writeAtlas(const std::filesystem::path& path)
{
    auto file = FileByteStream::open(path, FileByteStream::Mode::Write);
    if (!file) {
        return false;
    }
    bool ok = true;
    for (const std::int32_t value : {1, 4, 4, 4, 1, 0, 0}) {
        ok &= file->write_big_endian(value);
    }
    ok &= file->write_big_endian(std::int16_t(1));
    const std::array<float, 15> geometry{2.0f, 2.0f, 2.0f,                                     // voxel size
                                         1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, // direction cosines
                                         0.0f, 0.0f, 0.0f};                                    // centre RAS
    ok &= file->write_big_endian(geometry.data(), geometry.size());
    const std::vector<std::byte> padding(284 - 90, std::byte{0});
    ok &= file->write(padding.data(), padding.size()) == padding.size();
    std::array<std::byte, 64> voxels{};
    voxels[0] = std::byte{17};                   // (0,0,0): Left-Hippocampus
    voxels[3 + 4 * (2 + 4 * 1)] = std::byte{53}; // (3,2,1): Right-Hippocampus
    ok &= file->write(voxels.data(), voxels.size()) == voxels.size();
    return ok;
}


//=============================================================================================================
/**
 * Renders the parcellation on both hemispheres from the left and from the right and writes it as a figure.
 *
 * @param[in] surfaces       Both hemispheres, e.g. the inflated surfaces.
 * @param[in] parcellation   The parcellation of both hemispheres.
 * @param[in] atlas          Name of the parcellation, for the caption.
 */
void writeParcellationFigure(FreeSurferSurfaceSet& surfaces, FreeSurferAnnotationSet& parcellation, const std::string& atlas)
{
    using namespace mne::viz;
    const std::string type = surfaces.surf();
    BrainSnapshot snapshot;
    // Where the figure paints each parcel: the first, middle and last vertex drawn in its colour, named by the parcel
    FigurePlacement placement;
    int regions = 0;
    for (auto& [hemi, surface] : surfaces.data()) {
        auto brainSurface = std::make_shared<BrainSurface>();
        brainSurface->fromSurface(surface);
        brainSurface->setHemi(hemi);
        brainSurface->setTissueType(BrainSurface::TissueBrain);
        const auto annotation = parcellation.data().find(hemi);
        if (annotation != parcellation.data().end()) {
            brainSurface->addAnnotation(annotation->second);
            const FreeSurferColorTable& table = annotation->second.getColortable();
            regions += table.numEntries;
            std::map<std::uint32_t, std::vector<int>> byColor;
            const std::vector<std::uint32_t>& drawn = brainSurface->annotationColorsRef();
            for (std::size_t v = 0; v < drawn.size(); ++v) {
                byColor[drawn[v] & 0xFFFFFFu].push_back(static_cast<int>(v));
            }
            for (int c = 0; c < table.numEntries && c < std::ssize(table.getNames()); ++c) {
                const auto rgb = static_cast<std::uint32_t>(table.table(c, 0)) | (static_cast<std::uint32_t>(table.table(c, 1)) << 8) |
                    (static_cast<std::uint32_t>(table.table(c, 2)) << 16);
                const auto painted = byColor.find(rgb);
                if (painted == byColor.end()) {
                    continue;
                }
                const std::vector<int>& vertices = painted->second;
                for (const std::size_t at : {std::size_t{0}, vertices.size() / 2, vertices.size() - 1}) {
                    placement.add("parcel").on_vertex(hemi, vertices[at]).with_name(table.getNames()[static_cast<std::size_t>(c)]);
                }
            }
        }
        snapshot.set_surface(std::format("{}_{}", hemi == 0 ? "lh" : "rh", type), brainSurface);
    }
    const auto lh = snapshot.surfaces().find("lh_" + type);
    const auto rh = snapshot.surfaces().find("rh_" + type);
    if (lh == snapshot.surfaces().end() || rh == snapshot.surfaces().end()) {
        return;
    }
    if (type == "inflated") {
        // Inflated hemispheres overlap; the brain view moves them 5 mm apart
        const float lhMaxX = lh->second->maxX();
        const float rhMinX = rh->second->minX();
        lh->second->translateX(-0.0025f - lhMaxX);
        rh->second->translateX(0.0025f - rhMinX);
    }
    snapshot.view().surfaceType = type;
    snapshot.view().overlayMode = ModeAnnotation;
    snapshot.set_background(Color::white());

    // Each hemisphere from its lateral side, side by side under a title
    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    constexpr double kWidth = 480.0;
    constexpr double kHeight = 400.0;
    constexpr double kTitle = 30.0;
    Canvas canvas(2 * kWidth, kTitle + kHeight, Color::white());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    const std::array<std::pair<ViewPreset, const char*>, 2> views{{{ViewPreset::Left, "left hemisphere from the left"}, {ViewPreset::Right, "right hemisphere from the right"}}};
    for (std::size_t i = 0; i < views.size(); ++i) {
        snapshot.view().preset = static_cast<int>(views[i].first);
        const auto image = std::make_shared<const Image>(snapshot.render(static_cast<int>(kWidth), static_cast<int>(kHeight), 2.0));
        const double left = static_cast<double>(i) * kWidth;
        canvas.draw_image(Rect{left, kTitle, kWidth, kHeight}, image, true);
        canvas.set_pen(Color{51, 51, 51});
        canvas.draw_text(Rect{left, 0.0, kWidth, kTitle}, Align::HCenter | Align::VCenter, views[i].second);
    }
    placement.save(FigureWriter::save(canvas.take(), "parcellation",
                                      std::format("The {} parcellation ({} colour-table entries over both hemispheres) painted on the {} surfaces of 'sample', "
                                                  "each hemisphere seen from its lateral side.",
                                                  atlas, regions, type)));
}

//=============================================================================================================
/**
 * Writes the histogram of the curvature of a surface as a figure.
 *
 * @param[in] curv   Curvature per vertex.
 * @param[in] name   Surface name, for the title and caption.
 */
void writeCurvatureFigure(const VectorXf& curv, const std::string& name)
{
    using namespace mne::viz;
    // 0.05 wide bins centred on -0.5, -0.45, ..., 0.5; the outer bins also take the tails
    constexpr int kBins = 21;
    constexpr double kLow = -0.525;
    constexpr double kStep = 0.05;
    std::vector<int> counts(kBins, 0);
    for (const float c : curv) {
        const int bin = std::clamp(static_cast<int>(std::floor((c - kLow) / kStep)), 0, kBins - 1);
        ++counts[static_cast<std::size_t>(bin)];
    }
    std::vector<std::string> categories;
    categories.reserve(kBins);
    constexpr int kCentre = kBins / 2;
    for (int b = 0; b < kBins; ++b) {
        categories.push_back(std::format("{:.2f}", (b - kCentre) * kStep));
    }
    const auto negative = std::ranges::count_if(curv, [](float c) { return c < 0.0f; });
    BarChart chart;
    chart.set_title(std::format("Curvature of {}", name));
    chart.set_x_label("curvature (1/mm), bin centre");
    chart.set_y_label("vertices");
    chart.set_bars(std::move(categories), std::move(counts));
    const FontTextMetrics metrics(FontLibrary::shared());
    FigureWriter::save(chart.render(900, 450, metrics, Font{"", 0.0, 13.0}), "curvature",
                       std::format("Histogram of the curvature of the {} vertices of {}: {:.1f} % are negative (gyral crowns), the rest positive "
                                   "(sulcal banks and fundi); the outer bins also hold the values beyond +/-0.5.",
                                   curv.size(), name, 100.0 * static_cast<double>(negative) / static_cast<double>(std::max<Index>(curv.size(), 1))));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves
    CommandLineParser parser;
    parser.add_option({{"subjectsDir"}, "FreeSurfer <dir>.", "dir", appDir + "/../resources/data/mne-cpp-test-data/subjects"});
    parser.add_option({{"inflatedSubjectsDir"}, "FreeSurfer <dir> with the inflated surfaces of 'sample', for the figure.", "dir", appDir + "/../resources/data/MNE-sample-data/subjects"});
    parser.process(argc, argv, "ex_fs", MNE_CPP_VERSION);
    const std::string subjectsDir = parser.value("subjectsDir");
    bool ok = true;

    //! [fs_surface_read]
    FreeSurferSurface white("sample", 0, "white", path_from_utf8(subjectsDir)); // lh = 0, rh = 1; curvature is loaded alongside
    const MatrixX3f& rr = white.rr();                                           // vertices (metres)
    const MatrixX3i& tris = white.tris();
    const VectorXf& curv = white.curv();
    //! [fs_surface_read]
    // nibabel.freesurfer.read_geometry / read_morph_data: 155407 vertices, 310810 triangles, curv[0] = -0.205397
    ok &= expect(rr.rows() == 155407 && tris.rows() == 310810 && std::fabs(curv(0) + 0.205397367477417f) < 1e-6f && (rr.row(0) * 1000.0f - RowVector3f(-20.95193099975586f, -86.27677917480469f, 13.240333557128906f)).norm() < 1e-3f,
                 std::format("lh.white: {} vertices, {} triangles, first vertex and curvature = nibabel", rr.rows(), tris.rows()));

    //! [fs_surface_set_read]
    FreeSurferSurfaceSet both("sample", 2, "white", path_from_utf8(subjectsDir)); // 2 = both hemispheres
    //! [fs_surface_set_read]
    ok &= expect(both.size() == 2 && both[0].rr().rows() == 155407, std::format("FreeSurferSurfaceSet holds {} hemispheres", both.size()));

    //! [fs_annotation_read]
    FreeSurferAnnotation aparc("sample", 0, "aparc", path_from_utf8(subjectsDir));
    FreeSurferColorTable& colors = aparc.getColortable();
    std::vector<Label> regions;
    std::vector<RowVector4i> regionColors;
    aparc.toLabels(white, regions, regionColors);
    //! [fs_annotation_read]
    int precentral = -1;
    for (int i = 0; i < std::ssize(regions); ++i) {
        if (regions[i].name == "precentral-lh") {
            precentral = i;
        }
    }
    // nibabel.freesurfer.read_annot: 36 table entries; mne.read_labels_from_annot: 34 labels, precentral-lh 9505 vertices
    ok &= expect(colors.getNames().size() == 36 && regions.size() == 34 && precentral >= 0 && regions[precentral].vertices.size() == 9505,
                 std::format("aparc: {} colour-table entries, precentral {} vertices (9505)", colors.getNames().size(), precentral >= 0 ? regions[precentral].vertices.size() : -1));

    //! [fs_annotation_set_read]
    FreeSurferAnnotationSet parcellation("sample", 2, "aparc", path_from_utf8(subjectsDir));
    //! [fs_annotation_set_read]
    ok &= expect(parcellation.size() == 2, "FreeSurferAnnotationSet holds both hemispheres");

    //! [fs_label_read]
    Label v1;
    Label::read(path_from_utf8(subjectsDir + "/sample/label/lh.V1.label"), v1);
    //! [fs_label_read]
    // File order (mne.read_label sorts): first vertex 1093 at (-15.435, -83.078, -1.042) mm
    ok &= expect(v1.vertices.size() == 5638 && v1.vertices(0) == 1093 && (v1.pos.row(0) - RowVector3f(-0.015435f, -0.083078f, -0.001042f)).norm() < 1e-6f,
                 std::format("lh.V1.label: {} vertices = mne.read_label", v1.vertices.size()));

    //! [fs_label_utils_usage]
    const Label grown = LabelUtils::growLabel(v1, white, 1); // add the one-ring neighbours
    const std::vector<Label> parts = LabelUtils::splitLabel(v1, white);
    //! [fs_label_utils_usage]
    // Closed form on the mesh graph (scipy.sparse.csgraph): one ring adds 447 vertices; components of 5635, 2 and 1
    std::vector<int> sizes;
    sizes.reserve(parts.size());
    for (const Label& part : parts) {
        sizes.push_back(static_cast<int>(part.vertices.size()));
    }
    std::sort(sizes.begin(), sizes.end(), std::greater<int>());
    ok &= expect(grown.vertices.size() - v1.vertices.size() == 447 && sizes == std::vector<int>{5635, 2, 1},
                 std::format("growLabel adds {} vertices (447); splitLabel parts {}", grown.vertices.size() - v1.vertices.size(), sizes.size()));

    //! [fs_atlas_lookup_usage]
    const TemporaryDirectory dir("ex_fs");
    const std::filesystem::path atlasPath = dir.file_path("atlas.mgh"); // normally aparc+aseg.mgz
    writeAtlas(atlasPath);
    AtlasLookup atlas;
    atlas.load(atlasPath);
    const std::vector<Vector3f> points{Vector3f(-4.0f, -4.0f, -4.0f), Vector3f(2.0f, 0.0f, -2.0f), Vector3f(0.0f, 0.0f, 0.0f)};
    const std::vector<std::string> regionsAt = atlas.labels_for_positions(points);
    //! [fs_atlas_lookup_usage]
    // nibabel: inv(affine) maps (-4,-4,-4) to voxel (0,0,0) and (2,0,-2) to voxel (3,2,1)
    ok &= expect(atlas.is_loaded() && regionsAt == std::vector<std::string>{"Left-Hippocampus", "Right-Hippocampus", "Unknown"},
                 std::format("atlas lookup: {}", mne::join(regionsAt, ", ")));

    // Figures: the parcellation on the inflated surfaces (the white ones without the MNE sample data) and the
    // curvature histogram
    if (mne::viz::FigureWriter::enabled()) {
        FreeSurferSurfaceSet inflated("sample", 2, "inflated", path_from_utf8(parser.value("inflatedSubjectsDir")));
        writeParcellationFigure(inflated.size() == 2 ? inflated : both, parcellation, "aparc");
        writeCurvatureFigure(curv, "lh.white");
    }

    std::println("{}", ok ? "All fs checks passed." : "fs checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
