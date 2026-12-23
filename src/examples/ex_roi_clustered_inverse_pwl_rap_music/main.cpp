//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     March, 2014
 * @brief    Restrict the forward solution to selected parcellation labels and localize dipole pairs with Powell RAP-MUSIC,
 *           on simulated EEG data whose sources are known.
 *
 * The forward solution of the MNE sample data is cut to four aparc.a2009s labels per hemisphere (G_precentral,
 * G_precuneus, S_cingul-Marginalis, S_postcentral) and clustered on them. To test localization against known
 * positions, simulate two sources through the EEG part of that restricted forward solution (fixed orientation along the
 * cortical normal, mne::simulate_stc_from_waveforms and mne::simulate_evoked), inside two of the eight labels, at the
 * source vertex nearest the centre of the label; the other six labels hold no source:
 *
 * | source | VertexIndex | aparc.a2009s / aparc label | MRI position (mm)    | time course        |
 * |--------|-------------|----------------------------|----------------------|--------------------|
 * | left   | lh 73742    | G_precentral / precentral  | (-37.0, -18.4, 79.6) | 40 nAm, 10 Hz sine |
 * | right  | rh 17927    | G_precuneus / precuneus    | (4.6, -64.1, 51.0)   | 60 nAm, 12 Hz sine |
 *
 * The 20 s of data are 40 windows of 300 samples (0.5 s) in four phases of 10 windows: both sources on (0 to 5 s),
 * the left only (5 to 10 s), the right only (10 to 15 s) and none (15 to 20 s); a source is on or off for whole
 * windows, so each window has a truth. The two sine waves, a mu rhythm on the motor cortex and an alpha rhythm on the
 * precuneus, differ by one cycle per window and are thus nearly orthogonal in every window, as RAP-MUSIC needs to tell
 * two sources apart.
 *
 * The noise is drawn from the noise covariance of the sample data (sample_audvis-cov.fif, the pre-stimulus baselines
 * of the recording; seed --seed): it has the level and the spatial structure of the recording's sensor and background
 * brain noise but no source of its own. The raw recording itself would not keep the truth: it carries evoked
 * responses, eye blinks and heartbeats from places nobody knows exactly, which would make part of what RAP-MUSIC finds
 * unknown. The EEG is referenced to the average and whitened with the regularised noise covariance (NoiseWhitener),
 * as mne.beamformer.rap_music prepares its data.
 *
 * SNR: the moments give each source a whitened SNR of 0.18 (left) and 0.14 (right, deeper, with the larger moment) in
 * its windows, the power of its whitened field over that of the whitened noise: weak on each of the 58 whitened
 * channels, but the energy of the source's whitened field in a window is three to four times the largest eigenvalue
 * of the whitened noise of the window, which a subspace scan has to exceed to see the source.
 *
 * The output gives, per phase, whether the strong pairs (subspace correlation of at least 0.9; on the few clusters of
 * the eight labels noise alone reaches up to about 0.8) have a dipole within 10 mm of each source that is on: the
 * centroids nearest the sources lie 7.9 and 6.3 mm away. scripts/parity/check_example_placement.py rebuilds the signal
 * with mne.apply_forward, runs mne.beamformer.rap_music on the same data (--simOut) and clustered forward solution
 * (--fwdOut) and compares (--pairsOut).
 *
 * With MNE_CPP_FIGURE_DIR set, the dipole pairs of the middle window of the first phase (both sources on) are
 * rendered on the inflated cortex on the CPU (BrainSnapshot) with the simulated sources in red and the scanned labels,
 * and the correlation of the pairs over the windows is plotted with the number of sources that are on; the example
 * exits instead of opening the interactive view.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
#include <mne/fs/fs.h>
#include <mne/fwd/fwd.h>
#include <mne/inv/inv.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

#include <brain_scene_window.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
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

/** Samples per window RAP-MUSIC scans. */
constexpr Eigen::Index kWindow = 300;
/** Windows per phase: both sources on, the left only, the right only, none. */
constexpr Eigen::Index kPhaseWindows = 10;
/** Number of phases. */
constexpr Eigen::Index kPhases = 4;
/** Subspace correlation from which a pair counts as strong: on the few clusters of the eight labels noise alone reaches up to about 0.8, a simulated source about 0.98. */
constexpr double kStrong = 0.9;
/** Distance in mm within which a dipole counts as at a simulated source: the centroids of the clustered grid around it. */
constexpr double kNearMm = 10.0;

//=============================================================================================================
/**
 * A source the example simulates: where it lies and how it oscillates.
 */
