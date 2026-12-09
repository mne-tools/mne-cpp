//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>;
 *           Blerta Hamzallari <blerta.hamzallari@tu-ilmenau.de>;
 *           Felix Griesau <Felix.Griesau@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Simon Heinke <Simon.Heinke@tu-ilmenau.de>
 * @since    0.1.0
 * @date     May, 2017
 * @brief    Map evoked MEG values onto a surface mesh with surface-constrained distances (GeometryInfo) and interpolation weights.
 *
 * The magnetometers are moved into MRI coordinates (dev_head_t and the head to MRI transformation) and projected
 * onto the head surface of the BEM. With MNE_CPP_FIGURE_DIR set, the magnetometer values at the peak of the
 * response, interpolated onto the head surface, are rendered on the CPU (BrainSnapshot) and written as a figure.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/fwd/fwd.h>
#include <mne/inv/inv.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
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
 * Renders the interpolated field on the head surface from the left, from the right and from above, with the
 * vertices the sensors were projected onto and a colour bar, and writes it as a figure.
 *
 * @param[in] head        The head surface, in MRI coordinates.
 * @param[in] values      Interpolated value per vertex, in tesla.
 * @param[in] projected   Vertex each sensor was projected onto.
 * @param[in] caption     Caption of the figure.
 * @param[in] placement   Where the figure puts the sensors; the extrema of the field are added and it is written next to the figure.
 */
