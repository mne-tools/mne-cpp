//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <ruben.deorfel@tu-ilmenau.de>
 * @date     April, 2020
 * @version  dev
 * @brief     Compute the MEG/EEG forward solution of the sample subject from its BEM, source space and head-MRI transform.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/io/io.h>
#include <mne/core/info.h>
#include <mne/fwd/compute/forward_solver_settings.h>
#include <mne/fwd/compute/forward_solver.h>
#include <mne/fwd/forward.h>
#include <mne/fwd/source_space/source_space_hemisphere.h>
#include <mne/fwd/source_space/source_space.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/sensorfieldmapper.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/colormap.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/topo_map_figure.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QCommandLineParser>
#include <QFile>
#include <QElapsedTimer>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <queue>
#include <string>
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

//=============================================================================================================
/**
 * @param[in] ch   A channel.
 *
 * @return 0 for a planar gradiometer, 1 for a magnetometer, 2 for an EEG electrode, -1 otherwise.
 */
int sensor_type(const ChannelInfo& ch)
{
    if (ch.kind == FIFFV_MEG_CH) {
        return ch.unit == FIFF_UNIT_T_M ? 0 : 1;
    }
    return ch.kind == FIFFV_EEG_CH ? 2 : -1;
}

//=============================================================================================================
/**
 * Writes the sensitivity of the gradiometers and of the EEG to every source, the norm of its three gain-matrix
 * columns over the channels of the type relative to the largest, on the inflated cortex.
 *
 * @param[in] fwd           The forward solution, free orientations.
 * @param[in] subjectsDir   FreeSurfer subjects directory of the subject "sample".
 */
