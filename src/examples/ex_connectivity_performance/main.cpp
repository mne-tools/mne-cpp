//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2019-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           johaenns <j.vorw01@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     April, 2019
 * @brief    Benchmark the run time of connectivity methods over channel and sample counts
 *
 * By default a short sweep (seconds) times every method over the channel count at a fixed sample count and over
 * the sample count at a fixed channel count, prints the median of five runs and, with MNE_CPP_FIGURE_DIR set,
 * writes them as a figure. --full runs the original sweep over trials, channels and samples (several hours),
 * logging every run into a folder next to the executable.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/connectivity/connectivity.h>
#include <mne/base/log.h>
#include <mne/base/process.h>

#include <mne/core/raw.h>


#include <mne/mne/mne_epoch_data_list.h>
#include <mne/mne/mne.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>
#include <mne/io/fiff/fiff_raw_io.h>

#include <stdio.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QFile>
#include <QDateTime>
#include <QDir>
#include <QCoreApplication>
#include <QCommandLineParser>
#include <QElapsedTimer>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <format>
#include <print>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// Global Defines
//=============================================================================================================

QString m_sCurrentDir;
int m_iCurrentIteration = 0;
int m_iNumberTrials;
int m_iNumberChannels;
int m_iNumberSamples;

/** The @ref mne::Log sink of this example: appends every warning to the log file of the current run. */
void writeWarningsToFile(Log::Level type, std::string_view message)
{
    const QString msg = QString::fromUtf8(message.data(), static_cast<qsizetype>(message.size()));
    QString dt = QDateTime::currentDateTime().toString("dd/MM/yyyy hh:mm:ss");
    QString txt; // = QString("[%1] ").arg(dt);

    bool writeToLog = false;

    switch (type) {
        case Log::Level::Warning:
            //txt += QString("{Warning} \t %1").arg(msg);
            txt += QString("%1").arg(msg);
            writeToLog = true;
            break;
        default:
            break;
    }

    if (!writeToLog) {
        return;
    }

    QString sFileName = m_sCurrentDir + "/" + QString::number(m_iNumberChannels) + "_" + QString::number(m_iNumberSamples) + "_" + QString::number(m_iNumberTrials) + ".log";

    QFile outFile(sFileName);

    if (outFile.open(QIODevice::WriteOnly | QIODevice::Append)) {
        QTextStream textStream(&outFile);
#if QT_VERSION > QT_VERSION_CHECK(6, 0, 0)
        using Qt::endl;
#endif
        textStream << txt << endl;
    } else {
        Log::debug("Unable to read data from file");
    }
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

//=============================================================================================================
/**
 * Appends the commands of @p panel to @p figure, moved by (x, y).
 *
 * @param[in, out] figure   The figure.
 * @param[in] panel         The panel.
 * @param[in] x             Left edge of the panel in the figure.
 * @param[in] y             Top edge of the panel in the figure.
 */
void place(mne::viz::DisplayList& figure, const mne::viz::DisplayList& panel, double x, double y)
{
    const mne::viz::Affine2D shift = mne::viz::Affine2D::translation(x, y);
    figure.commands.reserve(figure.commands.size() + panel.commands.size());
    for (mne::viz::Command command : panel.commands) {
        command.transform = command.transform * shift;
        for (mne::viz::Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        figure.commands.push_back(std::move(command));
    }
}

//=============================================================================================================
/**
 * Times one connectivity method on @p trials copies of the first rows and columns of @p data.
 *
 * @param[in, out] settings   Settings with sampling frequency, window and frequency bins; its data is replaced.
 * @param[in] info            Measurement info, for the node positions.
 * @param[in] data            Channels x samples.
 * @param[in] method          The method, e.g. "COH".
 * @param[in] channels        Number of channels used.
 * @param[in] samples         Number of samples used.
 * @param[in] trials          Number of trials.
 * @param[in] repeats         Number of timed runs.
 *
 * @return The median run time in milliseconds.
 */
double timeMethod(ConnectivitySettings& settings, const Info& info, const MatrixXd& data, const std::string& method, int channels, int samples, int trials,
                  int repeats)
{
    settings.clearAllData();
    settings.setNodePositions(info, RowVectorXi::LinSpaced(channels, 0, channels - 1));
    const MatrixXd block = data.topLeftCorner(channels, samples);
    for (int trial = 0; trial < trials; ++trial) {
        settings.append(block);
    }
    settings.setConnectivityMethods({method});
    std::vector<double> runs;
    runs.reserve(static_cast<std::size_t>(repeats));
    for (int run = 0; run < repeats; ++run) {
        settings.clearIntermediateData();
        const auto start = std::chrono::steady_clock::now();
        compute_connectivity(settings);
        runs.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    std::ranges::sort(runs);
    return runs[runs.size() / 2];
}

//=============================================================================================================
/**
 * The short sweep: every method over the channel count at 1000 samples and over the sample count at 64 channels,
 * 20 trials each, the median of five runs.
 *
 * @param[in] sRaw   The raw file the data is taken from.
 *
 * @return The exit code.
 */
int runShortSweep(const QString& sRaw)
{
    const std::vector<std::string> methods{"COR", "XCOR", "COH", "IMAGCOH", "PLI", "WPLI", "USPLI", "DSWPLI", "PLV"};
    const std::vector<int> channelCounts{32, 64, 128, 256};
    const std::vector<int> sampleCounts{500, 1000, 2000, 5000, 10000, 20000};
    constexpr int kFixedChannels = 64;
    constexpr int kFixedSamples = 1000;
    constexpr int kTrials = 20;
    constexpr int kRepeats = 5;

    Raw raw = read_raw_fif(sRaw.toStdString()).value();
    MatrixXd data;
    MatrixXd times;
    const int maxSamples = std::ranges::max(sampleCounts);
    if (!raw.read_raw_segment(data, times, raw.first_samp, raw.first_samp + maxSamples - 1) || data.rows() < std::ranges::max(channelCounts) ||
        data.cols() < maxSamples) {
        Log::critical("Cannot read {} samples of {} channels from {}", maxSamples, std::ranges::max(channelCounts), sRaw.toStdString());
        return 1;
    }

    ConnectivitySettings settings;
    settings.setSamplingFrequency(raw.info.sfreq);
    settings.setWindowType("hanning");
    settings.set_frequency_bins(8, 4);

    std::vector<std::vector<double>> byChannels(methods.size());
    std::vector<std::vector<double>> bySamples(methods.size());
    for (std::size_t m = 0; m < methods.size(); ++m) {
        for (const int channels : channelCounts) {
            byChannels[m].push_back(timeMethod(settings, raw.info, data, methods[m], channels, kFixedSamples, kTrials, kRepeats));
            std::println("{:8} {:4} channels {:5} samples {:3} trials: {:9.2f} ms", methods[m], channels, kFixedSamples, kTrials, byChannels[m].back());
        }
        for (const int samples : sampleCounts) {
            bySamples[m].push_back(timeMethod(settings, raw.info, data, methods[m], kFixedChannels, samples, kTrials, kRepeats));
            std::println("{:8} {:4} channels {:5} samples {:3} trials: {:9.2f} ms", methods[m], kFixedChannels, samples, kTrials, bySamples[m].back());
        }
    }

    if (mne::viz::FigureWriter::enabled()) {
        using namespace mne::viz;
        const FontTextMetrics metrics(FontLibrary::shared());
        const Font font{"", 0.0, 13.0};
        const auto chart = [&](const std::vector<int>& counts, const std::vector<std::vector<double>>& milliseconds, const std::string& title, const std::string& xLabel) {
            LineChart plot;
            plot.set_title(title);
            plot.set_x_label(xLabel);
            plot.set_y_label("median run time (ms)");
            const std::vector<double> x(counts.begin(), counts.end());
            for (std::size_t m = 0; m < methods.size(); ++m) {
                plot.add_series(x, milliseconds[m], methods[m], std::nullopt, m < 5 ? LineStyle::Solid : LineStyle::Dash);
            }
            return plot.render(500, 500, metrics, font);
        };
        DisplayList figure{1000.0, 500.0, Color::white(), {}};
        place(figure, chart(channelCounts, byChannels, std::format("{} samples, {} trials", kFixedSamples, kTrials), "channels"), 0.0, 0.0);
        place(figure, chart(sampleCounts, bySamples, std::format("{} channels, {} trials", kFixedChannels, kTrials), "samples"), 500.0, 0.0);
        FigureWriter::save(figure, "run_time",
                           std::format("Median run time of {} runs of each connectivity method on {} trials of the MNE sample data, over the channel count at "
                                       "{} samples (left) and over the sample count at {} channels (right), on the machine that built this page.",
                                       kRepeats, kTrials, kFixedSamples, kFixedChannels));
    }
    return 0;
}

//=============================================================================================================
/**
 * The full sweep: every method over 1 to 200 trials, 32 to 256 channels and 100 to 100000 samples, five runs each,
 * the library's warnings of every run written to a log file in a folder next to the executable.
 *
 * @param[in] sRaw   The raw file the data is taken from.
 *
 * @return The exit code.
 */
int runFullSweep(const QString& sRaw)
{
    Log::set_sink(writeWarningsToFile);
    m_sCurrentDir = QCoreApplication::applicationDirPath();

    //    printf("ThreadPool::global().thread_count(): %zu\n", ThreadPool::global().thread_count());

    //Parameters for performance test
    QStringList sConnectivityMethodList = QStringList() << "COR" << "XCOR" << "COH" << "IMAGCOH" << "PLI" << "WPLI" << "USPLI" << "DSWPLI" << "PLV";
    QList<int> lNumberTrials = QList<int>() << 1 << 5 << 10 << 20 << 50 << 100 << 200;
    QList<int> lNumberChannels = QList<int>() << 32 << 64 << 128 << 256;
    QList<int> lNumberSamples = QList<int>() << 100 << 200 << 300 << 400 << 500 << 600 << 700 << 800 << 900 << 1000 << 2000 << 3000 << 4000 << 5000 << 6000 << 7000 << 8000 << 9000 << 10000 << 20000 << 30000 << 40000 << 50000 << 60000 << 70000 << 80000 << 90000 << 100000;

    int iNumberRepeats = 5;
    int iStorageModeActive = 0;


    // Create sensor level data
    QElapsedTimer timer;
    qint64 iTime = 0;
    timer.start();

    MatrixXd matDataOrig, matData;
    MatrixXd times;
    Raw raw = read_raw_fif(sRaw.toStdString()).value();

    bool readSuccessful = false;

    readSuccessful = raw.read_raw_segment(matDataOrig, times, raw.first_samp, raw.first_samp + 100001);

    if (!readSuccessful) {
        Log::debug("Could not read raw segment.");
    }

    //Perform connectivity performance tests
    ConnectivitySettings connectivitySettings;
    connectivitySettings.setSamplingFrequency(raw.info.sfreq);
    connectivitySettings.setWindowType("hanning");
    connectivitySettings.set_frequency_bins(8, 4);
    connectivitySettings.set_keep_trial_data(iStorageModeActive != 0);

    QMap<int, QMap<int, MatrixXd>> matInputData;

    for (int j = 0; j < lNumberChannels.size(); ++j) {
        QMap<int, MatrixXd> mapChannelsSamples;

        for (int i = 0; i < lNumberSamples.size(); ++i) {
            mapChannelsSamples[lNumberSamples.at(i)] = matDataOrig.block(0, 0, lNumberChannels.at(j), lNumberSamples.at(i));
        }

        matInputData[lNumberChannels.at(j)] = mapChannelsSamples;
    }

    iTime = timer.elapsed();
    Log::debug("Prepare data {}", iTime);
    timer.restart();

    Log::warning("matInputData[256][40000].first().rows() {}", matInputData[256][40000].rows());
    Log::warning("matInputData[256][40000].first().cols() {}", matInputData[256][40000].cols());
    Log::warning("matInputData[32][500].rows() {}", matInputData[32][500].rows());
    Log::warning("matInputData[32][500].cols() {}", matInputData[32][500].cols());
    Log::warning("matInputData[64][100000].rows() {}", matInputData[64][100000].rows());
    Log::warning("matInputData[64][100000].cols() {}", matInputData[64][100000].cols());

    for (int j = 0; j < lNumberSamples.size(); ++j) {
        for (int k = 0; k < lNumberChannels.size(); ++k) {
            connectivitySettings.clearAllData();

            matData = matInputData[lNumberChannels.at(k)][lNumberSamples.at(j)];

            RowVectorXi picks = RowVectorXi::LinSpaced(lNumberChannels.at(k), 1, lNumberChannels.at(k) + 1);
            connectivitySettings.setNodePositions(raw.info, picks);

            for (int l = 0; l < lNumberTrials.size(); ++l) {
                //Create data to work on

                while (connectivitySettings.size() < lNumberTrials.at(l)) {
                    connectivitySettings.append(matData);
                }

                for (int i = 0; i < sConnectivityMethodList.size(); ++i) {
                    m_iNumberTrials = lNumberTrials.at(l);
                    m_iNumberChannels = lNumberChannels.at(k);
                    m_iNumberSamples = lNumberSamples.at(j);

                    //Create new folder
                    m_sCurrentDir = QCoreApplication::applicationDirPath() + QString("/connectivity_performance_%1_%2_%3/%4/%5_%6_%7").arg(QString::fromStdString(mne::host_name())).arg(connectivitySettings.frequency_bins().second).arg(iStorageModeActive).arg(sConnectivityMethodList.at(i)).arg(QString::number(lNumberChannels.at(k))).arg(QString::number(lNumberSamples.at(j))).arg(QString::number(lNumberTrials.at(l)));
                    QDir().mkpath(m_sCurrentDir);

                    //Write basic information to file
                    Log::warning("sConnectivityMethod {}", sConnectivityMethodList.at(i).toStdString());
                    Log::warning("sRaw {}", sRaw.toStdString());
                    Log::warning("storageModeActive {}", iStorageModeActive);
                    Log::warning("iNumberSamples {}", lNumberSamples.at(j));
                    Log::warning("iNumberChannels {}", lNumberChannels.at(k));
                    Log::warning("iNumberTrials {}", lNumberTrials.at(l));
                    Log::warning("iNumberCSDFreqBins {}", connectivitySettings.frequency_bins().second);
                    Log::warning("rows {}", matData.rows());
                    Log::warning("cols {}", matData.cols());
                    Log::warning("numberNodes {}", connectivitySettings.getNodePositions().rows());

                    // Check that iNfft >= signal length
                    int iSignalLength = lNumberSamples.at(j);
                    int iNfft = int(raw.info.sfreq / 1.0);
                    if (iNfft > iSignalLength) {
                        iNfft = iSignalLength;
                    }

                    Log::warning("iNfft {}", iNfft);

                    int iNFreqs = int(floor(iNfft / 2.0)) + 1;
                    Log::warning("iNFreqs {}", iNFreqs);

                    connectivitySettings.setConnectivityMethods({sConnectivityMethodList.at(i).toStdString()});

                    m_iCurrentIteration = 0;
                    for (int u = 0; u < iNumberRepeats; ++u) {
                        connectivitySettings.clearIntermediateData();

                        Log::warning("iteration {}", m_iCurrentIteration);

                        //Do connectivity estimation
                        compute_connectivity(connectivitySettings);

                        printf("Iteration %d: Calculating %s for %d trials, %d channels, %d samples\n", m_iCurrentIteration, sConnectivityMethodList.at(i).toLatin1().data(), connectivitySettings.size(), lNumberChannels.at(k), lNumberSamples.at(j));

                        m_iCurrentIteration++;
                    }
                }
            }
        }
    }

    return 0;
}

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

    QCommandLineParser parser;
    parser.setApplicationDescription("Connectivity Performance Example");
    parser.addHelpOption();
    QCommandLineOption rawFileOption("fileIn", "The raw <file> the data is taken from.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif");
    QCommandLineOption fullOption("full", "Run the full sweep over trials, channels and samples (several hours), logging every run next to the executable.");
    parser.addOption(rawFileOption);
    parser.addOption(fullOption);
    parser.process(a);

    return parser.isSet(fullOption) ? runFullSweep(parser.value(rawFileOption)) : runShortSweep(parser.value(rawFileOption));
}