struct SimulatedSource
{
    int hemi;           /**< Hemisphere, 0 left, 1 right. */
    VertexIndex vertex; /**< Its vertex, a source of the forward solution. */
    double momentNAm;   /**< Amplitude of its moment in nAm. */
    double frequencyHz; /**< Frequency of its sine wave in Hz. */
};

/** The colour of the simulated sources in the figures, apart from the colours of the pairs. */
const Color kTruthColor{214, 39, 40};

/** The two simulated sources, on the left precentral gyrus and the right precuneus. */
const std::array<SimulatedSource, 2> kSources{{{0, VertexIndex(73742), 40.0, 10.0}, {1, VertexIndex(17927), 60.0, 12.0}}};

//=============================================================================================================
/**
 * @param[in] source   Index of a simulated source.
 * @param[in] window   Index of a window.
 *
 * @return Whether the source is on in the window: both in the first phase, the left in the second, the right in the
 *         third, none in the fourth.
 */
bool source_on(std::size_t source, Eigen::Index window)
{
    const Eigen::Index phase = window / kPhaseWindows;
    return phase == 0 || (phase == 1 && source == 0) || (phase == 2 && source == 1);
}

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
 * @param[in] annotation   Annotation of a hemisphere.
 * @param[in] vertex       A vertex of that hemisphere.
 *
 * @return The name of the label the vertex lies in.
 */
std::string label_name(const FreeSurferAnnotation& annotation, VertexIndex vertex)
{
    const int id = annotation.getLabelIds()(vertex.value());
    const FreeSurferColorTable colors = annotation.getColortable();
    const Eigen::VectorXi ids = colors.getLabelIds();
    for (Eigen::Index i = 0; i < ids.size(); ++i) {
        if (ids(i) == id) {
            return colors.getNames()[static_cast<std::size_t>(i)];
        }
    }
    return "unknown";
}

//=============================================================================================================
/**
 * @param[in] fwd        The forward solution whose source space the position belongs to.
 * @param[in] position   A position of that source space.
 *
 * @return The position in MRI coordinates in mm.
 */
Eigen::Vector3f mri_mm(const Forward& fwd, const Position& position)
{
    if (position.frame() == FIFFV_COORD_MRI) {
        return 1000.0f * position.r();
    }
    mne::Transform toMri = fwd.mri_head_t;
    if (toMri.from == FIFFV_COORD_MRI) {
        toMri.invert_transform();
    }
    const auto moved = toMri.apply(position);
    if (!moved) {
        Log::warning("{}", moved.error().what());
        return Eigen::Vector3f::Constant(std::numeric_limits<float>::quiet_NaN());
    }
    return 1000.0f * moved->r();
}

//=============================================================================================================
/**
 * @param[in] fwd      A forward solution.
 * @param[in] source   A simulated source.
 *
 * @return The position of the source's vertex, in the coordinate frame of the source space.
 */
Position source_position(const Forward& fwd, const SimulatedSource& source)
{
    return Position(fwd.src[source.hemi].rr.row(source.vertex.value()).transpose(), fwd.src[source.hemi].coord_frame);
}

//=============================================================================================================
/**
 * @param[in] fwd     The clustered forward solution RAP-MUSIC scanned.
 * @param[in] index   A source of it, the cluster a dipole was found on.
 *
 * @return For each simulated source in the hemisphere of the dipole, the distance in mm between the dipole's
 *         centroid and the source; the other source counts as infinitely far.
 */