void write_sensitivity_figure(const Forward& fwd, const std::filesystem::path& subjectsDir)
{
    const MatrixXd& gain = fwd.sol.data;
    if (fwd.nsource <= 0 || gain.cols() != 3 * static_cast<Index>(fwd.nsource) || fwd.src.size() != 2) {
        return;
    }
    constexpr std::array<int, 2> kTypes{0, 2};
    constexpr std::array<const char*, 2> kTypeNames{"MEG gradiometers", "EEG"};
    std::array<VectorXd, 2> sensitivity{VectorXd::Zero(fwd.nsource), VectorXd::Zero(fwd.nsource)};
    for (Index row = 0; row < gain.rows() && row < static_cast<Index>(fwd.info.chs.size()); ++row) {
        const int type = sensor_type(fwd.info.chs[static_cast<std::size_t>(row)]);
        for (std::size_t t = 0; t < kTypes.size(); ++t) {
            if (type == kTypes[t]) {
                sensitivity[t] += gain.row(row).array().square().matrix().reshaped(3, fwd.nsource).colwise().sum().transpose();
            }
        }
    }
    for (VectorXd& values : sensitivity) {
        values = values.cwiseSqrt();
        if (values.maxCoeff() > 0.0) {
            values /= values.maxCoeff();
        }
    }

    // Both hemispheres of the inflated surface, the sources at their vertices
    viz::BrainSnapshot snapshot;
    std::array<std::shared_ptr<viz::BrainSurface>, 2> hemispheres;
    std::array<SurfaceGraph, 2> graphs;
    for (int h = 0; h < 2; ++h) {
        const SourceSpaceHemisphere* hemisphere = fwd.src.hemisphereAt(h);
        const FreeSurferSurface surface("sample", h, "inflated", subjectsDir);
        if (!hemisphere || surface.rr().rows() != hemisphere->np) {
            Log::warning("Cannot show the sensitivity: no inflated surface of 'sample' in {}", subjectsDir.string());
            return;
        }
        auto brain = std::make_shared<viz::BrainSurface>();
        brain->fromSurface(surface);
        brain->setHemi(h);
        graphs[static_cast<std::size_t>(h)] = graph_of(*brain);
        snapshot.set_surface(h == 0 ? "lh_inflated" : "rh_inflated", brain);
        hemispheres[static_cast<std::size_t>(h)] = std::move(brain);
    }
    const Index lhSources = fwd.src.hemisphereAt(0)->nuse;
    snapshot.view().surfaceType = "inflated";
    snapshot.view().overlayMode = viz::ModeSourceEstimate;
    snapshot.view().zoom = 3.0f;
    snapshot.set_background(viz::Color::white());

    // One row per sensor type, its colours from its weakest to its strongest source
    const viz::Font font{"", 0.0, 13.0};
    viz::Font bold = font;
    bold.bold = true;
    constexpr double kView = 400.0;
    constexpr double kViewHeight = 290.0;
    constexpr double kRowTitle = 28.0;
    constexpr double kBar = 110.0;
    viz::Canvas canvas(2.0 * kView + kBar, 2.0 * (kRowTitle + kViewHeight), viz::Color::white());
    canvas.set_antialiasing(true);
    for (std::size_t t = 0; t < kTypes.size(); ++t) {
        const double low = std::floor(10.0 * sensitivity[t].minCoeff()) / 10.0;
        for (int h = 0; h < 2; ++h) {
            const auto hemi = static_cast<std::size_t>(h);
            const SourceSpaceHemisphere* hemisphere = fwd.src.hemisphereAt(h);
            const VectorXd values = sensitivity[t].segment(h == 0 ? 0 : lhSources, hemisphere->nuse);
            const VectorXf spread = spread_over_surface(graphs[hemi], hemisphere->vertno, values, 0.012f, 4);
            hemispheres[hemi]->applySourceEstimateColors(hot_colors(spread, static_cast<float>(low), 1.0f));
        }
        const double top = static_cast<double>(t) * (kRowTitle + kViewHeight);
        canvas.set_font(bold);
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{0.0, top, 2.0 * kView, kRowTitle}, viz::Align::Center, kTypeNames[t]);
        for (int h = 0; h < 2; ++h) {
            snapshot.view().visibility.lh = h == 0;
            snapshot.view().visibility.rh = h == 1;
            snapshot.view().preset = static_cast<int>(h == 0 ? viz::ViewPreset::Left : viz::ViewPreset::Right);
            const auto image = std::make_shared<const viz::Image>(snapshot.render(static_cast<int>(kView), static_cast<int>(kViewHeight), 2.0));
            canvas.draw_image(viz::Rect{h * kView, top + kRowTitle, kView, kViewHeight}, image, true);
        }
        draw_colorbar(canvas, viz::Rect{2.0 * kView + 20.0, top + kRowTitle + 40.0, 18.0, kViewHeight - 70.0}, low, 1.0, "relative", font);
    }
    viz::FigureWriter::save(canvas.take(), "sensitivity",
                            std::format("Sensitivity of the gradiometers and of the EEG to each of the {} sources, the norm of its three "
                                        "gain-matrix columns relative to the largest, on the inflated hemispheres seen from the side: the "
                                        "gradiometers see little of the deep and radial sources at the bottom of sulci, the EEG sensitivity varies less.",
                                        fwd.nsource));
}

//=============================================================================================================
/**
 * @param[in] r        A sensor position, relative to the centre of the head.
 * @param[in] center   The centre of the head in the plane of the map.
 *
 * @return The position of the sensor on a topographic map: projected azimuthally around the centre, as
 *         mne.viz.plot_topomap does.
 */
viz::Point project_sensor(const Vector3d& r, const Vector2d& center)
{
    const double polar = std::acos(std::clamp(r.z() / r.norm(), -1.0, 1.0));
    const double azimuth = std::atan2(r.y(), r.x());
    const double distance = polar * r.norm() / (std::numbers::pi / 2.0);
    return {center.x() + distance * std::cos(azimuth), center.y() + distance * std::sin(azimuth)};
}

//=============================================================================================================
/**
 * Writes the magnetometer field and the EEG potential of a 10 nAm dipole, normal to the cortex at the source the
 * magnetometers see best, as topographic maps.
 *
 * @param[in] fwd    The forward solution, free orientations.
 * @param[in] info   The measurement info with the digitizer points.
 */
