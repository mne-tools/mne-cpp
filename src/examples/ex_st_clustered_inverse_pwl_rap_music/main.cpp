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
 * @brief    Localize dipole pairs in single trials of a raw recording with Powell RAP-MUSIC on a clustered forward solution.
 *
 * With MNE_CPP_FIGURE_DIR set, the first 20 s are localized (see --numSamples), the dipole pairs of the best-correlated
 * window are rendered on the cortex on the CPU (BrainSnapshot) and written as figures with the correlation of the pairs
 * over the windows, and the example exits instead of opening the interactive view.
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
#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>

#include <brain_scene_window.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QSet>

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
using namespace mne::viz::qt;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

//=============================================================================================================
/**
 * Grows regions over a surface: the seed vertices of each region belong to it, then in each step every free
 * vertex next to a region joins it.
 *
 * @param[in] surface   The surface.
 * @param[in] seeds     The seed vertices of each region.
 * @param[in] steps     Number of steps.
 *
 * @return The region of each vertex, -1 for none.
 */
std::vector<int> growRegions(const FreeSurferSurface& surface, const std::vector<Eigen::VectorXi>& seeds, int steps)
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
    std::vector<int> region(count, -1);
    for (std::size_t r = 0; r < seeds.size(); ++r) {
        for (const int vertex : seeds[r]) {
            if (vertex >= 0 && std::cmp_less(vertex, count)) {
                region[static_cast<std::size_t>(vertex)] = static_cast<int>(r);
            }
        }
    }
    for (int step = 0; step < steps; ++step) {
        std::vector<int> next = region;
        for (std::size_t v = 0; v < count; ++v) {
            if (region[v] >= 0) {
                continue;
            }
            for (const int w : neighbours[v]) {
                if (region[static_cast<std::size_t>(w)] >= 0) {
                    next[v] = region[static_cast<std::size_t>(w)];
                    break;
                }
            }
        }
        region = std::move(next);
    }
    return region;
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
 * The vertices of each source of a hemisphere: those of its cluster for a clustered source space, else the
 * source's own vertex.
 *
 * @param[in] src    The source spaces of the forward solution.
 * @param[in] hemi   Hemisphere, 0 for left, 1 for right.
 *
 * @return One list of vertices per source of the hemisphere.
 */
std::vector<Eigen::VectorXi> sourceVerticesOf(const SourceSpaces& src, int hemi)
{
    std::vector<Eigen::VectorXi> vertices;
    const SourceSpaceHemisphere* hemisphere = hemi < src.size() ? src.hemisphereAt(hemi) : nullptr;
    if (!hemisphere) {
        return vertices;
    }
    if (std::ssize(hemisphere->cluster_info.clusterVertnos) == hemisphere->vertno.size()) {
        return hemisphere->cluster_info.clusterVertnos;
    }
    vertices.reserve(static_cast<std::size_t>(hemisphere->vertno.size()));
    for (const int vertex : hemisphere->vertno) {
        vertices.push_back(Eigen::VectorXi::Constant(1, vertex));
    }
    return vertices;
}

//=============================================================================================================
/**
 * One located dipole: its hemisphere, the vertex it sits on, the vertices of its cluster and its name.
 */
struct LocatedSource
{
    int hemi = 0;             /**< Hemisphere, 0 for left, 1 for right. */
    int vertex = -1;          /**< Vertex of the source, the centroid of a cluster. */
    Eigen::VectorXi vertices; /**< Vertices of its cluster, or the vertex. */
    std::string name;         /**< Parcellation label of the cluster, or the vertex. */
};

//=============================================================================================================
/**
 * Finds a source of the forward solution on the cortex.
 *
 * @param[in] src      The source spaces of the forward solution.
 * @param[in] source   Index of the source, the sources of the left hemisphere first.
 *
 * @return The source; its vertex is -1 if the index is out of range.
 */
