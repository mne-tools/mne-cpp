//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <doerfelruben@aol.com>
 * @since    0.1.0
 * @date     January, 2020
 * @brief     Fit continuous HPI coils on raw data with SSP and write the head positions for comparison with MaxFilter.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/string_utils.h>
#include <mne/fiff/fiff.h>
#include <mne/fiff/fiff_info.h>
#include <mne/fiff/fiff_dig_point_set.h>
#include <mne/inv/hpi/inv_hpi_fit.h>
#include <mne/inv/hpi/inv_hpi_data_updater.h>
#include <mne/math/matrix_io.h>
#include <mne/base/log.h>
#include <mne/fwd/fwd_coil_set.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtCore/QCoreApplication>
#include <QFile>
#include <QCommandLineParser>
#include <QGenericMatrix>
#include <QElapsedTimer>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iostream>
#include <memory>
#include <numbers>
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
    const viz::Transform shift{1.0, 0.0, 0.0, 1.0, x, y};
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
 * @param[in] position   Head positions, one row per fit, in the MaxFilter layout of InvHpiFit::storeHeadPosition().
 * @param[in] row        Row of @p position.
 * @param[in] reference  Rotation the angle is measured from.
 *
 * @return The angle in degrees between the device-to-head rotation of row @p row and @p reference.
 */
double rotation_angle(const MatrixXd& position, Index row, const Quaterniond& reference)
{
    const Vector3d q = position.block<1, 3>(row, 1).transpose();
    const Quaterniond rotation(std::sqrt(std::max(0.0, 1.0 - q.squaredNorm())), q.x(), q.y(), q.z());
    return reference.angularDistance(rotation) * 180.0 / std::numbers::pi;
}

//=============================================================================================================
/**
 * Writes the fitted head position (x, y, z of the device-to-head translation and the rotation away from the
 * dev_head_t of the file) over time, together with the MaxFilter head positions of the same recording, if
 * given, as a figure.
 *
 * @param[in] position    The fits, one row per fit in the layout of InvHpiFit::storeHeadPosition().
 * @param[in] times       Start of the window of each fit in s.
 * @param[in] window      Length of the windows in s.
 * @param[in] maxfilter   MaxFilter head positions in the same layout, time in s in column 0; may be empty.
 * @param[in] devHeadT    The dev_head_t of the file.
 */
