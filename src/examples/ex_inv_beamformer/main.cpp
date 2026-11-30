//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Inverse library: LCMV and DICS beamformers and the RAP-MUSIC family of dipole scanners.
 *
 * Two sources in lh.V1 (20 and 30 nAm, normal orientation) are added to the
 * sample noise covariance. LCMV and DICS must find them with the power
 * mne.beamformer.apply_lcmv_cov / apply_dics_csd computes on the same input;
 * RAP-MUSIC, PWL-RAP-MUSIC and TRAP-MUSIC must recover them from noise-free data,
 * where the true sources are the oracle. Exits non-zero on any mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/beamformer/inv_beamformer.h>
#include <mne/base/string_utils.h>
#include <mne/inv/beamformer/inv_dics.h>
#include <mne/inv/beamformer/inv_lcmv.h>
#include <mne/inv/inv_source_estimate.h>
#include <mne/inv/rap_music/inv_dipole.h>
#include <mne/inv/rap_music/inv_pwl_rap_music.h>
#include <mne/inv/rap_music/inv_rap_music.h>
#include <mne/inv/rap_music/inv_trap_music.h>
#include <mne/mne/mne_forward_solution.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/evoked.h>
#include <mne/fs/fs_label.h>
#include <mne/fs/fs_surface.h>
#include <mne/base/log.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/meshfactory.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/colormap.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QFile>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <print>
#include <queue>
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

bool isPair(const InvDipolePair<double>& pair, int a, int b)
{
    return std::min(pair.m_iIdx1, pair.m_iIdx2) == std::min(a, b) && std::max(pair.m_iIdx1, pair.m_iIdx2) == std::max(a, b);
}

/** The vertices of a surface and their neighbours along the edges of the mesh. */
struct SurfaceGraph
{
    MatrixX3f rr;                    /**< Vertex positions. */
    std::vector<VectorXi> neighbors; /**< Neighbours of each vertex. */
};

//=============================================================================================================
/**
 * @param[in] surface   A surface.
 *
 * @return The vertices of @p surface and their neighbours.
 */
SurfaceGraph graph_of(const viz::BrainSurface& surface)
{
    return {surface.vertexPositions(), surface.computeNeighbors()};
}

//=============================================================================================================
/**
 * Spreads values given at some vertices over the surface: every vertex within @p reach of a source, measured along
 * the edges of the mesh, takes the value of the nearest source; @p smoothing rounds of averaging over the
 * neighbours then soften the borders between sources.
 *
 * @param[in] graph       The surface.
 * @param[in] vertices    Vertex numbers of the sources.
 * @param[in] values      One value per source.
 * @param[in] reach       Largest distance from a source in metres.
 * @param[in] smoothing   Rounds of neighbour averaging.
 *
 * @return One value per vertex of the surface, 0 out of reach.
 */
VectorXf spread_over_surface(const SurfaceGraph& graph, const VectorXi& vertices, const VectorXd& values, float reach, int smoothing)
{
    const MatrixX3f& rr = graph.rr;
    VectorXf distance = VectorXf::Constant(rr.rows(), std::numeric_limits<float>::max());
    VectorXf spread = VectorXf::Zero(rr.rows());
    using Item = std::pair<float, Index>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
    for (Index s = 0; s < std::min(vertices.size(), values.size()); ++s) {
        const Index v = vertices(s);
        if (v >= 0 && v < rr.rows()) {
            distance(v) = 0.0f;
            spread(v) = static_cast<float>(values(s));
            queue.emplace(0.0f, v);
        }
    }
    while (!queue.empty()) {
        const auto [d, v] = queue.top();
        queue.pop();
        if (d > distance(v)) {
            continue;
        }
        for (const int n : graph.neighbors[static_cast<std::size_t>(v)]) {
            const float next = d + (rr.row(v) - rr.row(n)).norm();
            if (next < distance(n) && next <= reach) {
                distance(n) = next;
                spread(n) = spread(v);
                queue.emplace(next, n);
            }
        }
    }
    for (int step = 0; step < smoothing; ++step) {
        VectorXf smoothed = spread;
        for (Index v = 0; v < rr.rows(); ++v) {
            if (distance(v) <= reach) {
                const VectorXi& around = graph.neighbors[static_cast<std::size_t>(v)];
                float sum = spread(v);
                for (const int n : around) {
                    sum += spread(n);
                }
                smoothed(v) = sum / static_cast<float>(around.size() + 1);
            }
        }
        spread = smoothed;
    }
    return spread;
}

