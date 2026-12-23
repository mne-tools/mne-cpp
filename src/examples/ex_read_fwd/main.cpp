//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2012
 * @brief     Read a forward solution, print its gain matrix and source geometry, and cluster it by cortical parcellation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/fs/fs.h>
#include <mne/fwd/fwd.h>
#include <mne/math/math.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <queue>
#include <string>
#include <tuple>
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

//=============================================================================================================
/**
 * Writes the clusters of the clustered forward solution on the white matter surface: every vertex takes the
 * cluster of the nearest source, coloured like its parcel, lighter or darker so that neighbouring clusters of one
 * parcel differ, with dark borders between clusters.
 *
 * @param[in] clustered     The clustered forward solution.
 * @param[in] total         Number of sources before clustering.
 * @param[in] annotations   The parcellation it was clustered with.
 * @param[in] subject       Subject name.
 * @param[in] subjectsDir   FreeSurfer subjects directory.
 */
void write_cluster_figure(const Forward& clustered, int total, FreeSurferAnnotationSet& annotations, const std::string& subject, const std::filesystem::path& subjectsDir)
{
    viz::BrainSnapshot snapshot;
    std::array<std::shared_ptr<viz::BrainSurface>, 2> hemispheres;
    // Where the figure puts the clusters: at the centroid of each, the parcel of the cluster drawn there
    viz::FigurePlacement placement;
    int clusters = 0;
    int sources = 0;
    for (int h = 0; h < 2; ++h) {
        const SourceSpaceHemisphere* hemisphere = clustered.src.hemisphereAt(h);
        const FreeSurferSurface white(subject, h, "white", subjectsDir);
        if (!hemisphere || white.rr().rows() == 0 || annotations.size() <= h) {
            Log::warning("Cannot show the clusters: no white surface of '{}' in {}", subject, subjectsDir.string());
            return;
        }
        const ForwardClusterInfo& info = hemisphere->cluster_info;
        const FreeSurferColorTable colortable = annotations[h].getColortable();
        const VectorXi labelIds = colortable.getLabelIds();
        const MatrixX4i rgba = colortable.getRGBAs();

        // Each cluster in its parcel's colour, every second and third one of a parcel lighter or darker
        std::vector<viz::Color> colors;
        colors.reserve(info.clusterVertnos.size());
        std::map<LabelId, int> perParcel;
        // Each source of the hemisphere, a cluster, valued by its number from 1, the other hemisphere's 0
        VectorXd ids = VectorXd::Zero(clustered.nsource);
        const int first = h == 0 ? 0 : static_cast<int>(clustered.src[0].vertno.size());
        for (std::size_t c = 0; c < info.clusterVertnos.size() && c < info.clusterLabelIds.size(); ++c) {
            viz::Color color{160, 160, 160, 255};
            for (Index row = 0; row < labelIds.size(); ++row) {
                if (LabelId(labelIds(row)) == info.clusterLabelIds[c]) {
                    color = viz::Color{static_cast<std::uint8_t>(rgba(row, 0)), static_cast<std::uint8_t>(rgba(row, 1)), static_cast<std::uint8_t>(rgba(row, 2)), 255};
                }
            }
            constexpr std::array<double, 3> kShades{1.0, 0.7, 1.3};
            const double shade = kShades[static_cast<std::size_t>(perParcel[info.clusterLabelIds[c]]++ % 3)];
            const auto scaled = [shade](std::uint8_t channel) {
                return static_cast<std::uint8_t>(std::clamp(channel * shade, 0.0, 255.0));
            };
            colors.push_back({scaled(color.r), scaled(color.g), scaled(color.b), 255});
            ids(first + static_cast<Index>(c)) = static_cast<double>(c + 1);
            sources += static_cast<int>(info.clusterVertnos[c].size());
        }
        clusters += static_cast<int>(colors.size());

        auto brain = std::make_shared<viz::BrainSurface>();
        brain->fromSurface(white);
        brain->setHemi(h);
        const std::vector<VectorXi> neighbours = brain->computeNeighbors();
        const auto spread = viz::map_source_values(white, clustered.src, ids, viz::SurfaceSpread::nearest_within(0.03f, 0));
        if (!spread) {
            Log::warning("Cannot show the clusters: {}", spread.error().what());
            return;
        }
        const VectorXf& cluster = *spread;
        for (int c = 0; c < std::ssize(colors); ++c) {
            const auto located = clustered.src.locate(SourceIndex(first + c));
            const auto drawn = located ? clustered.src.locate(SourceIndex(first + static_cast<int>(std::lround(cluster(located->vertex.value()))) - 1)) : located;
            if (!located || !drawn) {
                Log::warning("Cannot locate cluster {}: {}", c, located ? drawn.error().what() : located.error().what());
                continue;
            }
            placement.add("cluster").on_vertex(h, located->vertex).with_name(drawn->name.substr(drawn->name.find(' ') + 1));
        }
        std::vector<std::uint32_t> packed(static_cast<std::size_t>(cluster.size()), 0u);
        for (Index v = 0; v < cluster.size(); ++v) {
            const auto c = static_cast<int>(std::lround(cluster(v))) - 1;
            if (c < 0 || c >= static_cast<int>(colors.size())) {
                continue;
            }
            const bool border = std::ranges::any_of(neighbours[static_cast<std::size_t>(v)], [&](int n) { return std::lround(cluster(n)) != c + 1; });
            const viz::Color color = border ? viz::Color{40, 40, 40, 255} : colors[static_cast<std::size_t>(c)];
            packed[static_cast<std::size_t>(v)] = std::uint32_t{color.r} | (std::uint32_t{color.g} << 8) | (std::uint32_t{color.b} << 16) | (0xFFu << 24);
        }
        brain->applySourceEstimateColors(packed);
        snapshot.set_surface(h == 0 ? "lh_white" : "rh_white", brain);
        hemispheres[static_cast<std::size_t>(h)] = std::move(brain);
    }
    snapshot.view().surfaceType = "white";
    snapshot.view().overlayMode = viz::ModeSourceEstimate;
    snapshot.view().zoom = 2.0f;
    snapshot.set_background(viz::Color::white());

    const viz::Font font{"", 0.0, 13.0};
    viz::Font bold = font;
    bold.bold = true;
    constexpr double kView = 440.0;
    constexpr double kHeight = 300.0;
    constexpr double kTitle = 28.0;
    viz::Canvas canvas(2.0 * kView, 2.0 * (kTitle + kHeight), viz::Color::white());
    canvas.set_antialiasing(true);
    const std::array<std::tuple<int, viz::ViewPreset, const char*>, 4> views{{{0, viz::ViewPreset::Left, "left hemisphere, lateral"},
                                                                              {1, viz::ViewPreset::Right, "right hemisphere, lateral"},
                                                                              {0, viz::ViewPreset::Right, "left hemisphere, medial"},
                                                                              {1, viz::ViewPreset::Left, "right hemisphere, medial"}}};
    for (std::size_t i = 0; i < views.size(); ++i) {
        const auto& [hemi, preset, title] = views[i];
        snapshot.view().visibility.lh = hemi == 0;
        snapshot.view().visibility.rh = hemi == 1;
        snapshot.view().preset = static_cast<int>(preset);
        const auto image = std::make_shared<const viz::Image>(snapshot.render(static_cast<int>(kView), static_cast<int>(kHeight), 2.0));
        const double left = i % 2 == 0 ? 0.0 : kView;
        const double top = i < 2 ? 0.0 : kTitle + kHeight;
        canvas.draw_image(viz::Rect{left, top + kTitle, kView, kHeight}, image, true);
        canvas.set_font(bold);
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{left, top, kView, kTitle}, viz::Align::Center, title);
    }
    placement.save(viz::FigureWriter::save(canvas.take(), "clusters",
                                           std::format("{} of the {} sources of the forward solution, those in a parcel, grouped into {} clusters of about 20 "
                                                       "within the aparc parcels, on the white matter surface: each cluster in its parcel's colour, lighter or "
                                                       "darker to tell the clusters of one parcel apart.",
                                                       sources, total, clusters)));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