void write_head_position_figure(const MatrixXd& position, const std::vector<double>& times, double window, const MatrixXd& maxfilter, const FiffCoordTrans& devHeadT)
{
    if (position.rows() < 2 || position.cols() < 7) {
        return;
    }
    const Quaterniond reference(devHeadT.trans.block<3, 3>(0, 0).cast<double>());
    const bool hasReference = maxfilter.rows() > 0 && maxfilter.cols() >= 7;
    std::vector<double> referenceTimes;
    if (hasReference) {
        referenceTimes.assign(maxfilter.col(0).data(), maxfilter.col(0).data() + maxfilter.rows());
    }

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    constexpr double kWidth = 480.0;
    constexpr double kHeight = 300.0;
    viz::DisplayList figure{2.0 * kWidth, 2.0 * kHeight, viz::Color::white(), {}};
    const std::array<std::pair<std::string, std::string>, 4> panels{{{"x", "mm"}, {"y", "mm"}, {"z", "mm"}, {"rotation from dev_head_t", "degrees"}}};
    for (std::size_t p = 0; p < panels.size(); ++p) {
        const auto value = [&](const MatrixXd& fits, Index row) {
            return p < 3 ? 1000.0 * fits(row, static_cast<Index>(4 + p)) : rotation_angle(fits, row, reference);
        };
        std::vector<double> fitted(static_cast<std::size_t>(position.rows()));
        for (Index row = 0; row < position.rows(); ++row) {
            fitted[static_cast<std::size_t>(row)] = value(position, row);
        }
        viz::LineChart chart;
        chart.add_series(times, fitted, "MNE-CPP", viz::Color{30, 100, 200});
        if (hasReference) {
            std::vector<double> expected(static_cast<std::size_t>(maxfilter.rows()));
            for (Index row = 0; row < maxfilter.rows(); ++row) {
                expected[static_cast<std::size_t>(row)] = value(maxfilter, row);
            }
            chart.add_series(referenceTimes, expected, "MaxFilter", viz::Color{220, 110, 20}, viz::LineStyle::Dash);
        }
        chart.set_title(panels[p].first);
        chart.set_x_label("time (s)");
        chart.set_y_label(panels[p].second);
        place(figure, chart.render(kWidth, kHeight, metrics, font), p % 2 == 0 ? 0.0 : kWidth, p < 2 ? 0.0 : kHeight);
    }
    viz::FigureWriter::save(figure, "head_position",
                            std::format("Head position from {} continuous HPI fits of {:.0f} ms windows, plotted at their start: the "
                                        "device-to-head translation (x, y, z) and the rotation away from the dev_head_t of the file{}.",
                                        position.rows(), 1000.0 * window, hasReference ? ", with the MaxFilter head positions of the same recording dashed" : ""));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

//=============================================================================================================
/**
 * Hpi fitting example to facilitade the use of the HPI fitting class. This example can further be used as CL tool
 * to get an impression of head movements and the quality of the fitting.
 *
 * Example:
 *
 * ex_hpiFit --fileIn C:/Git/mne-cpp/bin/MNE-sample-data/chpi/raw/phantom/2khz_3.fif --freqs 293,307,314,321 --verbose 1 --fileOut 2k_3 --buffer 600 --save 1
 *
 * By default, the example uses the resources/data/mne-cpp-test-data set.
 *
 */

int main(int argc, char* argv[])
{
    QElapsedTimer timer;
    QCoreApplication a(argc, argv);

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("hpiFit Example");
    parser.addHelpOption();
    Log::info("Please download the mne-cpp-test-data folder from Github (mne-tools) into mne-cpp/resources/data.");

    QCommandLineOption inFile("fileIn", "The input file.", "in", QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif");
    QCommandLineOption inWindow("window", "The window size for the HPI fit in ms.", "in", "400");
    QCommandLineOption inStep("step", "The step size in ms.", "in", "10");
    QCommandLineOption inFreqs("freqs", "The frequencies used.", "in", "154,158,161,166");
    QCommandLineOption inSave("save", "Store the fitting results [0,1].", "in", "0");
    QCommandLineOption inVerbose("verbose", "Print to command line [0,1].", "in", "1");
    QCommandLineOption inFast("fast", "Do fast fits [0,1].", "in", "0");
    QCommandLineOption outName("fileOut", "The output file name for movement data.", "out", "position.txt");
    QCommandLineOption inMaxFilter("maxfilter", "MaxFilter head positions of the input file, for comparison in the figure.", "in", QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/Result/ref_hpiFit_pos.txt");

    parser.addOption(inFile);
    parser.addOption(inWindow);
    parser.addOption(inStep);
    parser.addOption(inFreqs);
    parser.addOption(inSave);
    parser.addOption(inVerbose);
    parser.addOption(inFast);
    parser.addOption(outName);
    parser.addOption(inMaxFilter);

    parser.process(a);

    float fWindow = parser.value(inWindow).toFloat() / 1000.0; // convert to seconds
    if (fWindow <= 0.0) {
        // check for proper buffer size
        Log::warning("Window <= 0. Window was set to 200 ms.");
        fWindow = 0.2f;
    }
    float fStep = parser.value(inStep).toFloat() / 1000; // convert to seconds
    if (fStep <= 0.0) {
        // check for proper step size
        Log::warning("Step <= 0. Step size was set to 0.1 seconds.");
        fStep = 0.1f;
    }
    QStringList lFreqs = parser.value(inFreqs).split(",");
    bool bSave = parser.value(inSave).toInt();
    bool bVerbose = parser.value(inVerbose).toInt();
    bool bFast = parser.value(inFast).toInt();
    QString sNameOut(parser.value(outName));

    // Init data loading and writing
    FiffRawData raw(parser.value(inFile).toStdString());
    std::shared_ptr<FiffInfo> pFiffInfo = std::make_shared<FiffInfo>(raw.info);

    // Setup comparison of transformation matrices
    FiffCoordTrans transDevHead = pFiffInfo->dev_head_t; // transformation that only updates after big head movements
    float fThreshRot = 5.0f;                             // in degree
    float fThreshTrans = 0.005f;                         // in m

    // Set up the reading parameters
    RowVectorXi vecPicks = pFiffInfo->pick_types(true, false, false);

    MatrixXd matData, matTimes;

    fiff_int_t from, to;
    fiff_int_t first = raw.first_samp;
    fiff_int_t last = raw.last_samp;

    // create time vector that specifies when to fit
    int iQuantum = floor(static_cast<double>(fWindow) * pFiffInfo->sfreq); // window size
    int iQuantumT = floor(static_cast<double>(fStep) * pFiffInfo->sfreq);  // samples between fits
    int iN = (last - first) / iQuantumT - iQuantum / iQuantumT;
    RowVectorXf vecTime = RowVectorXf::LinSpaced(iN, 0, iN - 1);

    // matPosition matrix to save hpi fit results
    MatrixXd matPosition;

    // setup informations for HPI fit (VectorView)
    std::vector<int> vecFreqs(lFreqs.size());
    for (int i = 0; i < lFreqs.size(); i++) {
        vecFreqs[i] = lFreqs[i].toInt();
    }

    std::vector<double> vecError(lFreqs.size());
    VectorXd vecGoF;
    FiffDigPointSet fittedPointSet;

    // setup Projectors
    // Use SSP + SGM + calibration
    MatrixXd matProjectors = MatrixXd::Identity(pFiffInfo->chs.size(), pFiffInfo->chs.size());

    //Do a copy here because we are going to change the activity flags of the SSP's
    FiffInfo infoTemp = *(pFiffInfo.get());

    //Turn on all SSP
    for (int i = 0; i < std::ssize(infoTemp.projs); ++i) {
        infoTemp.projs[i].active = true;
    }

    //Create the projector for all SSP's on
    infoTemp.make_projector(matProjectors);

    //set columns of matrix to zero depending on bad channels indexes
    for (qint32 j = 0; j < static_cast<int>(infoTemp.bads.size()); ++j) {
        matProjectors.col(mne::index_of(infoTemp.ch_names, infoTemp.bads.at(j))).setZero();
    }

    // if debugging files are necessary set bDoDebug = true;
    QString sHPIResourceDir = QCoreApplication::applicationDirPath() + "/HPIFittingDebug";

    InvHpiDataUpdater hpiDataUpdater = InvHpiDataUpdater(pFiffInfo);
    InvHpiFit HPI = InvHpiFit(hpiDataUpdater.getSensors());

    MatrixXd matAmplitudes;
    MatrixXd matCoilLoc(4, 3);

    // ordering of frequencies
    from = first + vecTime(0);
    to = from + iQuantum;
    if (!raw.read_raw_segment(matData, matTimes, from, to)) {
        Log::critical("error during read_raw_segment");
        return -1;
    }

    // order frequencies
    timer.start();
    hpiDataUpdater.prepareDataAndProjectors(matData, matProjectors);
    const auto& matProjectedData = hpiDataUpdater.getProjectedData();
    const auto& matPreparedProjectors = hpiDataUpdater.getProjectors();
    const auto& matCoilsHead = hpiDataUpdater.getHpiDigitizer();
    InvHpiModelParameters hpiModelParameters(vecFreqs,
                                             pFiffInfo->sfreq,
                                             pFiffInfo->linefreq,
                                             bFast);

    HpiFitResult hpiFitResult;
    HPI.fit(matProjectedData, matPreparedProjectors, hpiModelParameters, matCoilsHead, true, hpiFitResult);
    hpiModelParameters = InvHpiModelParameters(hpiFitResult.hpiFreqs,
                                               pFiffInfo->sfreq,
                                               pFiffInfo->linefreq,
                                               bFast);

    float fTimer = 0.0;

    // read and fit
    for (int i = 0; i < vecTime.size(); i++) {
        from = first + vecTime(i) * iQuantumT;
        to = from + iQuantum;
        if (to > last) {
            to = last;
            Log::warning("Block size < iQuantum {}", iQuantum);
        }
        // Reading
        if (!raw.read_raw_segment(matData, matTimes, from, to)) {
            Log::critical("error during read_raw_segment");
            return -1;
        }

        timer.start();
        hpiDataUpdater.prepareDataAndProjectors(matData, matProjectors);
        const auto& matProjectedDataLoop = hpiDataUpdater.getProjectedData();
        const auto& matPreparedProjectorsLoop = hpiDataUpdater.getProjectors();
        HPI.fit(matProjectedDataLoop,
                matPreparedProjectorsLoop,
                hpiModelParameters,
                matCoilsHead,
                hpiFitResult);
        fTimer = timer.elapsed();

        InvHpiFit::storeHeadPosition(vecTime(i), hpiFitResult.devHeadTrans.trans, matPosition, hpiFitResult.GoF, hpiFitResult.errorDistances);
        matPosition(i, 9) = fTimer;
        // if big head displacement occures, update debHeadTrans
        if (InvHpiFit::compareTransformation(transDevHead.trans, hpiFitResult.devHeadTrans.trans, fThreshRot, fThreshTrans)) {
            transDevHead = hpiFitResult.devHeadTrans;
            Log::info("dev_head_t has been updated.");
        }
        if (bVerbose) {
            Log::info("Iteration {} Of {} Duration {} ms Error {} {} {} {} GoF {} {} {} {}", i, vecTime.size(), fTimer, hpiFitResult.errorDistances[0] * 1000, hpiFitResult.errorDistances[1] * 1000, hpiFitResult.errorDistances[2] * 1000, hpiFitResult.errorDistances[3] * 1000, hpiFitResult.GoF[0], hpiFitResult.GoF[1], hpiFitResult.GoF[2], hpiFitResult.GoF[3]);
        }
    }
    Log::info("Iterations: {} Average GoF: {} % Average Error: {} mm Average Duration: {} ms", vecTime.size(), matPosition.col(7).mean() * 100, matPosition.col(8).mean() * 1000, matPosition.col(9).mean());

    if (bSave) {
        mne::write_matrix(matPosition, QString(QCoreApplication::applicationDirPath() + "/MNE-sample-data/" + sNameOut).toStdString());
    }

    // Each fit starts iQuantumT samples after the previous one
    std::vector<double> vecFitTimes(static_cast<std::size_t>(vecTime.size()));
    for (std::size_t i = 0; i < vecFitTimes.size(); ++i) {
        vecFitTimes[i] = vecTime(static_cast<Index>(i)) * iQuantumT / pFiffInfo->sfreq;
    }
    MatrixXd matMaxFilter;
    if (QFile::exists(parser.value(inMaxFilter))) {
        mne::read_matrix(matMaxFilter, parser.value(inMaxFilter).toStdString());
    }
    write_head_position_figure(matPosition, vecFitTimes, fWindow, matMaxFilter, pFiffInfo->dev_head_t);
}