std::array<double, 2> distances_mm(const Forward& fwd, int index)
{
    std::array<double, 2> distances{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    const auto located = fwd.src.locate(SourceIndex(index));
    if (!located) {
        return distances;
    }
    for (std::size_t s = 0; s < kSources.size(); ++s) {
        if (kSources[s].hemi == located->hemi) {
            distances[s] = 1000.0 * static_cast<double>((located->position.r() - source_position(fwd, kSources[s]).r()).norm());
        }
    }
    return distances;
}

//=============================================================================================================
/**
 * Writes the dipole pairs RAP-MUSIC found on the cortex, each hemisphere from outside and from the midline: the
 * cluster of each dipole coloured by pair, an arrow along each dipole moment, sized by the correlation of its pair and
 * drawn just above the cortex, the simulated sources in red and the scanned clusters in light yellow.
 *
 * @param[in] pairs          The dipole pairs.
 * @param[in] fwd            The forward solution RAP-MUSIC scanned.
 * @param[in] surfaces       Surfaces of the hemispheres the dipoles are shown on.
 * @param[in] what           What was localized, for the caption.
 * @param[in] sourcesOn      Which simulated sources are on in the data.
 * @param[in] truthLabel     Where the simulated sources are, for the legend.
 *
 * @return Whether the figure was written.
 */
bool writeDipolePairFigure(const std::vector<MUSICDipolePair<double>>& pairs, const Forward& fwd, FreeSurferSurfaceSet& surfaces, const std::string& what,
                           const std::array<bool, 2>& sourcesOn, const std::string& truthLabel)
{
    // The dipoles on their vertices, the moments turned from the coordinate frame of the forward solution into MRI coordinates
    Eigen::Matrix3f toMri = Eigen::Matrix3f::Identity();
    if (fwd.coord_frame == FIFFV_COORD_HEAD) {
        toMri = fwd.mri_head_t.from == FIFFV_COORD_MRI ? Eigen::Matrix3f(fwd.mri_head_t.invrot()) : Eigen::Matrix3f(fwd.mri_head_t.rot());
    }
    std::array<std::vector<std::vector<VertexIndex>>, 2> seeds;
    std::array<std::vector<std::size_t>, 2> seedPair;
    std::array<std::vector<std::pair<VertexIndex, Eigen::Vector3f>>, 2> moments;
    // Where the figure puts the dipoles and the simulated sources, for the check against the expected anatomy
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
    for (std::size_t s = 0; s < kSources.size(); ++s) {
        if (sourcesOn[s]) {
            placement.add("true_source").on_vertex(kSources[s].hemi, kSources[s].vertex).with_name(std::format("{} source", kSources[s].hemi == 0 ? "left" : "right"));
        }
    }

    // Each hemisphere on its own, from outside and from the midline
    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    constexpr double kWidth = 480.0;
    constexpr double kHeight = 340.0;
    constexpr double kRow = 22.0;
    const double legendTop = 2 * kHeight + 6.0;
    Canvas canvas(2 * kWidth, legendTop + 6.0 + kRow * static_cast<double>(std::max<std::size_t>(pairs.size(), 1) + 1), Color::white());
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
        // The simulated sources of this hemisphere that are on, a red spot of three rings of neighbours
        std::vector<std::vector<VertexIndex>> truth;
        for (std::size_t s = 0; s < kSources.size(); ++s) {
            if (sourcesOn[s] && static_cast<std::size_t>(kSources[s].hemi) == h) {
                truth.push_back({kSources[s].vertex});
            }
        }
        if (!truth.empty()) {
            const auto spot = spread_over_surface(surface, truth, Eigen::VectorXd::Ones(std::ssize(truth)), SurfaceSpread::grow(3));
            if (!spot) {
                Log::warning("Cannot show the simulated sources: {}", spot.error().what());
                return false;
            }
            for (Eigen::Index v = 0; v < spot->size(); ++v) {
                if ((*spot)(v) > 0.0f) {
                    paint(static_cast<std::size_t>(v), kTruthColor);
                }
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
        // Where the pair lies: the centroids of its clusters, in MRI coordinates
        const Eigen::Vector3f a = mri_mm(fwd, first.position);
        const Eigen::Vector3f b = mri_mm(fwd, second.position);
        std::cout << std::format("pair {}: {} at MRI ({:.1f}, {:.1f}, {:.1f}) mm and {} at MRI ({:.1f}, {:.1f}, {:.1f}) mm; subspace correlation {:.3f}\n", p + 1,
                                 first.name, a.x(), a.y(), a.z(), second.name, b.x(), b.y(), b.z(), pairs[p].m_vCorrelation);
    }
    if (pairs.empty()) {
        canvas.draw_text(Rect{0.0, legendTop, 2 * kWidth, kRow}, Align::HCenter | Align::VCenter, "no dipole pair found");
    }
    const double truthRow = legendTop + kRow * static_cast<double>(std::max<std::size_t>(pairs.size(), 1));
    canvas.set_pen(kTruthColor);
    canvas.set_brush(Brush::solid(kTruthColor));
    canvas.draw_ellipse({40.0, truthRow + kRow / 2.0}, 6.0, 6.0);
    canvas.set_pen(Color::black());
    canvas.draw_text(Rect{54.0, truthRow, 2 * kWidth - 60.0, kRow}, Align::Left | Align::VCenter, std::format("simulated sources: {}", truthLabel));
    const std::filesystem::path figure = FigureWriter::save(canvas.take(), "dipole_pairs",
                                                            std::format("RAP-MUSIC localized {} dipole pair{} in {}; on the {} surfaces, the cluster of each dipole is coloured by "
                                                                        "pair, an arrow in a darker shade of that colour points along each dipole moment, sized by the subspace "
                                                                        "correlation of its pair, the simulated sources are red and the scanned labels light yellow.",
                                                                        pairs.size(), pairs.size() == 1 ? "" : "s", what, surfaceType));
    placement.save(figure);
    return !figure.empty();
}

//=============================================================================================================
/**
 * Writes the subspace correlation of each pair over the windows with the number of simulated sources that are on.
 *
 * @param[in] found     The pairs of each window.
 * @param[in] centres   The centre of each window in seconds.
 * @param[in] shown     The window whose pairs are shown on the cortex.
 *
 * @return Whether the figure was written.
 */
bool write_correlation_figure(const std::vector<std::vector<MUSICDipolePair<double>>>& found, const std::vector<double>& centres, std::size_t shown)
{
    std::size_t maxPairs = 0;
    for (const auto& pairs : found) {
        maxPairs = std::max(maxPairs, pairs.size());
    }
    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    LineChart chart;
    chart.set_title("RAP-MUSIC subspace correlation per window");
    chart.set_x_label("time (s)");
    chart.set_y_label("subspace correlation");
    for (std::size_t p = 0; p < maxPairs; ++p) {
        std::vector<double> correlation(found.size(), 0.0);
        for (std::size_t w = 0; w < found.size(); ++w) {
            if (p < found[w].size()) {
                correlation[w] = found[w][p].m_vCorrelation;
            }
        }
        chart.add_series(centres, correlation, std::format("pair {}", p + 1), pairColor(p));
    }
    std::vector<double> sourcesOn(found.size(), 0.0);
    for (std::size_t w = 0; w < found.size(); ++w) {
        for (std::size_t s = 0; s < kSources.size(); ++s) {
            sourcesOn[w] += source_on(s, static_cast<Eigen::Index>(w)) ? 0.5 : 0.0;
        }
    }
    chart.add_series(centres, sourcesOn, "simulated sources on / 2", Color{120, 120, 120}, LineStyle::Dash);
    chart.add_series({centres.front(), centres.back()}, {kStrong, kStrong}, std::format("strong pairs from {:.1f}", kStrong), Color{190, 190, 190}, LineStyle::DashDot);
    chart.add_series({centres[shown], centres[shown]}, {0.0, 1.0}, "window shown on the cortex", Color{0, 0, 0}, LineStyle::Dot);
    return !FigureWriter::save(chart.render(900, 460, metrics, font), "correlation_per_window",
                               std::format("Subspace correlation of each dipole pair RAP-MUSIC found in the {} windows of {} samples of the simulated EEG data, in the "
                                           "order found (0 where fewer pairs were found); the dashed grey line is the number of simulated sources that are on, "
                                           "halved: both from 0 to 5 s, the left from 5 to 10 s, the right from 10 to 15 s, none from 15 to 20 s; the "
                                           "dash-dotted line marks the correlation from which a pair counts as strong and the dotted line the window whose pairs "
                                           "are shown on the cortex.",
                                           found.size(), kWindow))
                .empty();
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
    CommandLineParser parser("ROI clustered Powell RAP-MUSIC on simulated EEG data Example");
    parser.add_help_option();
    parser.add_option({{"fileIn"}, "The measurement <file> whose channels, bad channels and projectors the simulated data get.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif"});
    parser.add_option({{"fwd"}, "Path to forward solution <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif"});
    parser.add_option({{"cov"}, "Path to the noise covariance <file> the noise is drawn from and that whitens the data.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-cov.fif"});
    parser.add_option({{"surfType"}, "Surface type <type> the figures show; the inflated surface opens the sulci and the Sylvian fissure.", "type", "inflated"});
    parser.add_option({{"annotType"}, "Annotation type <type> the forward solution is clustered on.", "type", "aparc.a2009s"});
    parser.add_option({{"subject"}, "Selected subject <subject>.", "subject", "sample"});
    parser.add_option({{"subjectPath"}, "Selected subject path <subjectPath>.", "subjectPath", appDir + "/../resources/data/MNE-sample-data/subjects"});
    parser.add_option({{"stcOut"}, "Path to stc <file>, which is to be written.", "file", ""});
    parser.add_option({{"simOut"}, "Path to a -ave.fif <file> the simulated data are written to: the signal, and the signal plus noise.", "file", ""});
    parser.add_option({{"fwdOut"}, "Path to a -fwd.fif <file> the clustered forward solution is written to, before whitening.", "file", ""});
    parser.add_option({{"pairsOut"}, "Path to a CSV <file> the dipole pairs of every window are written to.", "file", ""});
    parser.add_option({{"numDip"}, "<number> of dipole pairs to localize.", "number", "2"});
    parser.add_option({{"seed"}, "Seed of the simulated noise.", "seed", "42"});
    parser.add_option({{"backend"}, "Window of the brain scene: qt or sdl.", "name", "qt"});

    parser.process(argc, argv, "ex_roi_clustered_inverse_pwl_rap_music", MNE_CPP_VERSION);

    const std::filesystem::path subjectsDir = path_from_utf8(parser.value("subjectPath"));
    FreeSurferSurfaceSet t_surfSet(parser.value("subject"), 2, parser.value("surfType"), subjectsDir);
    FreeSurferAnnotationSet t_annotationSet(parser.value("subject"), 2, parser.value("annotType"), subjectsDir);
    const FreeSurferAnnotationSet aparc(parser.value("subject"), 2, "aparc", subjectsDir);
    const int numDipolePairs = to_int(parser.value("numDip")).value_or(2);
    const int seed = to_int(parser.value("seed")).value_or(42);

    Forward t_Fwd(path_from_utf8(parser.value("fwd")));
    if (t_Fwd.empty()) {
        return 1;
    }
    // The forward solution cut to four aparc.a2009s labels per hemisphere
    std::vector<Label> t_qListLabels;
    std::vector<RowVector4i> t_qListRGBAs;
    t_annotationSet.toLabels(t_surfSet, t_qListLabels, t_qListRGBAs);
    std::vector<Label> t_qListLabelSelection;
    for (const std::size_t index : std::array<std::size_t, 8>{28, 29, 45, 66, 103, 104, 120, 141}) {
        t_qListLabelSelection.push_back(t_qListLabels[index]);
    }
    std::string scannedLabels;
    for (const Label& label : t_qListLabelSelection) {
        scannedLabels += std::format("{}{} {}", scannedLabels.empty() ? "" : ", ", label.hemi == 0 ? "lh" : "rh", label.name);
    }
    std::cout << std::format("Scanned labels: {}\n", scannedLabels);
    t_Fwd = t_Fwd.pick_regions(t_qListLabelSelection);

    // The measurement info: channels, bad channels and the SSP projectors of the recording
    Raw raw = read_raw_fif(parser.value("fileIn")).value();
    raw.activate_projections();

    // The EEG is referenced to the average, as the forward solution of potentials needs and mne.beamformer.rap_music
    // requires (mne.set_eeg_reference(projection=True)); the projector enters the whitener, which removes the common
    // mode from the data and the lead fields alike
    MatrixXd unchanged;
    set_eeg_reference(unchanged, raw.info, {}, true);
    for (Projection& projection : raw.info.projs) {
        if (projection.kind == FIFFV_PROJ_ITEM_EEG_AVREF) {
            projection.active = true;
        }
    }

    // The EEG channels that are not bad, in the order of the forward solution
    RowVectorXi picks = raw.info.pick_types(false, true, false, {}, raw.info.bads);
    StringList pickedNames;
    pickedNames.reserve(static_cast<std::size_t>(picks.size()));
    for (Eigen::Index k = 0; k < picks.size(); ++k) {
        pickedNames.push_back(raw.info.ch_names[static_cast<std::size_t>(picks(k))]);
    }
    t_Fwd = t_Fwd.pick_channels(pickedNames);

    //########################################################################################
    // Simulation: two sources on known vertices, noise of the recording

    const float tstep = 1.0f / raw.info.sfreq;
    const Eigen::Index nWindows = kPhases * kPhaseWindows;
    const Eigen::Index nSamples = nWindows * kWindow;
    MatrixXd waveforms = MatrixXd::Zero(std::ssize(kSources), nSamples);
    for (std::size_t s = 0; s < kSources.size(); ++s) {
        for (Eigen::Index t = 0; t < nSamples; ++t) {
            if (source_on(s, t / kWindow)) {
                waveforms(static_cast<Eigen::Index>(s), t) = 1e-9 * kSources[s].momentNAm * std::sin(2.0 * std::numbers::pi * kSources[s].frequencyHz * static_cast<double>(t) * tstep);
            }
        }
    }
    const SourceEstimate simulated = simulate_stc_from_waveforms(waveforms, {{kSources[0].vertex}, {kSources[1].vertex}}, t_Fwd.src.get_vertno(), 0.0f, tstep);
    const Covariance rawCov = read_cov(parser.value("cov")).value();
    const Evoked signal = simulate_evoked_noiseless(t_Fwd, simulated, raw.info);
    Evoked measured = simulate_evoked(t_Fwd, simulated, raw.info, rawCov, 1, seed);
    if (signal.data.size() == 0 || measured.data.rows() != signal.data.rows()) {
        Log::critical("Cannot simulate the data.");
        return 1;
    }

    std::cout << std::format("Simulated {} s of EEG data ({} channels, {} windows of {} samples), noise drawn from {} (seed {}):\n",
                             static_cast<double>(nSamples) * tstep, measured.data.rows(), nWindows, kWindow, path_from_utf8(parser.value("cov")).filename().string(), seed);
    std::string truth;
    for (const SimulatedSource& source : kSources) {
        const Eigen::Vector3f mm = mri_mm(t_Fwd, source_position(t_Fwd, source));
        truth += std::format("{}{} vertex {} ({})", truth.empty() ? "" : " and ", source.hemi == 0 ? "lh" : "rh", source.vertex.value(), label_name(aparc[source.hemi], source.vertex));
        std::cout << std::format("  {} vertex {}: aparc {}, aparc.a2009s {}, MRI ({:.1f}, {:.1f}, {:.1f}) mm, {:.0f} nAm at {:.0f} Hz\n", source.hemi == 0 ? "lh" : "rh",
                                 source.vertex.value(), label_name(aparc[source.hemi], source.vertex), label_name(t_annotationSet[source.hemi], source.vertex),
                                 mm.x(), mm.y(), mm.z(), source.momentNAm, source.frequencyHz);
    }
    if (const std::string simOut = parser.value("simOut"); !simOut.empty()) {
        EvokedSet written;
        written.info = measured.info;
        written.evoked = {signal, measured};
        written.evoked[0].comment = "simulated signal";
        written.evoked[1].comment = "simulated signal plus noise";
        if (auto saved = write_evokeds(path_from_utf8(simOut), written); !saved) {
            Log::warning("{}", saved.error().what());
        }
    }

    //########################################################################################
    // RAP MUSIC Source Estimate

    // Cluster forward solution
    Forward t_clusteredFwd = t_Fwd.cluster_forward_solution(t_annotationSet, 20);
    if (const std::string fwdOut = parser.value("fwdOut"); !fwdOut.empty()) {
        if (auto saved = t_clusteredFwd.write(path_from_utf8(fwdOut)); !saved) {
            Log::warning("{}", saved.error().what());
        }
    }

    // How far the clustered grid lies from the simulated sources: the centroid of the cluster that holds each source
    for (const SimulatedSource& source : kSources) {
        const auto& info = t_clusteredFwd.src.hemisphereAt(source.hemi)->cluster_info;
        double nearest = std::numeric_limits<double>::infinity();
        for (std::size_t c = 0; c < info.clusterVertnos.size(); ++c) {
            const Eigen::Vector3f centroid = t_clusteredFwd.src[source.hemi].rr.row(t_clusteredFwd.src[source.hemi].vertno[c].value()).transpose();
            const double gap = 1000.0 * static_cast<double>((centroid - source_position(t_clusteredFwd, source).r()).norm());
            nearest = std::min(nearest, gap);
            if (std::ranges::find(info.clusterVertnos[c], source.vertex) != info.clusterVertnos[c].end()) {
                std::cout << std::format("  {} vertex {} lies in the cluster '{}' of {} sources, whose centroid (vertex {}) is {:.1f} mm away", source.hemi == 0 ? "lh" : "rh",
                                         source.vertex.value(), info.clusterLabelNames[c], info.clusterVertnos[c].size(), t_clusteredFwd.src[source.hemi].vertno[c].value(), gap);
            }
        }
        std::cout << std::format("; the nearest centroid is {:.1f} mm away\n", nearest);
    }

    // RAP-MUSIC compares the signal subspace with lead fields: the EEG is whitened with the noise covariance first, as
    // mne.beamformer.rap_music does, which decorrelates the sensor noise; bad channels are left out
    const Covariance noiseCov = rawCov.regularize(raw.info, 0.1, 0.1, 0.1, true);
    const auto whitener = NoiseWhitener::compute(t_clusteredFwd, noiseCov, raw.info);
    if (!whitener) {
        Log::critical("{}", whitener.error().what());
        return 1;
    }
    t_clusteredFwd = whitener->apply(t_clusteredFwd).value();
    const MatrixXd data = whitener->apply(measured.data, measured.info.ch_names).value();
    const MatrixXd whiteSignal = whitener->apply(signal.data, signal.info.ch_names).value();
    const MatrixXd whiteNoise = data - whiteSignal;

    // The SNR of each source in its windows: power of its whitened field over that of the whitened noise; and how far
    // the energy of its field in a window stands above the largest eigenvalue of the noise of the window, which a
    // subspace scan has to exceed to see the source
    for (std::size_t s = 0; s < kSources.size(); ++s) {
        std::vector<std::vector<VertexIndex>> active(2);
        active[static_cast<std::size_t>(kSources[s].hemi)] = {kSources[s].vertex};
        const SourceEstimate alone = simulate_stc_from_waveforms(waveforms.row(static_cast<Eigen::Index>(s)), active, t_Fwd.src.get_vertno(), 0.0f, tstep);
        const MatrixXd field = whitener->apply(simulate_evoked_noiseless(t_Fwd, alone, raw.info).data, signal.info.ch_names).value();
        double fieldPower = 0.0;
        double noisePower = 0.0;
        double ratio = 0.0;
        int windows = 0;
        for (Eigen::Index w = 0; w < nWindows; ++w) {
            if (source_on(s, w)) {
                const MatrixXd noise = whiteNoise.middleCols(w * kWindow, kWindow);
                const double energy = field.middleCols(w * kWindow, kWindow).squaredNorm();
                fieldPower += energy;
                noisePower += noise.squaredNorm();
                ratio += energy / Eigen::SelfAdjointEigenSolver<MatrixXd>(noise.transpose() * noise, Eigen::EigenvaluesOnly).eigenvalues().maxCoeff();
                ++windows;
            }
        }
        std::cout << std::format("  whitened SNR of the {} source in its windows: {:.3f}; the energy of its whitened field in a window is {:.1f} times the "
                                 "largest eigenvalue of the whitened noise of the window\n",
                                 kSources[s].hemi == 0 ? "lh" : "rh", fieldPower / noisePower, ratio / windows);
    }

    PowellRAPMUSIC t_pwlRapMusic(t_clusteredFwd, false, numDipolePairs);

    // The pairs of each window, and the estimate: each dipole's moment times the correlation of its pair over its window
    SourceEstimate sourceEstimate(MatrixXd::Zero(t_clusteredFwd.nsource, nSamples), t_clusteredFwd.src.all_vertices(), 0.0f, tstep);
    sourceEstimate.nVerticesLh = static_cast<int>(t_clusteredFwd.src[0].vertno.size());
    std::vector<std::vector<MUSICDipolePair<double>>> found;
    std::vector<double> centres;
    for (Eigen::Index w = 0; w < nWindows; ++w) {
        std::vector<MUSICDipolePair<double>> pairs;
        t_pwlRapMusic.calculateInverse(data.middleCols(w * kWindow, kWindow), pairs);
        for (const MUSICDipolePair<double>& pair : pairs) {
            for (const auto& [index, dipole] : {std::pair{pair.m_iIdx1, &pair.m_Dipole1}, std::pair{pair.m_iIdx2, &pair.m_Dipole2}}) {
                const double amplitude = std::sqrt(dipole->phi_x() * dipole->phi_x() + dipole->phi_y() * dipole->phi_y() + dipole->phi_z() * dipole->phi_z()) * pair.m_vCorrelation;
                sourceEstimate.data.block(index, w * kWindow, 1, kWindow).setConstant(amplitude);
            }
        }
        centres.push_back(tstep * (static_cast<double>(w * kWindow) + 0.5 * static_cast<double>(kWindow)));
        found.push_back(std::move(pairs));
    }

    // The truth of each phase: whether a strong pair has a dipole near each source that is on, and whether every strong
    // pair has a dipole near a source that is on
    const std::array<const char*, kPhases> phaseNames{{"both sources on", "left source on", "right source on", "no source on"}};
    for (Eigen::Index phase = 0; phase < kPhases; ++phase) {
        std::array<std::vector<double>, 2> nearest;
        std::vector<double> correlation;
        int strong = 0;
        int stray = 0;
        for (Eigen::Index w = phase * kPhaseWindows; w < (phase + 1) * kPhaseWindows; ++w) {
            const auto& pairs = found[static_cast<std::size_t>(w)];
            correlation.push_back(pairs.empty() ? 0.0 : pairs[0].m_vCorrelation);
            std::array<double, 2> best{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
            for (const MUSICDipolePair<double>& pair : pairs) {
                if (pair.m_vCorrelation < kStrong) {
                    continue;
                }
                ++strong;
                bool atSource = false;
                for (const int index : {pair.m_iIdx1, pair.m_iIdx2}) {
                    const std::array<double, 2> d = distances_mm(t_clusteredFwd, index);
                    for (std::size_t s = 0; s < kSources.size(); ++s) {
                        best[s] = std::min(best[s], d[s]);
                        atSource = atSource || (source_on(s, w) && d[s] <= kNearMm);
                    }
                }
                stray += atSource ? 0 : 1;
            }
            for (std::size_t s = 0; s < kSources.size(); ++s) {
                if (source_on(s, w)) {
                    nearest[s].push_back(best[s]);
                }
            }
        }
        const auto median = [](std::vector<double> values) {
            std::ranges::nth_element(values, values.begin() + std::ssize(values) / 2);
            return values[values.size() / 2];
        };
        std::string where;
        for (std::size_t s = 0; s < kSources.size(); ++s) {
            if (!nearest[s].empty()) {
                const auto within = std::ranges::count_if(nearest[s], [](double d) { return d <= kNearMm; });
                where += std::format("; the {} source has a dipole of a strong pair within {:.0f} mm in {} of {} windows (median {:.1f} mm)", kSources[s].hemi == 0 ? "lh" : "rh", kNearMm,
                                     within, nearest[s].size(), median(nearest[s]));
            }
        }
        std::cout << std::format("{:.0f} to {:.0f} s, {}: pair 1 correlation median {:.3f}; {} strong pairs (correlation >= {:.1f}), {} without a dipole within {:.0f} mm of a source that is on{}\n",
                                 static_cast<double>(phase * kPhaseWindows * kWindow) * tstep, static_cast<double>((phase + 1) * kPhaseWindows * kWindow) * tstep,
                                 phaseNames[static_cast<std::size_t>(phase)], median(correlation), strong, kStrong, stray, kNearMm, where);
    }

    if (const std::string pairsOut = parser.value("pairsOut"); !pairsOut.empty()) {
        std::ofstream csv(path_from_utf8(pairsOut));
        csv << "window,start_s,lh_on,rh_on,pair,hemi1,vertex1,hemi2,vertex2,correlation\n";
        for (std::size_t w = 0; w < found.size(); ++w) {
            for (std::size_t p = 0; p < found[w].size(); ++p) {
                const SourceLocation first = t_clusteredFwd.src.locate(SourceIndex(found[w][p].m_iIdx1)).value();
                const SourceLocation second = t_clusteredFwd.src.locate(SourceIndex(found[w][p].m_iIdx2)).value();
                csv << std::format("{},{:.6f},{},{},{},{},{},{},{},{:.6f}\n", w, static_cast<double>(w) * static_cast<double>(kWindow) * tstep, source_on(0, static_cast<Eigen::Index>(w)) ? 1 : 0,
                                   source_on(1, static_cast<Eigen::Index>(w)) ? 1 : 0, p + 1, first.hemi == 0 ? "lh" : "rh", first.vertex.value(), second.hemi == 0 ? "lh" : "rh",
                                   second.vertex.value(), found[w][p].m_vCorrelation);
            }
        }
    }

    if (!parser.value("stcOut").empty()) {
        if (auto written = sourceEstimate.write(path_from_utf8(parser.value("stcOut"))); !written) {
            Log::warning("{}", written.error().what());
        }
    }

    // Figures for the documentation: the pairs of the middle window of the first phase, both sources on, then the example ends
    if (FigureWriter::enabled()) {
        const std::size_t shown = kPhaseWindows / 2;
        const auto start = static_cast<double>(shown) * static_cast<double>(kWindow) * tstep;
        const bool written = writeDipolePairFigure(found[shown], t_clusteredFwd, t_surfSet,
                                                   std::format("the window {:.2f} to {:.2f} s of the simulated EEG data, average referenced and whitened, both sources on", start, start + static_cast<double>(kWindow) * tstep),
                                                   {source_on(0, static_cast<Eigen::Index>(shown)), source_on(1, static_cast<Eigen::Index>(shown))}, truth) &&
            write_correlation_figure(found, centres, shown);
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
        pModel->addSurface(parser.value("subject"), hemi, surfType, it->second);
        if (t_annotationSet.size() > hIdx)
            pModel->addAnnotation(parser.value("subject"), hemi, t_annotationSet[hIdx]);
    }

    pBrainView->callbacks().source_estimate_loaded = [&](int /*nTimePoints*/) {
        pBrainView->startRealtimeStreaming();
    };
    // The view places each row on its vertex, those of a clustered estimate on the centroids of their clusters
    if (auto loaded = pBrainView->loadSourceEstimate(sourceEstimate, t_clusteredFwd.src); !loaded) {
        Log::critical("{}", loaded.error().what());
        return 1;
    }

    return run_window(*host, *pBrainView);
}