LocatedSource locateSource(const SourceSpaces& src, int source)
{
    LocatedSource located;
    const int nLh = src.size() > 0 ? static_cast<int>(src[0].vertno.size()) : 0;
    located.hemi = source < nLh ? 0 : 1;
    const int k = source - (located.hemi == 0 ? 0 : nLh);
    const SourceSpaceHemisphere* hemisphere = located.hemi < src.size() ? src.hemisphereAt(located.hemi) : nullptr;
    if (!hemisphere || k < 0 || k >= hemisphere->vertno.size()) {
        return located;
    }
    const ForwardClusterInfo& clusters = hemisphere->cluster_info;
    const auto index = static_cast<std::size_t>(k);
    const char* hemiName = located.hemi == 0 ? "lh" : "rh";
    if (std::ssize(clusters.centroidVertno) == hemisphere->vertno.size() && std::ssize(clusters.clusterVertnos) == hemisphere->vertno.size()) {
        located.vertex = clusters.centroidVertno[index];
        located.vertices = clusters.clusterVertnos[index];
        located.name = index < clusters.clusterLabelNames.size() ? std::format("{} {}", hemiName, clusters.clusterLabelNames[index]) : std::format("{} cluster {}", hemiName, k);
    } else {
        located.vertex = hemisphere->vertno(k);
        located.vertices = Eigen::VectorXi::Constant(1, located.vertex);
        located.name = std::format("{} vertex {}", hemiName, located.vertex);
    }
    return located;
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
    std::array<std::vector<Eigen::VectorXi>, 2> seeds;
    std::array<std::vector<std::size_t>, 2> seedPair;
    std::array<std::vector<std::pair<int, Eigen::Vector3f>>, 2> moments;
    for (std::size_t p = 0; p < pairs.size(); ++p) {
        const MUSICDipolePair<double>& pair = pairs[p];
        for (const auto& [index, dipole] : {std::pair{pair.m_iIdx1, &pair.m_Dipole1}, std::pair{pair.m_iIdx2, &pair.m_Dipole2}}) {
            const LocatedSource located = locateSource(fwd.src, index);
            if (located.vertex < 0) {
                continue;
            }
            const auto h = static_cast<std::size_t>(located.hemi);
            const Eigen::Vector3f moment(static_cast<float>(dipole->phi_x()), static_cast<float>(dipole->phi_y()), static_cast<float>(dipole->phi_z()));
            seeds[h].push_back(located.vertices);
            seedPair[h].push_back(p);
            moments[h].emplace_back(located.vertex, static_cast<float>(pair.m_vCorrelation) * (toMri * moment).normalized());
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
            const std::vector<int> scanned = growRegions(surface, sourceVerticesOf(fwd.src, static_cast<int>(h)), 3);
            for (std::size_t v = 0; v < scanned.size(); ++v) {
                if (scanned[v] >= 0) {
                    paint(v, Color{245, 220, 140});
                }
            }
        }
        const std::vector<int> region = growRegions(surface, seeds[h], 3);
        for (std::size_t v = 0; v < region.size(); ++v) {
            if (region[v] >= 0) {
                paint(v, pairColor(seedPair[h][static_cast<std::size_t>(region[v])]));
            }
        }
        auto brainSurface = std::make_shared<BrainSurface>();
        brainSurface->fromSurface(surface);
        brainSurface->setHemi(static_cast<int>(h));
        brainSurface->setTissueType(BrainSurface::TissueBrain);
        brainSurface->applySourceEstimateColors(colors);
        surfaceType = surface.surf().empty() ? "inflated" : surface.surf();

        Dipole ecds;
        for (const auto& [vertex, moment] : moments[h]) {
            if (vertex < surface.rr().rows()) {
                ECD ecd;
                ecd.valid = true;
                // Just above the cortex, so that the arrow shows on the opaque surface
                ecd.rd = surface.rr().row(vertex).transpose() + 0.004f * surface.nn().row(vertex).transpose();
                ecd.Q = moment;
                ecd.good = moment.norm();
                ecds.push_back(ecd);
            }
        }
        DipoleObject arrows;
        arrows.load(ecds);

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
        canvas.draw_text(Rect{54.0, y, 2 * kWidth - 60.0, kRow}, Align::Left | Align::VCenter,
                         std::format("pair {}: {} and {}, subspace correlation {:.3f}", p + 1, locateSource(fwd.src, pairs[p].m_iIdx1).name,
                                     locateSource(fwd.src, pairs[p].m_iIdx2).name, pairs[p].m_vCorrelation));
    }
    if (pairs.empty()) {
        canvas.draw_text(Rect{0.0, legendTop, 2 * kWidth, kRow}, Align::HCenter | Align::VCenter, "no dipole pair found");
    }
    return !FigureWriter::save(canvas.take(), "dipole_pairs",
                               std::format("RAP-MUSIC localized {} dipole pair{} in {}; on the {} surfaces{}, the cluster of each dipole is coloured by "
                                           "pair and an arrow points along each dipole moment, sized by the subspace correlation of its pair.",
                                           pairs.size(), pairs.size() == 1 ? "" : "s", what, surfaceType, markScanned ? ", with the scanned regions in light yellow" : ""))
                .empty();
}

