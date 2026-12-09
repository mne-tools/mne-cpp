//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2019-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Johannes Vorwerk <j.vorw01@gmail.com>;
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

#include <mne/base/base.h>
#include <mne/connectivity/connectivity.h>
#include <mne/core/core.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

#include <stdio.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <print>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// Global Defines
//=============================================================================================================

std::filesystem::path m_sCurrentDir;
int m_iCurrentIteration = 0;
int m_iNumberTrials;
int m_iNumberChannels;
int m_iNumberSamples;

/** The @ref mne::Log sink of this example: appends every warning to the log file of the current run. */
void writeWarningsToFile(Log::Level type, std::string_view message)
{
    if (type != Log::Level::Warning) {
        return;
    }

    const std::filesystem::path sFileName = m_sCurrentDir / std::format("{}_{}_{}.log", m_iNumberChannels, m_iNumberSamples, m_iNumberTrials);

    std::ofstream outFile(sFileName, std::ios::app);
    if (outFile) {
        outFile << message << '\n';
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
double timeMethod(ConnectivityData& settings, const Info& info, const MatrixXd& data, const std::string& method, int channels, int samples, int trials,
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
int runShortSweep(const std::string& sRaw)
{
    const std::vector<std::string> methods{"COR", "XCOR", "COH", "IMAGCOH", "PLI", "WPLI", "USPLI", "DSWPLI", "PLV"};
    const std::vector<int> channelCounts{32, 64, 128, 256};
    const std::vector<int> sampleCounts{500, 1000, 2000, 5000, 10000, 20000};
    constexpr int kFixedChannels = 64;
    constexpr int kFixedSamples = 1000;
    constexpr int kTrials = 20;
    constexpr int kRepeats = 5;

    Raw raw = read_raw_fif(sRaw).value();
    MatrixXd data;
    MatrixXd times;
    const int maxSamples = std::ranges::max(sampleCounts);
    if (!raw.read_raw_segment(data, times, raw.first_samp, raw.first_samp + maxSamples - 1) || data.rows() < std::ranges::max(channelCounts) ||
        data.cols() < maxSamples) {
        Log::critical("Cannot read {} samples of {} channels from {}", maxSamples, std::ranges::max(channelCounts), sRaw);
        return 1;
    }

    ConnectivityData settings;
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
int runFullSweep(const std::string& sRaw)
{
    Log::set_sink(writeWarningsToFile);
    m_sCurrentDir = executable_dir();

    //    printf("ThreadPool::global().thread_count(): %zu\n", ThreadPool::global().thread_count());

    //Parameters for performance test
    const StringList sConnectivityMethodList{"COR", "XCOR", "COH", "IMAGCOH", "PLI", "WPLI", "USPLI", "DSWPLI", "PLV"};
    const std::vector<int> lNumberTrials{1, 5, 10, 20, 50, 100, 200};
    const std::vector<int> lNumberChannels{32, 64, 128, 256};
    const std::vector<int> lNumberSamples{100, 200, 300, 400, 500, 600, 700, 800, 900, 1000, 2000, 3000, 4000, 5000,
                                          6000, 7000, 8000, 9000, 10000, 20000, 30000, 40000, 50000, 60000, 70000, 80000, 90000, 100000};

    int iNumberRepeats = 5;
    int iStorageModeActive = 0;


    // Create sensor level data
    std::chrono::steady_clock::time_point timer = std::chrono::steady_clock::now();

    MatrixXd matDataOrig, matData;
    MatrixXd times;
    Raw raw = read_raw_fif(sRaw).value();

    bool readSuccessful = false;

    readSuccessful = raw.read_raw_segment(matDataOrig, times, raw.first_samp, raw.first_samp + 100001);

    if (!readSuccessful) {
        Log::debug("Could not read raw segment.");
    }

    //Perform connectivity performance tests
    ConnectivityData connectivitySettings;
    connectivitySettings.setSamplingFrequency(raw.info.sfreq);
    connectivitySettings.setWindowType("hanning");
    connectivitySettings.set_frequency_bins(8, 4);
    connectivitySettings.set_keep_trial_data(iStorageModeActive != 0);

    std::map<int, std::map<int, MatrixXd>> matInputData;

    for (std::size_t j = 0; j < lNumberChannels.size(); ++j) {
        std::map<int, MatrixXd> mapChannelsSamples;

        for (std::size_t i = 0; i < lNumberSamples.size(); ++i) {
            mapChannelsSamples[lNumberSamples.at(i)] = matDataOrig.block(0, 0, lNumberChannels.at(j), lNumberSamples.at(i));
        }

        matInputData[lNumberChannels.at(j)] = mapChannelsSamples;
    }

    const std::int64_t iTime = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - timer).count();
    Log::debug("Prepare data {}", iTime);
    timer = std::chrono::steady_clock::now();

    Log::warning("matInputData[256][40000].first().rows() {}", matInputData[256][40000].rows());
    Log::warning("matInputData[256][40000].first().cols() {}", matInputData[256][40000].cols());
    Log::warning("matInputData[32][500].rows() {}", matInputData[32][500].rows());
    Log::warning("matInputData[32][500].cols() {}", matInputData[32][500].cols());
    Log::warning("matInputData[64][100000].rows() {}", matInputData[64][100000].rows());
    Log::warning("matInputData[64][100000].cols() {}", matInputData[64][100000].cols());

    for (std::size_t j = 0; j < lNumberSamples.size(); ++j) {
        for (std::size_t k = 0; k < lNumberChannels.size(); ++k) {
            connectivitySettings.clearAllData();

            matData = matInputData[lNumberChannels.at(k)][lNumberSamples.at(j)];

            RowVectorXi picks = RowVectorXi::LinSpaced(lNumberChannels.at(k), 1, lNumberChannels.at(k) + 1);
            connectivitySettings.setNodePositions(raw.info, picks);

            for (std::size_t l = 0; l < lNumberTrials.size(); ++l) {
                //Create data to work on

                while (connectivitySettings.size() < lNumberTrials.at(l)) {
                    connectivitySettings.append(matData);
                }

                for (std::size_t i = 0; i < sConnectivityMethodList.size(); ++i) {
                    m_iNumberTrials = lNumberTrials.at(l);
                    m_iNumberChannels = lNumberChannels.at(k);
                    m_iNumberSamples = lNumberSamples.at(j);

                    //Create new folder
                    m_sCurrentDir = executable_dir() / std::format("connectivity_performance_{}_{}_{}", mne::host_name(), connectivitySettings.frequency_bins().second, iStorageModeActive) /
                        sConnectivityMethodList.at(i) / std::format("{}_{}_{}", lNumberChannels.at(k), lNumberSamples.at(j), lNumberTrials.at(l));
                    std::filesystem::create_directories(m_sCurrentDir);

                    //Write basic information to file
                    Log::warning("sConnectivityMethod {}", sConnectivityMethodList.at(i));
                    Log::warning("sRaw {}", sRaw);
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

                    connectivitySettings.setConnectivityMethods({sConnectivityMethodList.at(i)});

                    m_iCurrentIteration = 0;
                    for (int u = 0; u < iNumberRepeats; ++u) {
                        connectivitySettings.clearIntermediateData();

                        Log::warning("iteration {}", m_iCurrentIteration);

                        //Do connectivity estimation
                        compute_connectivity(connectivitySettings);

                        printf("Iteration %d: Calculating %s for %d trials, %d channels, %d samples\n", m_iCurrentIteration, sConnectivityMethodList.at(i).c_str(), connectivitySettings.size(), lNumberChannels.at(k), lNumberSamples.at(j));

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
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves

    CommandLineParser parser("Connectivity Performance Example");
    parser.add_help_option();
    parser.add_option({{"fileIn"}, "The raw <file> the data is taken from.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif"});
    parser.add_option({{"full"}, "Run the full sweep over trials, channels and samples (several hours), logging every run next to the executable.", {}, {}});
    parser.process(argc, argv, "ex_connectivity_performance", MNE_CPP_VERSION);

    return parser.is_set("full") ? runFullSweep(parser.value("fileIn")) : runShortSweep(parser.value("fileIn"));
}
