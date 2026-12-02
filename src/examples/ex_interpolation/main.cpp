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

#include <mne/inv/source_estimate.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/viz/brain/geometryinfo.h>
#include <mne/viz/brain/mesh_interpolation.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/meshfactory.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/colormap.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/base/log.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QFile>
#include <QtCore/QCoreApplication>
#include <QCommandLineParser>
#include <QDateTime>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <iostream>
#include <memory>
#include <string>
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
 */
void writeFieldFigure(const BEMSurface& head, const VectorXf& values, const VectorXi& projected, const std::string& caption)
{
    if (values.size() == 0) {
        return;
    }
    // The colour range is the 95th percentile of the magnitudes, so the values next to the sensors saturate
    std::vector<float> magnitudes(values.data(), values.data() + values.size());
    std::ranges::transform(magnitudes, magnitudes.begin(), [](float v) { return std::abs(v); });
    const auto percentile = magnitudes.begin() + static_cast<std::ptrdiff_t>(0.95 * static_cast<double>(magnitudes.size() - 1));
    std::ranges::nth_element(magnitudes, percentile);
    const double maxAbs = std::max(static_cast<double>(*percentile), 1e-30);
    std::vector<std::uint32_t> colors(static_cast<std::size_t>(values.size()));
    for (Index i = 0; i < values.size(); ++i) {
        const Color rgb = map_color(Colormap::Mne, std::clamp(0.5 + 0.5 * values(i) / maxAbs, 0.0, 1.0));
        colors[static_cast<std::size_t>(i)] = packABGR(rgb.r, rgb.g, rgb.b);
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
    FigureWriter::save(canvas.take(), "field_on_head", caption);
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
#ifdef STATICBUILD
// Q_INIT_RESOURCE(mne_disp3d);
#endif

    QCoreApplication a(argc, argv);

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("ex_interpolation");
    parser.addHelpOption();

    QCommandLineOption subjectPathOption("subjectPath", "Selected subject path <subjectPath>.", "subjectPath", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects");
    QCommandLineOption surfOption("surfType", "Surface type <type>.", "type", "pial");
    QCommandLineOption annotOption("annotType", "Annotation type <type>.", "type", "aparc.a2009s");
    QCommandLineOption hemiOption("hemi", "Selected hemisphere <hemi>.", "hemi", "2");
    QCommandLineOption subjectOption("subject", "Selected subject <subject>.", "subject", "sample");
    QCommandLineOption sampleEvokedFileOption("ave", "Path to the evoked/average <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif");
    QCommandLineOption transFileOption("trans", "Path to the head to MRI transformation <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif");

    parser.addOption(surfOption);
    parser.addOption(annotOption);
    parser.addOption(hemiOption);
    parser.addOption(subjectOption);
    parser.addOption(subjectPathOption);
    parser.addOption(sampleEvokedFileOption);
    parser.addOption(transFileOption);

    parser.process(a);

    //acquire sensor positions

    // Load data
    Evoked evoked = read_evoked(parser.value(sampleEvokedFileOption).toStdU16String(), 0).value();

    // Build sensor position matrices
    int nEeg = 0, nMeg = 0;
    for (const ChannelInfo& info : evoked.info.chs) {
        if (info.kind == FIFFV_EEG_CH && info.unit == FIFF_UNIT_V)
            ++nEeg;
        if (info.kind == FIFFV_MEG_CH && info.unit == FIFF_UNIT_T)
            ++nMeg;
    }
    MatrixX3f eegSensors(nEeg, 3);
    MatrixX3f megSensors(nMeg, 3);
    int iEeg = 0, iMeg = 0;
    for (const ChannelInfo& info : evoked.info.chs) {
        if (info.kind == FIFFV_EEG_CH && info.unit == FIFF_UNIT_V) {
            eegSensors.row(iEeg++) = info.chpos.r0.transpose();
        }
        if (info.kind == FIFFV_MEG_CH && info.unit == FIFF_UNIT_T) {
            megSensors.row(iMeg++) = info.chpos.r0.transpose();
        }
    }

    // The sensors are in device coordinates, the surface in MRI coordinates
    const auto transHeadMri = mne::read_trans(parser.value(transFileOption).toStdU16String(), FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    if (transHeadMri) {
        const Matrix4f devMri = transHeadMri->trans * evoked.info.dev_head_t.trans;
        megSensors = ((megSensors.rowwise().homogeneous() * devMri.transpose()).leftCols<3>()).eval();
    } else {
        Log::warning("Sensors stay in device coordinates: {}", transHeadMri.error().what());
    }

    //acquire surface data
    BEMSurfaceSet t_sensorSurfaceVV((QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects/sample/bem/sample-5120-5120-5120-bem.fif").toStdU16String());

    //projecting with MEG
    qint64 startTimeProjecting = QDateTime::currentMSecsSinceEpoch();
    VectorXi mappedSubSet = GeometryInfo::projectSensors(t_sensorSurfaceVV[0].rr, megSensors);
    std::cout << "Projecting duration: " << QDateTime::currentMSecsSinceEpoch() - startTimeProjecting << " ms " << std::endl;

    //SCDC with cancel distance 0.03
    qint64 startTimeScdc = QDateTime::currentMSecsSinceEpoch();
    std::shared_ptr<MatrixXd> distanceMatrix = GeometryInfo::scdc(t_sensorSurfaceVV[0].rr, t_sensorSurfaceVV[0].neighbor_vert, mappedSubSet, 0.2);
    std::cout << "SCDC duration: " << QDateTime::currentMSecsSinceEpoch() - startTimeScdc << " ms " << std::endl;

    //filter out bad MEG channels
    GeometryInfo::filterBadChannels(distanceMatrix, evoked.info, FIFFV_MEG_CH);

    //weight matrix
    qint64 startTimeWMat = QDateTime::currentMSecsSinceEpoch();
    std::shared_ptr<SparseMatrix<float>> interpolationMatrix = MeshInterpolation::createInterpolationMat(mappedSubSet,
                                                                                                         distanceMatrix,
                                                                                                         MeshInterpolation::linear,
                                                                                                         FLOAT_INFINITY);
    std::cout << "Weight matrix duration: " << QDateTime::currentMSecsSinceEpoch() - startTimeWMat << " ms " << std::endl;

    //realtime interpolation (1 iteration)
    VectorXd signal = VectorXd::Random(megSensors.rows());
    qint64 startTimeRTI = QDateTime::currentMSecsSinceEpoch();
    MeshInterpolation::interpolateSignal(*interpolationMatrix, signal.cast<float>());
    std::cout << "Real time interpol. : " << QDateTime::currentMSecsSinceEpoch() - startTimeRTI << " ms " << std::endl;

    // The magnetometer values at the peak of their RMS between 50 and 200 ms, interpolated onto the head surface
    if (FigureWriter::enabled()) {
        std::vector<int> magnetometers;
        magnetometers.reserve(static_cast<std::size_t>(nMeg));
        for (int ch = 0; ch < std::ssize(evoked.info.chs); ++ch) {
            if (evoked.info.chs[ch].kind == FIFFV_MEG_CH && evoked.info.chs[ch].unit == FIFF_UNIT_T) {
                magnetometers.push_back(ch);
            }
        }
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
        if (field.size() == t_sensorSurfaceVV[0].rr.rows()) {
            writeFieldFigure(t_sensorSurfaceVV[0], field, mappedSubSet,
                             std::format("'{}' at {:.0f} ms: the {} magnetometer values interpolated onto the {} vertices of the head surface by inverse "
                                         "surface-constrained distance, from the left, the right and above; the colour range is the 95th percentile, so the "
                                         "projected sensors and the extrapolated neck saturate.",
                                         evoked.comment, 1000.0 * evoked.times(peak), measured.size(), field.size()));
        }
    }

    return 0;
}