//=============================================================================================================
/**
 * @param[in] t   Position on the colour scale, 0 to 1.
 *
 * @return The colour of @p t: the upper part of the hot colour map, dark red to white.
 */
viz::Color hot_color(double t)
{
    return viz::map_color(viz::Colormap::Hot, 0.3 + 0.7 * std::clamp(t, 0.0, 1.0));
}

//=============================================================================================================
/**
 * @param[in] values   One value per vertex.
 * @param[in] low      Value at the bottom of the colour scale; lower values leave the cortex uncovered.
 * @param[in] high     Value at the top of the colour scale.
 *
 * @return Packed colours (red in the low byte) for BrainSurface::applySourceEstimateColors(): hot colours that
 *         fade in above @p low.
 */
std::vector<std::uint32_t> hot_colors(const VectorXf& values, float low, float high)
{
    std::vector<std::uint32_t> colors(static_cast<std::size_t>(values.size()), 0u);
    for (Index v = 0; v < values.size(); ++v) {
        const float t = std::clamp((values(v) - low) / (high - low), 0.0f, 1.0f);
        if (t > 0.0f) {
            const viz::Color c = hot_color(t);
            const auto alpha = static_cast<std::uint32_t>(std::lround(255.0f * std::min(1.0f, 4.0f * t)));
            colors[static_cast<std::size_t>(v)] = std::uint32_t{c.r} | (std::uint32_t{c.g} << 8) | (std::uint32_t{c.b} << 16) | (alpha << 24);
        }
    }
    return colors;
}

//=============================================================================================================
/**
 * Draws a vertical colour bar of hot_color() with its range.
 *
 * @param[in, out] canvas    Canvas.
 * @param[in]      bar       Rectangle of the bar.
 * @param[in]      low       Value at the bottom.
 * @param[in]      high      Value at the top.
 * @param[in]      label     Unit or name, above the bar.
 * @param[in]      font      Font of the text.
 */
void draw_colorbar(viz::Canvas& canvas, const viz::Rect& bar, double low, double high, const std::string& label, const viz::Font& font)
{
    constexpr int kSteps = 64;
    const double step = bar.height / kSteps;
    for (int k = 0; k < kSteps; ++k) {
        canvas.fill_rect(viz::Rect{bar.x, bar.bottom() - (k + 1) * step, bar.width, step + 0.5}, viz::Brush::solid(hot_color((k + 0.5) / kSteps)));
    }
    canvas.set_font(font);
    canvas.set_pen(viz::Color{51, 51, 51});
    canvas.draw_text(viz::Rect{bar.x - 40.0, bar.top() - 24.0, bar.width + 80.0, 20.0}, viz::Align::HCenter | viz::Align::Bottom, label);
    canvas.draw_text(viz::Rect{bar.right() + 6.0, bar.top() - 10.0, 80.0, 20.0}, viz::Align::Left | viz::Align::VCenter, std::format("{:.3g}", high));
    canvas.draw_text(viz::Rect{bar.right() + 6.0, bar.bottom() - 10.0, 80.0, 20.0}, viz::Align::Left | viz::Align::VCenter, std::format("{:.3g}", low));
}

/** What a panel of the V1 figures shows. */
struct V1Panel
{
    std::string title;                 /**< Title above the panel. */
    std::vector<int> sources;          /**< Sources marked by spheres. */
    viz::Color color;                  /**< Colour of the spheres. */
    std::vector<std::uint32_t> colors; /**< Colours of the surface vertices, or none. */
    bool closeUp = true;               /**< Around V1 instead of the whole hemisphere. */
};

//=============================================================================================================
/**
 * Renders the left white matter surface from the medial side once per panel, whole or around V1, with the panel's
 * colours and sources, and writes the panels side by side, two per row.
 *
 * @param[in] white     The white matter surface of the left hemisphere.
 * @param[in] vertno    Vertex of each V1 source.
 * @param[in] panels    The panels.
 * @param[in] colorbar  Range and label of a hot colour bar right of the panels, if the label is not empty.
 * @param[in] name      File name of the figure.
 * @param[in] caption   Caption of the figure.
 */