void write_dipole_field_figure(const Forward& fwd, const Info& info)
{
    const MatrixXd& gain = fwd.sol.data;
    if (fwd.nsource <= 0 || gain.cols() != 3 * static_cast<Index>(fwd.nsource) || fwd.src.size() != 2) {
        return;
    }
    // The source with the strongest magnetometer field, oriented along its cortical normal in head coordinates
    std::vector<Index> magnetometers;
    std::vector<Index> electrodes;
    magnetometers.reserve(fwd.info.chs.size());
    electrodes.reserve(fwd.info.chs.size());
    for (Index row = 0; row < gain.rows() && row < static_cast<Index>(fwd.info.chs.size()); ++row) {
        const int type = sensor_type(fwd.info.chs[static_cast<std::size_t>(row)]);
        if (type == 1) {
            magnetometers.push_back(row);
        } else if (type == 2) {
            electrodes.push_back(row);
        }
    }
    if (magnetometers.empty() || electrodes.empty()) {
        return;
    }
    Index source = 0;
    double strongest = -1.0;
    for (Index s = 0; s < fwd.nsource; ++s) {
        double power = 0.0;
        for (const Index row : magnetometers) {
            power += gain.block(row, 3 * s, 1, 3).squaredNorm();
        }
        if (power > strongest) {
            strongest = power;
            source = s;
        }
    }
    const SourceSpaceHemisphere* lh = fwd.src.hemisphereAt(0);
    const SourceSpaceHemisphere* rh = fwd.src.hemisphereAt(1);
    if (!lh || !rh) {
        return;
    }
    const bool left = source < lh->nuse;
    const SourceSpaceHemisphere& hemisphere = left ? *lh : *rh;
    const int vertex = hemisphere.vertno(left ? source : source - lh->nuse);
    Vector3f normal = hemisphere.nn.row(vertex).transpose();
    if (hemisphere.coord_frame == FIFFV_COORD_MRI && fwd.coord_frame == FIFFV_COORD_HEAD) {
        normal = fwd.mri_head_t.rot() * normal;
    }
    const Vector3f position = fwd.source_rr.row(source).transpose();
    const VectorXd field = gain.middleCols(3 * source, 3) * normal.cast<double>() * 10e-9; // 10 nAm

    // Sensor positions on the maps: magnetometers in device, electrodes in head coordinates
    float radius = 0.0f;
    const Vector3f originHead = viz::SensorFieldMapper::fitSphereOrigin(info, &radius);
    float origin[3] = {originHead.x(), originHead.y(), originHead.z()};
    mne::Transform::apply_trans(origin, info.dev_head_t.inverted(), true);
    const Vector3d originDevice(origin[0], origin[1], origin[2]);
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    constexpr double kMap = 480.0;
    constexpr double kHeight = 420.0;
    viz::Canvas canvas(2.0 * kMap, kHeight, viz::Color::white());
    const std::array<std::pair<const std::vector<Index>*, bool>, 2> panels{{{&magnetometers, true}, {&electrodes, false}}};
    for (std::size_t p = 0; p < panels.size(); ++p) {
        const bool meg = panels[p].second;
        const Vector3d center = meg ? originDevice : originHead.cast<double>();
        std::vector<viz::SensorLayout::Sensor> sensors;
        std::vector<double> values;
        sensors.reserve(panels[p].first->size());
        values.reserve(panels[p].first->size());
        for (const Index row : *panels[p].first) {
            const ChannelInfo& ch = fwd.info.chs[static_cast<std::size_t>(row)];
            sensors.push_back({ch.ch_name, project_sensor(ch.chpos.r0.cast<double>() - center, center.head<2>())});
            values.push_back(field(row) * (meg ? 1e15 : 1e6)); // T -> fT, V -> uV
        }
        viz::TopoMapFigure map;
        viz::TopoInterpolatorOptions options;
        options.extrapolation = meg ? viz::TopoExtrapolation::Local : viz::TopoExtrapolation::Head;
        map.set_options(options);
        map.set_sensors(std::move(sensors));
        map.set_head({center.x(), center.y()}, radius);
        map.set_values(std::move(values));
        map.set_colormap("RedBlue");
        map.set_colorbar_label(meg ? "fT" : "uV");
        map.set_title(meg ? std::format("{} magnetometers", magnetometers.size()) : std::format("{} EEG electrodes", electrodes.size()));
        map.resize(kMap, kHeight);
        canvas.save();
        canvas.translate(static_cast<double>(p) * kMap, 0.0);
        map.draw(canvas, metrics, font);
        canvas.restore();
    }
    viz::FigureWriter::save(canvas.take(), "dipole_field",
                            std::format("Magnetometer field and EEG potential of a 10 nAm dipole normal to the cortex at source {} of the "
                                        "{} hemisphere, ({:.0f}, {:.0f}, {:.0f}) mm in head coordinates, the source whose field the "
                                        "magnetometers see best: a dipolar field pattern on the magnetometers, a broad potential on the EEG.",
                                        source, left ? "left" : "right", 1000.0f * position.x(), 1000.0f * position.y(), 1000.0f * position.z()));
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
    QCoreApplication a(argc, argv);

    QElapsedTimer timer0, timer1, timer2, timer3, timer4;
    float fTime0, fTime1, fTime2, fTime3, fTime4;

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("Example name");
    parser.addHelpOption();

    QCommandLineOption parameterOption("parameter", "The first parameter description.");
    parser.addOption(parameterOption);

    parser.process(a);

    // specify necessary information for forward computation
    std::shared_ptr<ForwardSolverSettings> pSettings = std::make_shared<ForwardSolverSettings>();


    pSettings->include_meg = true;
    pSettings->include_eeg = true;
    pSettings->accurate = true;
    pSettings->srcname = (QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects/sample/bem/sample-oct-6-src.fif").toStdString();
    pSettings->measname = (QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif").toStdString();
    pSettings->mriname = (QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/all-trans.fif").toStdString();
    pSettings->transname.clear();
    pSettings->bemname = (QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects/sample/bem/sample-5120-5120-5120-bem.fif").toStdString();
    pSettings->mindist = 5.0f / 1000.0f;
    pSettings->solname = (QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/Result/sample_audvis-meg-eeg-oct-6-fwd.fif").toStdString();

    // bring in dev_head transformation and Info
    // Init data loading and writing
    Raw raw = read_raw_fif(pSettings->measname).value();
    std::shared_ptr<Info> pInfo = std::make_shared<Info>(raw.info);

    mne::Transform meg_head_t = pInfo->dev_head_t;

    pSettings->meg_head_t = meg_head_t;
    pSettings->pInfo = pInfo;

    pSettings->checkIntegrity();

    timer0.start();
    std::shared_ptr<ForwardSolver> pFwdComputer = std::make_shared<ForwardSolver>(pSettings);
    fTime0 = timer0.elapsed();

    // perform the actual computation
    timer1.start();
    auto pFwdSolution = pFwdComputer->calculateFwd();
    fTime1 = timer1.elapsed();

    // store calculated forward solution
    timer2.start();
    if (auto written = pFwdSolution->write(mne::path_from_utf8(pSettings->solname)); !written) {
        Log::critical("{}", written.error().what());
        return 1;
    }
    fTime2 = timer2.elapsed();

    // read back to verify round-trip
    timer3.start();
    auto pFwdRead = std::make_shared<Forward>(mne::path_from_utf8(pSettings->solname));
    fTime3 = timer3.elapsed();

    // update head position and recompute
    timer4.start();
    pFwdComputer->updateHeadPos(meg_head_t, *pFwdSolution);
    fTime4 = timer4.elapsed();

    // Print timer results
    Log::info("The initialization took: {} ms.", fTime0);
    Log::info("The computation took: {} ms.", fTime1);
    Log::info("Storing the fwd solution took: {} ms.", fTime2);
    Log::info("Reading the fwd solution took: {} ms.", fTime3);
    Log::info("The recomputation took: {} ms.", fTime4);

    // Figures from the solution as read back, with its complete source space: how well the sensors see each
    // source, and the field of one source
    if (viz::FigureWriter::enabled() && pFwdRead) {
        write_sensitivity_figure(*pFwdRead, mne::path_from_utf8((QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects").toStdString()));
        write_dipole_field_figure(*pFwdRead, *pInfo);
    }
}