//=============================================================================================================
/**
 * The function main marks the entry point of the program.
 * By default, main has the storage class extern.
 *
 * @param[in] argc (argument count) is an integer that indicates how many arguments were entered on the command line when the program was started.
 * @param[in] argv (argument vector) is an array of pointers to arrays of character objects. The array objects are null-terminated strings, representing the arguments that were entered on the command line when the program was started.
 * @return the value that was set to exit() (which is 0 if exit() is called via quit()).
 */
int main(int argc, char* argv[])
{
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves

    // Command Line Parser
    CommandLineParser parser("Read Forward Example");
    parser.add_help_option();
    parser.add_option({{"fwd"}, "Path to the forward solution <file>.", "file", appDir + "/../resources/data/mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif"});
    parser.add_option({{"surfType"}, "Surface type <type>.", "type", "orig"});
    parser.add_option({{"annotType"}, "Annotation type <type>.", "type", "aparc"});
    parser.add_option({{"subject"}, "Selected subject <subject>.", "subject", "sample"});
    parser.add_option({{"subjectPath"}, "Selected subject path <subjectPath>.", "subjectPath", appDir + "/../resources/data/mne-cpp-test-data/subjects"});
    parser.add_option({{"hemi"}, "Selected hemisphere <hemi>.", "hemi", "2"});

    parser.process(argc, argv, "ex_read_fwd", MNE_CPP_VERSION);

    //Load data
    Forward t_Fwd(path_from_utf8(parser.value("fwd")));
    if (t_Fwd.empty()) {
        Log::warning("Could not read the forward solution {}", parser.value("fwd"));
        return 1;
    }

    if (t_Fwd.source_ori != -1) {
        std::cout << "\nfirst 10 rows and columns of the Gain Matrix:\n"
                  << t_Fwd.sol.data.block(0, 0, 10, 10) << std::endl;
        std::cout << "\nfirst 10 dipole coordinates:\n"
                  << t_Fwd.source_rr.block(0, 0, 10, 3) << std::endl;
        std::cout << "\nfirst 10 dipole normales:\n"
                  << t_Fwd.source_nn.block(0, 0, 10, 3) << std::endl;
    }

    // === Option to cluster forward solution ===
    FreeSurferAnnotationSet t_annotationSet(parser.value("subject"), to_int(parser.value("hemi")).value_or(0), parser.value("annotType"), path_from_utf8(parser.value("subjectPath")));

    //
    // Cluster forward solution;
    //
    Forward t_clusteredFwd = t_Fwd.cluster_forward_solution(t_annotationSet, 20); //40);

    Log::debug("==== Results ====");
    Log::debug("nrow: {}", t_clusteredFwd.sol.nrow);
    Log::debug("ncol: {}", t_clusteredFwd.sol.ncol);
    Log::debug("row_names:");
    Log::debug("{}", join(t_clusteredFwd.sol.row_names, " "));
    Log::debug("col_names:");
    Log::debug("{}", join(t_clusteredFwd.sol.col_names, " "));
    Log::debug("write fwd data to ./test_fwd.txt ...");
    const auto& clusteredData = t_clusteredFwd.sol.data;
    mne::write_matrix(MatrixView<const double>(clusteredData.data(), clusteredData.rows(), clusteredData.cols()), std::filesystem::temp_directory_path() / "ex_read_fwd-clustered.txt");
    Log::debug("[done]");

    if (viz::FigureWriter::enabled()) {
        write_cluster_figure(t_clusteredFwd, t_Fwd.nsource, t_annotationSet, parser.value("subject"), path_from_utf8(parser.value("subjectPath")));
    }

    return t_clusteredFwd.sol.ncol > 0 && t_clusteredFwd.sol.ncol < t_Fwd.sol.ncol ? 0 : 1;
}