//=============================================================================================================
/**
 * Localizes the dipole pairs of each window of the data again, as the example did, to keep the pairs, and writes
 * the pairs of the window with the best-correlated first pair on the cortex and the subspace correlation of each
 * pair over the windows.
 *
 * @param[in] rapMusic   The RAP-MUSIC the example used.
 * @param[in] data       The data, channels by samples.
 * @param[in] window     Samples per window.
 * @param[in] tmin       Time of the first sample in seconds.
 * @param[in] tstep      Time between samples in seconds.
 * @param[in] fwd        The forward solution RAP-MUSIC scanned.
 * @param[in] surfaces   Surfaces of the hemispheres the dipoles are shown on.
 * @param[in] what          What was localized, for the captions.
 * @param[in] markScanned   Whether to tint the clusters RAP-MUSIC scanned, when they are only some regions.
 *
 * @return Whether the figures were written.
 */
bool writeWindowFigures(const PowellRAPMUSIC& rapMusic, const Eigen::MatrixXd& data, Eigen::Index window, float tmin, float tstep, const Forward& fwd,
                        FreeSurferSurfaceSet& surfaces, const std::string& what, bool markScanned = false)
{
    if (window <= 0 || data.cols() < window) {
        return false;
    }
    const Eigen::Index windows = (data.cols() + window - 1) / window;
    std::vector<double> centres;
    std::vector<std::vector<MUSICDipolePair<double>>> found;
    centres.reserve(static_cast<std::size_t>(windows));
    found.reserve(static_cast<std::size_t>(windows));
    std::size_t maxPairs = 0;
    std::size_t best = 0;
    for (Eigen::Index w = 0; w < windows; ++w) {
        const Eigen::Index start = std::min(w * window, data.cols() - window);
        std::vector<MUSICDipolePair<double>> pairs;
        rapMusic.calculateInverse(data.middleCols(start, window), pairs);
        centres.push_back(tmin + tstep * (static_cast<double>(start) + 0.5 * static_cast<double>(window)));
        maxPairs = std::max(maxPairs, pairs.size());
        if (!pairs.empty() && (best >= found.size() || found[best].empty() || pairs[0].m_vCorrelation > found[best][0].m_vCorrelation)) {
            best = found.size();
        }
        found.push_back(std::move(pairs));
    }
    const double from = centres[best] - 0.5 * tstep * static_cast<double>(window);
    const double to = centres[best] + 0.5 * tstep * static_cast<double>(window);
    bool written = writeDipolePairFigure(found[best], fwd, surfaces, std::format("the window {:.2f} to {:.2f} s of {}, the one with the best-correlated first pair", from, to, what), markScanned);

    // The subspace correlation of each pair over the windows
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
    chart.add_series({centres[best], centres[best]}, {0.0, 1.0}, "window shown on the cortex", Color{0, 0, 0}, LineStyle::Dash);
    written &= !FigureWriter::save(chart.render(900, 460, metrics, font), "correlation_per_window",
                                   std::format("Subspace correlation of each dipole pair RAP-MUSIC found in the {} windows of {} samples of {}, in the order "
                                               "found (0 where fewer pairs were found); the dashed line marks the window whose pairs are shown on the cortex.",
                                               found.size(), window, what))
                    .empty();
    return written;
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
    QApplication a(argc, argv);

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("ROI Clustered Inverse Powell Rap Music Example");
    parser.addHelpOption();

    QCommandLineOption inputOption("fileIn", "The input file <in>.", "in", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif");
    QCommandLineOption fwdOption("fwd", "Path to forwad solution <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif");
    QCommandLineOption covFileOption("cov", "Path to the noise covariance <file> that whitens the data.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-cov.fif");
    QCommandLineOption surfOption("surfType", "Surface type <type>.", "type", "orig");
    QCommandLineOption annotOption("annotType", "Annotation type <type>.", "type", "aparc.a2009s");
    QCommandLineOption subjectOption("subject", "Selected subject <subject>.", "subject", "sample");
    QCommandLineOption subjectPathOption("subjectPath", "Selected subject path <subjectPath>.", "subjectPath", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects");
    QCommandLineOption stcFileOption("stcOut", "Path to stc <file>, which is to be written.", "file", "");
    QCommandLineOption numDipolePairsOption("numDip", "<number> of dipole pairs to localize.", "number", "7");
    QCommandLineOption hemiOption("hemi", "Selected hemisphere <hemi>.", "hemi", "2");
    QCommandLineOption inSamplesOption("inSamples", "Timing is set in samples.", "inSamples", "true");
    QCommandLineOption keepCompOption("keepComp", "Keep compensators.", "keepComp", "true");
    QCommandLineOption numSamplesOption("numSamples", "<number> of samples to localize from the start of the recording; 12000 (20 s) for the documentation figures.", "number", "100000");

    parser.addOption(inputOption);
    parser.addOption(fwdOption);
    parser.addOption(covFileOption);
    parser.addOption(surfOption);
    parser.addOption(annotOption);
    parser.addOption(subjectOption);
    parser.addOption(subjectPathOption);
    parser.addOption(stcFileOption);
    parser.addOption(numDipolePairsOption);
    parser.addOption(hemiOption);
    parser.addOption(inSamplesOption);
    parser.addOption(keepCompOption);
    parser.addOption(numSamplesOption);

    QCommandLineOption backendOption("backend", "Window of the brain scene: qt or sdl.", "name", "qt");
    parser.addOption(backendOption);

    parser.process(a);

    //Load data

    FreeSurferSurfaceSet t_surfSet(parser.value(subjectOption).toStdString(), parser.value(hemiOption).toInt(), parser.value(surfOption).toStdString(), parser.value(subjectPathOption).toStdU16String());
    FreeSurferAnnotationSet t_annotationSet(parser.value(subjectOption).toStdString(), parser.value(hemiOption).toInt(), parser.value(annotOption).toStdString(), parser.value(subjectPathOption).toStdU16String());

    QString t_sFileNameStc(parser.value(stcFileOption));

    qint32 numDipolePairs = parser.value(numDipolePairsOption).toInt();

    qint32 samplesStcWindow = 100;
    float stcOverlap = 0.0f;

    qint32 startSample = 0;
    qint32 numSample = parser.value(numSamplesOption).toInt();
    if (FigureWriter::enabled() && !parser.isSet(numSamplesOption)) {
        // The documentation figures localize the first 20 s, which keeps the run short
        numSample = 12000;
    }

    bool in_samples = false;
    if (parser.value(inSamplesOption) == "false" || parser.value(inSamplesOption) == "0") {
        in_samples = false;
    } else if (parser.value(inSamplesOption) == "true" || parser.value(inSamplesOption) == "1") {
        in_samples = true;
    }

    bool keep_comp = false;
    if (parser.value(keepCompOption) == "false" || parser.value(keepCompOption) == "0") {
        keep_comp = false;
    } else if (parser.value(keepCompOption) == "true" || parser.value(keepCompOption) == "1") {
        keep_comp = true;
    }

    //
    // Read raw data
    //
    Forward t_Fwd(parser.value(fwdOption).toStdU16String());
    if (t_Fwd.empty())
        return 1;

    //
    //   Setup for reading the raw data
    //
    Raw raw = read_raw_fif(parser.value(inputOption).toStdString()).value();

    float from = raw.first_samp + startSample;
    float to = from + numSample - 1;

    //
    //   Set up pick list: MEG + STI 014 - bad channels
    //
    StringList include;
    //    include << "STI 014";
    bool want_meg = true;
    bool want_eeg = false;
    bool want_stim = false;

    RowVectorXi picks = raw.info.pick_types(want_meg, want_eeg, want_stim, include); //, raw.info.bads);

    // The forward solution has MEG and EEG channels: keep those that are read, and read them in its order
    StringList pickedNames;
    pickedNames.reserve(static_cast<std::size_t>(picks.size()));
    for (Eigen::Index k = 0; k < picks.size(); ++k) {
        pickedNames.push_back(raw.info.ch_names[static_cast<std::size_t>(picks(k))]);
    }
    t_Fwd = t_Fwd.pick_channels(pickedNames);
    picks = InfoBase::pick_channels(raw.info.ch_names, t_Fwd.info.ch_names);

    // SSP operator and CTF compensation, both applied by read_raw_segment
    raw.activate_projections();
    if (!keep_comp) {
        if (auto compensated = raw.apply_gradient_compensation(0); !compensated) {
            printf("%s\n", compensated.error().what());
            return 1;
        }
    }
    //
    //   Read a data segment
    //   times output argument is optional
    //
    bool readSuccessful = false;
    MatrixXd data;
    MatrixXd times;
    if (in_samples)
        readSuccessful = raw.read_raw_segment(data, times, (qint32)from, (qint32)to, picks);
    else
        readSuccessful = raw.read_raw_segment_times(data, times, from, to, picks);

    if (!readSuccessful) {
        printf("Could not read raw segment.\n");
        return -1;
    }

    printf("Read %d samples.\n", (qint32)data.cols());

    //########################################################################################
    // RAP MUSIC Source Estimate

    //
    // Cluster forward solution;
    //
    Forward t_clusteredFwd = t_Fwd.cluster_forward_solution(t_annotationSet, 20); //40);

    //
    // Compute inverse solution
    //
    // RAP-MUSIC compares the signal subspace with lead fields, so magnetometers (T) and gradiometers (T/m) are whitened
    // with the noise covariance first, as mne.beamformer.rap_music does; bad channels are left out
    const Covariance noiseCov = read_cov(parser.value(covFileOption).toStdString()).value().regularize(raw.info, 0.1, 0.1, 0.1, true);
    StringList channels;
    std::vector<Eigen::Index> rows;
    for (Eigen::Index k = 0; k < picks.size(); ++k) {
        const std::string& name = raw.info.ch_names[static_cast<std::size_t>(picks(k))];
        if (!std::ranges::contains(raw.info.bads, name) && std::ranges::contains(noiseCov.names, name) && !std::ranges::contains(noiseCov.bads, name)) {
            channels.push_back(name);
            rows.push_back(k);
        }
    }
    const MatrixXd whitener = compute_whitener(noiseCov.prepare_noise_cov(raw.info, channels)).first;
    t_clusteredFwd = t_clusteredFwd.pick_channels(channels);
    if (t_clusteredFwd.sol.row_names != channels || whitener.rows() != std::ssize(channels)) {
        Log::critical("The forward solution, the raw data and the noise covariance do not share their channels.");
        return 1;
    }
    t_clusteredFwd.sol.data = whitener * t_clusteredFwd.sol.data;
    data = (whitener * data(rows, Eigen::placeholders::all)).eval();

    PowellRAPMUSIC t_pwlRapMusic(t_clusteredFwd, false, numDipolePairs);

    SourceEstimate sourceEstimate;

    float tstep = 1.0f / raw.info.sfreq;

    float tmin;
    if (in_samples)
        tmin = from * tstep;
    else
        tmin = from;

    //
    // Rap MUSIC Source estimate
    //
    sourceEstimate.data = MatrixXd::Zero(t_clusteredFwd.nsource, data.cols());

    //Results
    sourceEstimate.vertices = VectorXi(t_clusteredFwd.src[0].vertno.size() + t_clusteredFwd.src[1].vertno.size());
    sourceEstimate.vertices << t_clusteredFwd.src[0].vertno, t_clusteredFwd.src[1].vertno;

    sourceEstimate.times = RowVectorXf::Zero(data.cols());
    sourceEstimate.times[0] = tmin;
    for (qint32 i = 1; i < sourceEstimate.times.size(); ++i)
        sourceEstimate.times[i] = sourceEstimate.times[i - 1] + tstep;
    sourceEstimate.tmin = tmin;
    sourceEstimate.tstep = tstep;

    bool first = true;
    bool last = false;

    qint32 t_iNumSensors = data.rows();
    qint32 t_iNumSteps = data.cols();

    qint32 t_iSamplesOverlap = (qint32)floor(((float)samplesStcWindow) * stcOverlap);
    qint32 t_iSamplesDiscard = t_iSamplesOverlap / 2;

    MatrixXd measData = MatrixXd::Zero(t_iNumSensors, samplesStcWindow);

    qint32 curSample = 0;
    qint32 curResultSample = 0;
    qint32 stcWindowSize = samplesStcWindow - 2 * t_iSamplesDiscard;

    while (!last) {
        //Data
        if (curSample + samplesStcWindow >= t_iNumSteps) //last
        {
            last = true;
            measData = data.block(0, data.cols() - samplesStcWindow, t_iNumSensors, samplesStcWindow);
        } else
            measData = data.block(0, curSample, t_iNumSensors, samplesStcWindow);

        curSample += (samplesStcWindow - t_iSamplesOverlap);
        if (first)
            curSample -= t_iSamplesDiscard; //shift on start t_iSamplesDiscard backwards

        //Calculate
        SourceEstimate stcData = t_pwlRapMusic.calculateInverse(measData, 0.0f, tstep);

        //Assign Result
        if (last)
            stcWindowSize = stcData.data.cols() - curResultSample;

        sourceEstimate.data.block(0, curResultSample, sourceEstimate.data.rows(), stcWindowSize) =
            stcData.data.block(0, 0, stcData.data.rows(), stcWindowSize);

        curResultSample += stcWindowSize;

        if (first)
            first = false;
    }

    if (sourceEstimate.empty())
        return 1;

    //Source Estimate end
    //########################################################################################

    //    //only one time point - P100
    //    qint32 sample = 0;
    //    for(qint32 i = 0; i < sourceEstimate.times.size(); ++i)
    //    {
    //        if(sourceEstimate.times(i) >= 0)
    //        {
    //            sample = i;
    //            break;
    //        }
    //    }
    //    sample += (qint32)ceil(0.106/sourceEstimate.tstep); //100ms
    //    sourceEstimate = sourceEstimate.reduce(sample, 1);
    if (!t_sFileNameStc.isEmpty()) {
        if (auto written = sourceEstimate.write(t_sFileNameStc.toStdU16String()); !written) {
            Log::warning("{}", written.error().what());
        }
    }

    // Figures for the documentation: the dipole pairs per window, rendered without a window, then the example ends
    if (FigureWriter::enabled()) {
        const bool written = writeWindowFigures(t_pwlRapMusic, data, samplesStcWindow, tmin, tstep, t_clusteredFwd, t_surfSet, std::format("raw MEG data from {:.1f} to {:.1f} s", tmin, tmin + static_cast<float>(data.cols()) * tstep));
        return written ? 0 : 1;
    }

    // Write source estimate to temp files for visualization
    int nVertLh = t_clusteredFwd.src[0].nuse;
    SourceEstimate stcLh, stcRh;
    stcLh.data = sourceEstimate.data.topRows(nVertLh);
    stcLh.vertices = sourceEstimate.vertices.head(nVertLh);
    stcLh.tmin = sourceEstimate.tmin;
    stcLh.tstep = sourceEstimate.tstep;
    stcLh.times = sourceEstimate.times;
    stcRh.data = sourceEstimate.data.bottomRows(sourceEstimate.data.rows() - nVertLh);
    stcRh.vertices = sourceEstimate.vertices.tail(sourceEstimate.vertices.size() - nVertLh);
    stcRh.tmin = sourceEstimate.tmin;
    stcRh.tstep = sourceEstimate.tstep;
    stcRh.times = sourceEstimate.times;
    // The vertno of a clustered source space holds label ids; the brain scene needs the centroid vertices
    if (t_clusteredFwd.isClustered()) {
        const std::vector<std::int32_t>& centroidsLh = t_clusteredFwd.src.hemisphereAt(0)->cluster_info.centroidVertno;
        const std::vector<std::int32_t>& centroidsRh = t_clusteredFwd.src.hemisphereAt(1)->cluster_info.centroidVertno;
        if (std::ssize(centroidsLh) == stcLh.data.rows() && std::ssize(centroidsRh) == stcRh.data.rows()) {
            stcLh.vertices = Map<const VectorXi>(centroidsLh.data(), std::ssize(centroidsLh));
            stcRh.vertices = Map<const VectorXi>(centroidsRh.data(), std::ssize(centroidsRh));
        }
    }

    QString tmpDir = QDir::tempPath();
    QString lhStcPath = tmpDir + "/mnecpp_st_clustered_inverse_pwl_rap_music-lh.stc";
    QString rhStcPath = tmpDir + "/mnecpp_st_clustered_inverse_pwl_rap_music-rh.stc";
    if (auto written = stcLh.write(lhStcPath.toStdU16String()); !written) {
        Log::warning("{}", written.error().what());
    }
    if (auto written = stcRh.write(rhStcPath.toStdU16String()); !written) {
        Log::warning("{}", written.error().what());
    }

    // The toolkit-free brain scene; --backend qt (default) or sdl chooses its window
    BrainSceneTree sceneTree;
    BrainSceneView brainView(queued_dispatcher(&a));
    BrainSceneTree* pModel = &sceneTree;
    BrainSceneView* pBrainView = &brainView;
    pBrainView->setTree(pModel);

    for (auto it = t_surfSet.data().cbegin(); it != t_surfSet.data().cend(); ++it) {
        int hIdx = it->first;
        QString hemi = (it->second.hemi() == 0) ? "lh" : "rh";
        QString surfType = QString::fromStdString(it->second.surf().empty() ? "inflated" : it->second.surf());
        pModel->addSurface(parser.value(subjectOption).toStdString(), hemi.toStdString(), surfType.toStdString(), it->second);
        if (t_annotationSet.size() > hIdx)
            pModel->addAnnotation(parser.value(subjectOption).toStdString(), hemi.toStdString(), t_annotationSet[hIdx]);
    }

    pBrainView->callbacks().source_estimate_loaded = [&](int /*nTimePoints*/) {
        pBrainView->startRealtimeStreaming();
    };
    pBrainView->loadSourceEstimate(lhStcPath.toStdU16String(), rhStcPath.toStdU16String());

    return show_brain_scene(parser.value(backendOption).toStdString().c_str(), *pBrainView);
}
