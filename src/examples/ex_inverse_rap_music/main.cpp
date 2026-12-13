//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2013
 * @brief    Localize dipole pairs in the sample evoked response with RAP-MUSIC on a clustered forward solution.
 *
 * RAP-MUSIC scans the whitened evoked response from 50 to 150 ms (--tmin, --tmax), around the N100 peak, as
 * MNE-Python's RAP-MUSIC example.
 *
 * With MNE_CPP_FIGURE_DIR set, the dipole pairs are rendered on the cortex on the CPU (BrainSnapshot) and written as a
 * figure, and the example exits instead of opening the interactive view.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/fs/fs.h>
#include <mne/fwd/fwd.h>
#include <mne/inv/inv.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

#include <brain_scene_window.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

//=============================================================================================================
/**
 * @param[in] pair   Index of a dipole pair.
 *
 * @return The colour of the pair in the figures.
 */
Color pairColor(std::size_t pair)
{
    const std::array<Color, 8> palette{{{31, 119, 180}, {44, 160, 44}, {148, 103, 189}, {23, 190, 207}, {255, 127, 14}, {227, 119, 194}, {140, 86, 75}, {188, 189, 34}}};
    return palette[pair % palette.size()];
}

//=============================================================================================================
/**
 * Writes the dipole pairs RAP-MUSIC found on the cortex, each hemisphere from outside and from the midline: the
 * cluster of each dipole coloured by pair and an arrow along each dipole moment, sized by the correlation of its
 * pair and drawn just above the cortex.
 *
 * @param[in] pairs          The dipole pairs.
 * @param[in] fwd            The forward solution RAP-MUSIC scanned.
 * @param[in] surfaces       Surfaces of the hemispheres the dipoles are shown on.
 * @param[in] what           What was localized, for the caption.
 * @param[in] markScanned    Whether to tint the clusters RAP-MUSIC scanned, when they are only some regions.
 *
 * @return Whether the figure was written.
 */