void write_v1_figure(const FsSurface& white, const VectorXi& vertno, const std::vector<V1Panel>& panels, const std::pair<std::array<double, 2>, std::string>& colorbar,
                     const std::string& name, const std::string& caption)
{
    auto lh = std::make_shared<viz::BrainSurface>();
    lh->fromSurface(white);
    lh->setHemi(0);
    viz::BrainSnapshot snapshot;
    snapshot.set_surface("lh_white", lh);
    snapshot.view().surfaceType = "white";
    snapshot.view().overlayMode = viz::ModeSourceEstimate;
    snapshot.view().preset = static_cast<int>(viz::ViewPreset::Right);
    snapshot.view().visibility.dig = true;
    snapshot.set_background(viz::Color::white());
    // The close-up looks at the sources from a little in front of and above them, where the hemisphere continues
    Vector3f center = Vector3f::Zero();
    for (const int vertex : vertno) {
        center += white.rr().row(vertex).transpose();
    }
    center = center / static_cast<float>(std::max<Index>(vertno.size(), 1)) + Vector3f(0.0f, 0.014f, 0.012f);

    const viz::Font font{"", 0.0, 13.0};
    viz::Font bold = font;
    bold.bold = true;
    constexpr double kView = 440.0;
    constexpr double kHeight = 330.0;
    constexpr double kTitle = 28.0;
    const double bar = colorbar.second.empty() ? 0.0 : 110.0;
    const std::size_t rows = (panels.size() + 1) / 2;
    viz::Canvas canvas(2.0 * kView + bar, static_cast<double>(rows) * (kTitle + kHeight), viz::Color::white());
    canvas.set_antialiasing(true);
    for (std::size_t p = 0; p < panels.size(); ++p) {
        const V1Panel& panel = panels[p];
        if (panel.closeUp) {
            snapshot.set_camera(center, 0.06f);
        } else {
            snapshot.fit_camera();
        }
        if (panel.colors.empty()) {
            lh->clearSourceEstimateColors();
        } else {
            lh->applySourceEstimateColors(panel.colors);
        }
        std::vector<Vector3f> markers;
        markers.reserve(panel.sources.size());
        for (const int source : panel.sources) {
            if (source >= 0 && source < vertno.size()) {
                markers.push_back(white.rr().row(vertno(source)).transpose());
            }
        }
        snapshot.set_surface("dig_sources", markers.empty() ? nullptr : viz::MeshFactory::createBatchedSpheres(markers, panel.closeUp ? 0.0018f : 0.0025f, panel.color, 2));
        const auto image = std::make_shared<const viz::Image>(snapshot.render(static_cast<int>(kView), static_cast<int>(kHeight), 2.0));
        const double left = p % 2 == 0 ? 0.0 : kView;
        const std::size_t row = p / 2;
        const double top = static_cast<double>(row) * (kTitle + kHeight);
        canvas.draw_image(viz::Rect{left, top + kTitle, kView, kHeight}, image, true);
        canvas.set_font(bold);
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{left, top, kView, kTitle}, viz::Align::Center, panel.title);
    }
    if (!colorbar.second.empty()) {
        draw_colorbar(canvas, viz::Rect{2.0 * kView + 20.0, kTitle + 50.0, 18.0, kHeight - 100.0}, colorbar.first[0], colorbar.first[1], colorbar.second, font);
    }
    viz::FigureWriter::save(canvas.take(), name, caption);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    QCommandLineOption dataOption("data", "MNE-CPP test data <dir>.", "dir",
                                  QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data");
    parser.addOption(dataOption);
    parser.process(app);
    const QString data = parser.value(dataOption);
    bool ok = true;

    // The 305 good MEG channels; the forward names them without the space ("MEG 0113").
    const Evoked sample = read_evoked((data + "/MEG/sample/sample_audvis-ave.fif").toStdU16String(), 0).value();
    StringList good;
    for (const std::string& name : sample.info.ch_names) {
        if (name.starts_with("MEG") && !std::ranges::contains(sample.info.bads, name))
            good.push_back(name);
    }
    FsLabel v1;
    FsLabel::read((data + "/subjects/sample/label/lh.V1.label").toStdU16String(), v1);
    MNEForwardSolution fwd = MNEForwardSolution(QString(data + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif").toStdU16String()).pick_regions({v1}).pick_channels(good);
    Evoked evoked = sample.pick_channels(good);
    const Info info = evoked.info;
    const Covariance noiseCov = read_cov((data + "/MEG/sample/sample_audvis-cov.fif").toStdString()).value().pick_channels(good).prepare_noise_cov(info, good);

    // 20 nAm at V1 source 10 and 30 nAm at source 50, both along z.
    const MatrixXd& G = fwd.sol.data;
    const VectorXd g1 = G.col(3 * 10 + 2) * 20e-9;
    const VectorXd g2 = G.col(3 * 50 + 2) * 30e-9;

    //! [inv_lcmv_usage]
    Covariance dataCov = noiseCov; // noise plus the two sources
    dataCov.data += g1 * g1.transpose() + g2 * g2.transpose();
    const InvBeamformer lcmv = InvLCMV::makeLCMV(info, fwd, dataCov, 0.05, noiseCov,
                                                 BeamformerPickOri::MaxPower, BeamformerWeightNorm::UnitNoiseGain);
    const VectorXd lcmvPower = InvLCMV::applyLCMVCov(dataCov, lcmv).data.col(0); // one value per source
    //! [inv_lcmv_usage]
    // mne.beamformer.make_lcmv(..., pick_ori="max-power", weight_norm="unit-noise-gain") + apply_lcmv_cov:
    // sum 117.705, source 10 16.5306, source 50 3.92173
    Index lcmvBest = 0;
    lcmvPower.maxCoeff(&lcmvBest);
    ok &= expect(lcmv.isValid() && lcmvPower.size() == 70 && lcmvBest == 10 && near(lcmvPower.sum(), 117.70495401512653, 1e-5) && near(lcmvPower(10), 16.530644994286707, 1e-5) && near(lcmvPower(50), 3.9217347708280537, 1e-5),
                 "InvLCMV/InvBeamformer: max-power LCMV power on V1 matches mne.beamformer.apply_lcmv_cov");

    //! [inv_dics_usage]
    // A single real cross-spectral density at 10 Hz equal to the data covariance gives the LCMV power.
    const VectorXd frequencies = VectorXd::Constant(1, 10.0);
    const InvBeamformer dics = InvDICS::makeDICS(info, fwd, {dataCov.data}, frequencies, 0.05, true, noiseCov,
                                                 BeamformerPickOri::MaxPower, BeamformerWeightNorm::UnitNoiseGain);
    const VectorXd dicsPower = InvDICS::applyDICSCsd({dataCov.data}, frequencies, dics).data.col(0);
    //! [inv_dics_usage]
    // mne.beamformer.make_dics(..., real_filter=True, depth=None) + apply_dics_csd: sum 117.705, source 10 16.5306
    ok &= expect(dics.isValid() && near(dicsPower.sum(), 117.70495401992135, 1e-5) && near(dicsPower(10), 16.530644991359814, 1e-5),
                 "InvDICS: DICS power for a 10 Hz CSD matches mne.beamformer.apply_dics_csd");

    //! [inv_rap_music_usage]
    // Noise-free data from the two sources with different time courses; RAP-MUSIC scans source pairs.
    const int nSamples = 60;
    MatrixXd measured(G.rows(), nSamples);
    for (int t = 0; t < nSamples; ++t)
        measured.col(t) = g1 * std::sin(0.21 * t) + g2 * std::sin(0.53 * t + 0.4);
    std::vector<InvDipolePair<double>> pairs;
    InvRapMusic rap(fwd, false, 1, 0.5); // one correlated pair, subspace correlation >= 0.5
    rap.calculateInverse(measured, pairs);
    std::vector<InvDipolePair<double>> powellPairs;
    InvPwlRapMusic pwlRap(fwd, false, 1, 0.5); // Powell coordinate search: far fewer pairs, may stop at a local optimum
    pwlRap.calculateInverse(measured, powellPairs);
    //! [inv_rap_music_usage]
    ok &= expect(pairs.size() == 1 && isPair(pairs[0], 10, 50) && pairs[0].m_vCorrelation > 1.0 - 1e-6 && powellPairs.size() == 1 && powellPairs[0].m_vCorrelation > 0.99,
                 std::format("InvRapMusic/InvPwlRapMusic/InvDipolePair: the exhaustive scan finds sources 10 and 50 (correlation 1), Powell a pair at {:.4f}", powellPairs.empty() ? 0.0 : powellPairs[0].m_vCorrelation));

    //! [inv_trap_music_usage]
    MatrixX3d positions = fwd.source_rr.cast<double>();
    InvTrapMusic trap(2, 0.85); // at most 2 dipoles, stop below a subspace correlation of 0.85
    const std::vector<TrapMusicDipole> dipoles = trap.compute(G, measured, positions, 3);
    //! [inv_trap_music_usage]
    std::vector<int> found;
    found.reserve(dipoles.size());
    for (const TrapMusicDipole& d : dipoles)
        found.push_back(d.sourceIdx);
    std::ranges::sort(found);
    ok &= expect(found == std::vector<int>{10, 50} && std::abs(dipoles[0].orientation.z()) > 0.999,
                 "InvTrapMusic: TRAP-MUSIC finds both sources one at a time, oriented along z");

    //! [inv_beamformer_figure]
    // The LCMV power and the dipoles of the RAP-MUSIC family on the cortex around V1, next to the true sources
    const FsSurface white("sample", 0, "white", (data + "/subjects").toStdU16String());
    const MNEHemisphere* v1Space = fwd.src.hemisphereAt(0);
    if (viz::FigureWriter::enabled() && v1Space && v1Space->vertno.size() == lcmvPower.size() && white.rr().rows() == v1Space->np) {
        const VectorXi& vertno = v1Space->vertno;
        auto lh = std::make_shared<viz::BrainSurface>();
        lh->fromSurface(white);
        const double high = lcmvPower.maxCoeff();
        const std::vector<std::uint32_t> power = hot_colors(spread_over_surface(graph_of(*lh), vertno, lcmvPower, 0.005f, 3), static_cast<float>(0.15 * high), static_cast<float>(high));
        const viz::Color truth{40, 160, 70};
        write_v1_figure(white, vertno, {{"LCMV power, left hemisphere", {10, 50}, truth, power, false}, {"around V1", {10, 50}, truth, power, true}}, {{0.15 * high, high}, "power"},
                        "lcmv_power",
                        std::format("Max-power LCMV power with unit-noise-gain weights on the {} V1 sources, spread over the white matter "
                                    "surface and seen from the medial side, with the true sources in green: it peaks at the 20 nAm source "
                                    "and shows the 30 nAm source, which the sensors see less well, more weakly.",
                                    vertno.size()));
        // Each scanner's sources in red, each in its own panel
        const auto pairOf = [](const std::vector<InvDipolePair<double>>& found) {
            return found.empty() ? std::vector<int>{} : std::vector<int>{found[0].m_iIdx1, found[0].m_iIdx2};
        };
        const auto listOf = [](const std::vector<int>& sources) {
            std::string list;
            for (const int source : sources) {
                list += (list.empty() ? "" : " and ") + std::to_string(source);
            }
            return list.empty() ? std::string("none") : list;
        };
        const viz::Color estimate{210, 40, 40};
        const std::vector<int> rapPair = pairOf(pairs);
        const std::vector<int> powellPair = pairOf(powellPairs);
        write_v1_figure(white, vertno,
                        {{"true sources: 10 and 50", {10, 50}, truth, {}, true},
                         {"RAP-MUSIC: " + listOf(rapPair), rapPair, estimate, {}, true},
                         {"Powell RAP-MUSIC: " + listOf(powellPair), powellPair, estimate, {}, true},
                         {"TRAP-MUSIC: " + listOf(found), found, estimate, {}, true}},
                        {}, "rap_music_dipoles",
                        std::format("The two true V1 sources (green) and the sources the RAP-MUSIC family finds in their noise-free "
                                    "field (red), on the white matter surface seen from the medial side: the exhaustive RAP-MUSIC scan finds "
                                    "the correlated pair (subspace correlation {:.4f}), Powell's search a pair at {:.4f}, TRAP-MUSIC both "
                                    "sources one at a time.",
                                    pairs.empty() ? 0.0 : pairs[0].m_vCorrelation, powellPairs.empty() ? 0.0 : powellPairs[0].m_vCorrelation));
    }
    //! [inv_beamformer_figure]

    std::println("{}", ok ? "All beamformer checks passed." : "beamformer checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