void writeFieldFigure(const BEMSurface& head, const VectorXf& values, const VectorXi& projected, const std::string& caption, FigurePlacement placement)
{
    if (values.size() == 0) {
        return;
    }
    Index largest = 0;
    Index smallest = 0;
    values.maxCoeff(&largest);
    values.minCoeff(&smallest);
    placement.add("field_max").at(head.rr.row(largest).transpose().cast<double>()).with_value(values(largest));
    placement.add("field_min").at(head.rr.row(smallest).transpose().cast<double>()).with_value(values(smallest));
    // The colour range is the 95th percentile of the magnitudes, so the values next to the sensors saturate
    std::vector<float> magnitudes(values.data(), values.data() + values.size());
    std::ranges::transform(magnitudes, magnitudes.begin(), [](float v) { return std::abs(v); });
    const auto percentile = magnitudes.begin() + static_cast<std::ptrdiff_t>(0.95 * static_cast<double>(magnitudes.size() - 1));
    std::ranges::nth_element(magnitudes, percentile);
    const double maxAbs = std::max(static_cast<double>(*percentile), 1e-30);
    std::vector<std::uint32_t> colors(static_cast<std::size_t>(values.size()));
    for (Index i = 0; i < values.size(); ++i) {
        const Color rgb = map_color(Colormap::Mne, std::clamp(0.5 + 0.5 * values(i) / maxAbs, 0.0, 1.0));
        colors[static_cast<std::size_t>(i)] = pack_abgr(rgb.r, rgb.g, rgb.b);
    }
    auto scalp = std::make_shared<BrainSurface>();
    scalp->fromBemSurface(head, Color{200, 200, 200});
    scalp->setTissueType(BrainSurface::TissueSkin);
    scalp->applySourceEstimateColors(colors);
    std::vector<Eigen::Vector3f> markers;
    markers.reserve(static_cast<std::size_t>(projected.size()));
    for (const int vertex : projected) {
        if (vertex >= 0 && vertex < head.rr.rows()) {
            markers.emplace_back(head.rr.row(vertex).transpose());
        }
    }

    BrainSnapshot snapshot;
    snapshot.set_surface("bem_head", scalp);
    snapshot.set_surface("dig_projected", MeshFactory::createBatchedSpheres(markers, 0.0015f, Color{40, 40, 40}));
    snapshot.scene().meg_field_key = "bem_head";
    snapshot.view().visibility.megFieldMap = true;
    snapshot.view().visibility.dig = true;
    snapshot.view().bemShader = ShaderMode::Standard;
    snapshot.set_background(Color::white());

    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    const Color text{51, 51, 51};
    constexpr double kWidth = 360.0;
    constexpr double kHeight = 360.0;
    constexpr double kTitle = 28.0;
    constexpr double kBar = 56.0;
    Canvas canvas(3 * kWidth, kTitle + kHeight + kBar, Color::white());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    const std::array<std::pair<ViewPreset, const char*>, 3> views{{{ViewPreset::Left, "from the left"}, {ViewPreset::Right, "from the right"}, {ViewPreset::Top, "from above"}}};
    for (std::size_t i = 0; i < views.size(); ++i) {
        snapshot.view().preset = static_cast<int>(views[i].first);
        const auto image = std::make_shared<const Image>(snapshot.render(static_cast<int>(kWidth), static_cast<int>(kHeight), 2.0));
        const double left = static_cast<double>(i) * kWidth;
        canvas.draw_image(Rect{left, kTitle, kWidth, kHeight}, image, true);
        canvas.set_pen(text);
        canvas.draw_text(Rect{left, 0.0, kWidth, kTitle}, Align::HCenter | Align::VCenter, views[i].second);
    }

    // Colour bar from -max to +max
    constexpr double kBarWidth = 400.0;
    constexpr int kSteps = 200;
    const double barLeft = (canvas.width() - kBarWidth) / 2.0;
    const double barTop = kTitle + kHeight + 8.0;
    for (int step = 0; step < kSteps; ++step) {
        const Color color = map_color(Colormap::Mne, (step + 0.5) / kSteps);
        canvas.fill_rect(Rect{barLeft + step * kBarWidth / kSteps, barTop, kBarWidth / kSteps + 0.5, 14.0}, Brush::solid(color));
    }
    canvas.set_pen(text);
    const double femto = maxAbs * 1e15;
    canvas.draw_text(Rect{barLeft - 110.0, barTop - 4.0, 100.0, 22.0}, Align::Right | Align::VCenter, std::format("<= {:.0f} fT", -femto));
    canvas.draw_text(Rect{barLeft + kBarWidth + 10.0, barTop - 4.0, 100.0, 22.0}, Align::Left | Align::VCenter, std::format(">= {:.0f} fT", femto));
    canvas.draw_text(Rect{barLeft, barTop + 16.0, kBarWidth, 24.0}, Align::HCenter | Align::VCenter, "interpolated magnetometer field (dots: projected sensors)");
    placement.save(FigureWriter::save(canvas.take(), "field_on_head", caption));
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
    CommandLineParser parser("ex_interpolation");
    parser.add_help_option();
    parser.add_option({{"surfType"}, "Surface type <type>.", "type", "pial"});
    parser.add_option({{"annotType"}, "Annotation type <type>.", "type", "aparc.a2009s"});
    parser.add_option({{"hemi"}, "Selected hemisphere <hemi>.", "hemi", "2"});
    parser.add_option({{"subject"}, "Selected subject <subject>.", "subject", "sample"});
    parser.add_option({{"subjectPath"}, "Selected subject path <subjectPath>.", "subjectPath", appDir + "/../resources/data/MNE-sample-data/subjects"});
    parser.add_option({{"ave"}, "Path to the evoked/average <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif"});
    parser.add_option({{"trans"}, "Path to the head to MRI transformation <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif"});

    parser.process(argc, argv, "ex_interpolation", MNE_CPP_VERSION);

    //acquire sensor positions

    // Load data
    // Baseline -200 to 0 ms, as mne.read_evokeds(baseline=(None, 0)); without it the DC offsets of the sensors dominate the field
    Evoked evoked = read_evoked(path_from_utf8(parser.value("ave")), 0, {{-0.2f, 0.0f}}).value();

    // The magnetometers, moved from device to MRI coordinates, where the head surface is
    std::vector<int> magnetometers;
    for (int ch = 0; ch < std::ssize(evoked.info.chs); ++ch) {
        if (evoked.info.chs[static_cast<std::size_t>(ch)].kind == FIFFV_MEG_CH && evoked.info.chs[static_cast<std::size_t>(ch)].unit == FIFF_UNIT_T) {
            magnetometers.push_back(ch);
        }
    }
    const auto transHeadMri = mne::read_trans(path_from_utf8(parser.value("trans")), FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    if (!transHeadMri) {
        Log::critical("The sensors cannot be placed on the head surface: {}", transHeadMri.error().what());
        return 1;
    }
    const auto sensorPositions = GeometryInfo::channelPositionsInMri(evoked.info, magnetometers, *transHeadMri);
    if (!sensorPositions) {
        Log::critical("The sensors cannot be placed on the head surface: {}", sensorPositions.error().what());
        return 1;
    }
    const MatrixX3f& megSensors = *sensorPositions;

    //acquire surface data
    BEMSurfaceSet t_sensorSurfaceVV(path_from_utf8(appDir + "/../resources/data/MNE-sample-data/subjects/sample/bem/sample-5120-5120-5120-bem.fif"));

    const auto nowMs = []() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    //projecting with MEG
    std::int64_t startTimeProjecting = nowMs();
    VectorXi mappedSubSet = GeometryInfo::projectSensors(t_sensorSurfaceVV[0].rr, megSensors);
    std::cout << "Projecting duration: " << nowMs() - startTimeProjecting << " ms " << std::endl;

    //SCDC with cancel distance 0.03
    std::int64_t startTimeScdc = nowMs();
    std::shared_ptr<MatrixXd> distanceMatrix = GeometryInfo::scdc(t_sensorSurfaceVV[0].rr, t_sensorSurfaceVV[0].neighbor_vert, mappedSubSet, 0.2);
    std::cout << "SCDC duration: " << nowMs() - startTimeScdc << " ms " << std::endl;

    //filter out bad MEG channels
    GeometryInfo::filterBadChannels(distanceMatrix, evoked.info, FIFFV_MEG_CH);

    //weight matrix
    std::int64_t startTimeWMat = nowMs();
    std::shared_ptr<SparseMatrix<float>> interpolationMatrix = MeshInterpolation::createInterpolationMat(mappedSubSet,
                                                                                                         distanceMatrix,
                                                                                                         MeshInterpolation::linear,
                                                                                                         FLOAT_INFINITY);
    std::cout << "Weight matrix duration: " << nowMs() - startTimeWMat << " ms " << std::endl;

    //realtime interpolation (1 iteration)
    VectorXd signal = VectorXd::Random(megSensors.rows());
    std::int64_t startTimeRTI = nowMs();
    MeshInterpolation::interpolateSignal(*interpolationMatrix, signal.cast<float>());
    std::cout << "Real time interpol. : " << nowMs() - startTimeRTI << " ms " << std::endl;

    // The magnetometer values at the peak of their RMS between 50 and 200 ms, interpolated onto the head surface
    if (FigureWriter::enabled()) {
        Index peak = 0;
        double peakRms = -1.0;
        for (Index t = 0; t < evoked.times.size(); ++t) {
            if (evoked.times(t) < 0.05f || evoked.times(t) > 0.2f) {
                continue;
            }
            double sum = 0.0;
            for (const int ch : magnetometers) {
                sum += evoked.data(ch, t) * evoked.data(ch, t);
            }
            if (sum > peakRms) {
                peakRms = sum;
                peak = t;
            }
        }
        VectorXf measured(static_cast<Index>(magnetometers.size()));
        for (Index i = 0; i < measured.size(); ++i) {
            measured(i) = static_cast<float>(evoked.data(magnetometers[static_cast<std::size_t>(i)], peak));
        }
        const VectorXf field = MeshInterpolation::interpolateSignal(*interpolationMatrix, measured);
        // Where the figure puts the sensors: the magnetometers in MRI coordinates, as drawn on the head surface
        FigurePlacement placement(FigurePlacement::Frame::Mri);
        placement.set_time(evoked.times(peak));
        for (Index i = 0; i < megSensors.rows(); ++i) {
            placement.add("sensor").at(megSensors.row(i).transpose().cast<double>()).at_channel(evoked.info.chs[static_cast<std::size_t>(magnetometers[static_cast<std::size_t>(i)])].ch_name);
        }
        if (field.size() == t_sensorSurfaceVV[0].rr.rows()) {
            writeFieldFigure(t_sensorSurfaceVV[0], field, mappedSubSet,
                             std::format("'{}' at {:.0f} ms, baseline -200 to 0 ms: the {} magnetometer values, moved from device to MRI coordinates, "
                                         "interpolated onto the {} vertices of the head surface by inverse surface-constrained distance; from the left (anterior "
                                         "on the left), the right (anterior on the right) and above (anterior up, the left hemisphere on the left). The colour range is the 95th percentile, "
                                         "so the values at the projected sensors saturate; the face and the neck, far from every sensor, are extrapolated.",
                                         evoked.comment, 1000.0 * evoked.times(peak), measured.size(), field.size()),
                             std::move(placement));
        }
    }

    return 0;
}