bool writeDipolePairFigure(const std::vector<MUSICDipolePair<double>>& pairs, const Forward& fwd, FreeSurferSurfaceSet& surfaces, const std::string& what,
                           bool markScanned = false)
{
    // The dipoles on their vertices, the moments turned from the coordinate frame of the forward solution into MRI coordinates
    Eigen::Matrix3f toMri = Eigen::Matrix3f::Identity();
    if (fwd.coord_frame == FIFFV_COORD_HEAD) {
        toMri = fwd.mri_head_t.from == FIFFV_COORD_MRI ? Eigen::Matrix3f(fwd.mri_head_t.invrot()) : Eigen::Matrix3f(fwd.mri_head_t.rot());
    }
    std::array<std::vector<std::vector<VertexIndex>>, 2> seeds;
    std::array<std::vector<std::size_t>, 2> seedPair;
    std::array<std::vector<std::pair<VertexIndex, Eigen::Vector3f>>, 2> moments;
    // Where the figure puts the dipoles, for the check against the expected anatomy
    FigurePlacement placement;
    for (std::size_t p = 0; p < pairs.size(); ++p) {
        const MUSICDipolePair<double>& pair = pairs[p];
        for (const auto& [index, dipole] : {std::pair{pair.m_iIdx1, &pair.m_Dipole1}, std::pair{pair.m_iIdx2, &pair.m_Dipole2}}) {
            const auto located = fwd.src.locate(SourceIndex(index));
            if (!located) {
                Log::warning("Cannot locate dipole {} of pair {}: {}", index, p + 1, located.error().what());
                return false;
            }
            const auto h = static_cast<std::size_t>(located->hemi);
            const Eigen::Vector3f moment(static_cast<float>(dipole->phi_x()), static_cast<float>(dipole->phi_y()), static_cast<float>(dipole->phi_z()));
            seeds[h].push_back(located->vertices);
            seedPair[h].push_back(p);
            moments[h].emplace_back(located->vertex, static_cast<float>(pair.m_vCorrelation) * (toMri * moment).normalized());
            placement.add("dipole").on_vertex(located->hemi, located->vertex).with_name(std::format("pair {}", p + 1)).with_value(pair.m_vCorrelation);
        }
    }

    // Each hemisphere on its own, from outside and from the midline
    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    constexpr double kWidth = 480.0;
    constexpr double kHeight = 340.0;
    constexpr double kRow = 22.0;
    const double legendTop = 2 * kHeight + 6.0;
    Canvas canvas(2 * kWidth, legendTop + 6.0 + kRow * static_cast<double>(std::max<std::size_t>(pairs.size(), 1)), Color::white());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    canvas.set_pen(Color::black());
    std::string surfaceType;
    for (const auto& [index, surface] : surfaces.data()) {
        const auto h = static_cast<std::size_t>(surface.hemi() == 0 ? 0 : 1);
        std::vector<std::uint32_t> colors(static_cast<std::size_t>(surface.rr().rows()), 0u);
        const auto paint = [&colors](std::size_t v, Color c) {
            colors[v] = std::uint32_t{c.r} | (std::uint32_t{c.g} << 8) | (std::uint32_t{c.b} << 16) | (0xFFu << 24);
        };
        if (markScanned) {
            // The clusters RAP-MUSIC scanned, grown by three rings of neighbours
            const auto scanned = map_source_values(surface, fwd.src, Eigen::VectorXd::Ones(fwd.nsource), SurfaceSpread::grow(3));
            if (!scanned) {
                Log::warning("Cannot show the scanned clusters: {}", scanned.error().what());
                return false;
            }
            for (Eigen::Index v = 0; v < scanned->size(); ++v) {
                if ((*scanned)(v) > 0.0f) {
                    paint(static_cast<std::size_t>(v), Color{245, 220, 140});
                }
            }
        }
        // The cluster of each dipole grown by three rings of neighbours, valued by the number of its dipole
        Eigen::VectorXd dipoleNumbers(std::ssize(seeds[h]));
        for (Eigen::Index d = 0; d < dipoleNumbers.size(); ++d) {
            dipoleNumbers(d) = static_cast<double>(d + 1);
        }
        const auto region = spread_over_surface(surface, seeds[h], dipoleNumbers, SurfaceSpread::grow(3));
        if (!region) {
            Log::warning("Cannot show the dipoles: {}", region.error().what());
            return false;
        }
        for (Eigen::Index v = 0; v < region->size(); ++v) {
            if ((*region)(v) > 0.0f) {
                paint(static_cast<std::size_t>(v), pairColor(seedPair[h][static_cast<std::size_t>(std::lround((*region)(v))) - 1]));
            }
        }
        auto brainSurface = std::make_shared<BrainSurface>();
        brainSurface->fromSurface(surface);
        brainSurface->setHemi(static_cast<int>(h));
        brainSurface->setTissueType(BrainSurface::TissueBrain);
        brainSurface->applySourceEstimateColors(colors);
        surfaceType = surface.surf().empty() ? "inflated" : surface.surf();

        // Each arrow in a darker shade of the colour of its pair, so that it stands out on the cluster
        Dipole ecds;
        std::vector<Color> arrowColors;
        arrowColors.reserve(moments[h].size());
        for (std::size_t k = 0; k < moments[h].size(); ++k) {
            const auto& [vertex, moment] = moments[h][k];
            ECD ecd;
            ecd.valid = true;
            // Just above the cortex, so that the arrow shows on the opaque surface
            ecd.rd = surface.rr().row(vertex.value()).transpose() + 0.004f * surface.nn().row(vertex.value()).transpose();
            ecd.Q = moment;
            ecd.good = moment.norm();
            ecds.push_back(ecd);
            const Color color = pairColor(seedPair[h][k]);
            arrowColors.push_back(Color{static_cast<std::uint8_t>(color.r / 2), static_cast<std::uint8_t>(color.g / 2), static_cast<std::uint8_t>(color.b / 2), 255});
        }
        DipoleObject arrows;
        arrows.load(ecds, arrowColors);

        BrainSnapshot snapshot;
        snapshot.set_surface(std::format("{}_{}", h == 0 ? "lh" : "rh", surfaceType), brainSurface);
        snapshot.scene().dipoles.push_back(&arrows);
        snapshot.view().surfaceType = surfaceType;
        snapshot.view().overlayMode = ModeSourceEstimate;
        snapshot.view().zoom = 5.f;
        snapshot.set_background(Color::white());
        const std::array<std::pair<ViewPreset, const char*>, 2> views{{{h == 0 ? ViewPreset::Left : ViewPreset::Right, "lateral"}, {h == 0 ? ViewPreset::Right : ViewPreset::Left, "medial"}}};
        for (std::size_t i = 0; i < views.size(); ++i) {
            snapshot.view().preset = static_cast<int>(views[i].first);
            const auto image = std::make_shared<const Image>(snapshot.render(static_cast<int>(kWidth), static_cast<int>(kHeight), 2.0));
            const Rect target{static_cast<double>(i) * kWidth, static_cast<double>(h) * kHeight, kWidth, kHeight};
            canvas.draw_image(target, image, true);
            canvas.draw_text(Rect{target.x, target.y + 8.0, kWidth, 24.0}, Align::HCenter | Align::VCenter, std::format("{} hemisphere, {}", h == 0 ? "left" : "right", views[i].second));
        }
    }
    if (surfaceType.empty()) {
        return false;
    }
    for (std::size_t p = 0; p < pairs.size(); ++p) {
        const double y = legendTop + kRow * static_cast<double>(p);
        const Color color = pairColor(p);
        canvas.set_pen(color);
        canvas.set_brush(Brush::solid(color));
        canvas.draw_ellipse({40.0, y + kRow / 2.0}, 6.0, 6.0);
        canvas.set_pen(Color::black());
        const SourceLocation first = fwd.src.locate(SourceIndex(pairs[p].m_iIdx1)).value();
        const SourceLocation second = fwd.src.locate(SourceIndex(pairs[p].m_iIdx2)).value();
        canvas.draw_text(Rect{54.0, y, 2 * kWidth - 60.0, kRow}, Align::Left | Align::VCenter,
                         std::format("pair {}: {} and {}, subspace correlation {:.3f}", p + 1, first.name, second.name, pairs[p].m_vCorrelation));
        // Where the pair lies: the centroids of its clusters, in the coordinate frame of the source space
        const char* frame = first.position.frame() == FIFFV_COORD_HEAD ? "head" : first.position.frame() == FIFFV_COORD_MRI ? "MRI"
                                                                                                                            : "source space";
        std::cout << std::format("pair {}: {} at ({:.1f}, {:.1f}, {:.1f}) mm and {} at ({:.1f}, {:.1f}, {:.1f}) mm, {} coordinates; subspace correlation {:.3f}\n", p + 1,
                                 first.name, 1000.0f * first.position.r().x(), 1000.0f * first.position.r().y(), 1000.0f * first.position.r().z(), second.name,
                                 1000.0f * second.position.r().x(), 1000.0f * second.position.r().y(), 1000.0f * second.position.r().z(), frame, pairs[p].m_vCorrelation);
    }
    if (pairs.empty()) {
        canvas.draw_text(Rect{0.0, legendTop, 2 * kWidth, kRow}, Align::HCenter | Align::VCenter, "no dipole pair found");
    }
    const std::filesystem::path figure = FigureWriter::save(canvas.take(), "dipole_pairs",
                                                            std::format("RAP-MUSIC localized {} dipole pair{} in {}; on the {} surfaces{}, the cluster of each dipole is coloured by "
                                                                        "pair and an arrow in a darker shade of that colour points along each dipole moment, sized by the subspace correlation of its pair.",
                                                                        pairs.size(), pairs.size() == 1 ? "" : "s", what, surfaceType, markScanned ? ", with the scanned regions in light yellow" : ""));
    placement.save(figure);
    return !figure.empty();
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
    CommandLineParser parser("Compute Inverse Rap Music Example");
    parser.add_help_option();
    parser.add_option({{"fwd"}, "Path to the forward solution <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif"});
    parser.add_option({{"ave"}, "Path to the evoked/average <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif"});
    parser.add_option({{"cov"}, "Path to the noise covariance <file> that whitens the data.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-cov.fif"});
    parser.add_option({{"subjDir"}, "Path to subject <directory>.", "directory", appDir + "/../resources/data/MNE-sample-data/subjects"});
    parser.add_option({{"subj"}, "Selected <subject>.", "subject", "sample"});
    parser.add_option({{"stcOut"}, "Path to stc <file>, which is to be written.", "file", ""});
    parser.add_option({{"annotType"}, "Annotation type <type>.", "type", "aparc.a2009s"});
    parser.add_option({{"numDip"}, "<number> of dipole pairs to localize.", "number", "1"});
    parser.add_option({{"surfType"}, "Surface type <type>.", "type", "orig"});
    parser.add_option({{"doMovie"}, "Create overlapping movie.", "doMovie", "false"});
    parser.add_option({{"tmin"}, "Start of the <time> window RAP-MUSIC scans, in s.", "time", "0.05"});
    parser.add_option({{"tmax"}, "End of the <time> window RAP-MUSIC scans, in s.", "time", "0.15"});
    parser.add_option({{"backend"}, "Window of the brain scene: qt or sdl.", "name", "qt"});
    parser.process(argc, argv, "ex_inverse_rap_music", MNE_CPP_VERSION);

    //Load data
    std::string subject = parser.value("subj");
    std::string subjectDir = parser.value("subjDir");

    FreeSurferAnnotationSet t_annotationSet(subject, 2, parser.value("annotType"), path_from_utf8(subjectDir));
    FreeSurferSurfaceSet t_surfSet(subject, 2, parser.value("surfType"), path_from_utf8(subjectDir));

    std::string t_sFileNameStc = parser.value("stcOut");

    int numDipolePairs = to_int(parser.value("numDip")).value_or(0);

    bool doMovie = false;
    if (parser.value("doMovie") == "false" || parser.value("doMovie") == "0") {
        doMovie = false;
    } else if (parser.value("doMovie") == "true" || parser.value("doMovie") == "1") {
        doMovie = true;
    }

    Log::debug("Start calculation with stc: {}", t_sFileNameStc);

    // Load data
    // Baseline -200 to 0 ms, as mne.read_evokeds(baseline=(None, 0)), so the DC offsets do not enter the signal subspace
    Evoked evoked = read_evoked(path_from_utf8(parser.value("ave")), 1, {{-0.2f, 0.0f}}).value();

    std::cout << "evoked first " << evoked.first << "; last " << evoked.last << std::endl;

    Forward t_Fwd(path_from_utf8(parser.value("fwd")));
    if (t_Fwd.empty())
        return 1;


    //
    // Cluster forward solution;
    //
    Forward t_clusteredFwd = t_Fwd.cluster_forward_solution(t_annotationSet, 20); //40);

    //    std::cout << "Size " << t_clusteredFwd.sol->data.rows() << " x " << t_clusteredFwd.sol->data.cols() << std::endl;
    //    std::cout << "Clustered Fwd:\n" << t_clusteredFwd.sol->data.row(0) << std::endl;

    // RAP-MUSIC scans 50 to 150 ms by default, around the N100 peak, as MNE-Python's RAP-MUSIC example: over the whole
    // epoch the later response (around 170 ms) carries more power than the N100, and the signal subspace of one sought
    // pair is that later response
    const auto window = evoked.crop(to_double(parser.value("tmin")).value_or(0.05), to_double(parser.value("tmax")).value_or(0.15));
    if (!window) {
        Log::critical("{}", window.error().what());
        return 1;
    }
    // The movie scans the whole epoch in overlapping windows
    const Evoked& scanned = doMovie ? evoked : *window;

    // RAP-MUSIC compares the signal subspace with lead fields, so magnetometers (T), gradiometers (T/m) and EEG (V)
    // are whitened with the noise covariance first, as mne.beamformer.rap_music does; unwhitened, the channels with the
    // largest numbers decide and the dipoles land far from the auditory cortex
    const Covariance noiseCov = read_cov(parser.value("cov")).value().regularize(evoked.info, 0.1, 0.1, 0.1, true);
    //! [noise_whitener_usage]
    const auto whitener = NoiseWhitener::compute(t_clusteredFwd, noiseCov, evoked.info);
    if (!whitener) {
        Log::critical("{}", whitener.error().what());
        return 1;
    }
    Forward whitenedFwd = whitener->apply(t_clusteredFwd).value(); // the good channels, gain matrix whitened
    Evoked pickedEvoked = whitener->apply(scanned).value();        // the same channels, whitened alike
    //! [noise_whitener_usage]

    // The single dipoles of mne.beamformer.trap_music on every source of the forward solution, beside the pairs below
    //! [music_dipoles_usage]
    const Expected<MusicDipoles> music = fit_music_dipoles(t_Fwd.pick_types(true, false), *window, noiseCov, 2, MusicScan::Trap);
    if (music) {
        for (const MusicDipole& dipole : music->dipoles) {
            std::cout << std::format("{}: source {} at ({:.1f}, {:.1f}, {:.1f}) mm (head), subspace correlation {:.3f}\n", music_scan_name(MusicScan::Trap), dipole.source,
                                     dipole.position.x() * 1000.0, dipole.position.y() * 1000.0, dipole.position.z() * 1000.0, dipole.correlation);
        }
        std::cout << std::format("together they explain {:.1f} % of the whitened data\n", music->explained);
    }
    //! [music_dipoles_usage]

    RAPMUSIC t_rapMusic(whitenedFwd, false, numDipolePairs);

    int iWinSize = 200;
    if (doMovie) {
        t_rapMusic.setStcAttr(iWinSize, 0.6f);
    }

    SourceEstimate sourceEstimate = t_rapMusic.calculateInverse(pickedEvoked);

    if (doMovie) {
        //Select only the activations once
        MatrixXd dataPicked(sourceEstimate.data.rows(), int(std::floor(sourceEstimate.data.cols() / iWinSize)));

        for (int i = 0; i < dataPicked.cols(); ++i) {
            dataPicked.col(i) = sourceEstimate.data.col(i * iWinSize);
        }

        sourceEstimate.data = dataPicked;
    }

    if (sourceEstimate.empty())
        return 1;

    if (!t_sFileNameStc.empty()) {
        if (auto written = sourceEstimate.write(path_from_utf8(t_sFileNameStc)); !written) {
            Log::warning("{}", written.error().what());
        }
    }

    // Figures for the documentation: the dipole pairs of the evoked response, rendered without a window, then the example ends
    if (FigureWriter::enabled()) {
        std::vector<MUSICDipolePair<double>> pairs;
        t_rapMusic.calculateInverse(pickedEvoked.data, pairs);
        const bool written = writeDipolePairFigure(pairs, t_clusteredFwd, t_surfSet, std::format("the evoked response '{}' from {:.0f} to {:.0f} ms", evoked.comment, 1000.0f * window->times[0], 1000.0f * window->times[window->times.size() - 1]));
        return written ? 0 : 1;
    }

    // The toolkit-free brain scene; --backend qt (default) or sdl chooses its window
    BrainSceneTree sceneTree;
    // The window host of the backend: its event loop runs the tasks the view hands over from its loading threads
    const std::unique_ptr<WorkbenchHost> host = make_window_host(parser.value("backend"), "MNE-CPP brain scene");
    if (!host) {
        return 1;
    }
    BrainSceneView brainView(host_dispatcher(*host));
    BrainSceneTree* pModel = &sceneTree;
    BrainSceneView* pBrainView = &brainView;
    pBrainView->setTree(pModel);

    for (auto it = t_surfSet.data().cbegin(); it != t_surfSet.data().cend(); ++it) {
        int hIdx = it->first;
        std::string hemi = (it->second.hemi() == 0) ? "lh" : "rh";
        std::string surfType = it->second.surf().empty() ? "inflated" : it->second.surf();
        pModel->addSurface(parser.value("subj"), hemi, surfType, it->second);
        if (t_annotationSet.size() > hIdx)
            pModel->addAnnotation(parser.value("subj"), hemi, t_annotationSet[hIdx]);
    }

    pBrainView->callbacks().source_estimate_loaded = [&](int /*nTimePoints*/) {
        pBrainView->setSourceColormap("hot");
        pBrainView->setSourceThresholds(0.01f, 0.5f, 1.0f);
        pBrainView->setRealtimeLooping(true);
        pBrainView->setRealtimeInterval(17);
        pBrainView->startRealtimeStreaming();
    };
    // The view places each row on its vertex, those of a clustered estimate on the centroids of their clusters
    if (auto loaded = pBrainView->loadSourceEstimate(sourceEstimate, t_clusteredFwd.src); !loaded) {
        Log::critical("{}", loaded.error().what());
        return 1;
    }

    return run_window(*host, *pBrainView);
}
