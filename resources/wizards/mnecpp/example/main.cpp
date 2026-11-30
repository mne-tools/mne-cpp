//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) %{Year} MNE-CPP Authors
 *
 * @file     %{CppFileName}
 * @author   %{author} <%{eMail}>
 * @since    %{Since}
 * @date     %{Month} %{Year}
 * @brief    %{exDescription}.
 *
 * Reads the first seconds of the EEG channels of a raw FIFF file and computes their global field power, the
 * standard deviation across channels at each sample. With MNE_CPP_FIGURE_DIR set, the global field power over
 * time is saved there as a figure.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/command_line.h>
#include <mne/base/string_utils.h>
#include <mne/fiff/fiff.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <print>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// MAIN
//=============================================================================================================

/**
 * Reads a raw segment, computes the global field power of its EEG channels and saves it as a figure.
 *
 * Usage: %{ProjectName} [--fileIn <fif>] [--seconds <s>]
 *
 * @param[in] argc   Number of arguments.
 * @param[in] argv   Arguments; argv[0] is the program.
 *
 * @return EXIT_SUCCESS, or EXIT_FAILURE when the data cannot be read.
 */
int main(int argc, char* argv[])
{
    // The default input is in the test data next to the binary, so the example runs without options
    const std::filesystem::path testData = std::filesystem::path(argv[0]).parent_path() / "../resources/data/mne-cpp-test-data";
    CommandLineParser parser("%{exDescription}.");
    parser.add_help_option();
    parser.add_option({{"fileIn"}, "The raw FIFF file.", "fif", (testData / "MEG/sample/sample_audvis_trunc_raw.fif").string()});
    parser.add_option({{"seconds"}, "Length of the segment in seconds.", "s", "5"});
    parser.process(argc, argv, "%{ProjectName}", "");

    const std::filesystem::path input = path_from_utf8(parser.value("fileIn"));
    const Expected<Raw> read = read_raw_fif(input);
    if (!read || read->empty()) {
        std::println(stderr, "Could not read {}", input.string());
        return EXIT_FAILURE;
    }
    const Raw& raw = *read;

    // The good EEG channels of the first seconds
    const RowVectorXi picks = raw.info.pick_types(false, true, false, {}, raw.info.bads);
    const double seconds = to_double(parser.value("seconds")).value_or(5.0);
    const int samples = std::max(2, static_cast<int>(std::lround(seconds * raw.info.sfreq)));
    MatrixXd data;
    MatrixXd times;
    if (picks.size() < 2 || !raw.read_raw_segment(data, times, raw.first_samp, std::min(raw.last_samp, raw.first_samp + samples - 1), picks)) {
        std::println(stderr, "Could not read two or more EEG channels from {}", input.string());
        return EXIT_FAILURE;
    }
    std::println("Read {} EEG channels, {} samples at {:g} Hz", data.rows(), data.cols(), raw.info.sfreq);

    // Global field power in uV: the offset of each channel removed, then the standard deviation across channels
    data.colwise() -= data.rowwise().mean();
    const RowVectorXd mean = data.colwise().mean();
    const RowVectorXd gfp = 1e6 * ((data.rowwise() - mean).array().square().colwise().mean().sqrt()).matrix();
    Index peak = 0;
    gfp.maxCoeff(&peak);
    std::vector<double> time(static_cast<std::size_t>(gfp.size()));
    std::vector<double> value(time.size());
    for (Index i = 0; i < gfp.size(); ++i) {
        time[static_cast<std::size_t>(i)] = times(0, i) - times(0, 0);
        value[static_cast<std::size_t>(i)] = gfp(i);
    }
    std::println("Peak global field power {:.3g} uV at {:.3f} s", gfp(peak), time[static_cast<std::size_t>(peak)]);

    // Every example writes at least one figure with a caption that says what it shows (G11)
    viz::LineChart chart;
    chart.set_title(std::format("Global field power of {} EEG channels", data.rows()));
    chart.set_x_label("time (s)");
    chart.set_y_label("GFP (\u00b5V)");
    chart.add_series(time, value, "GFP");
    chart.add_series({time[static_cast<std::size_t>(peak)], time[static_cast<std::size_t>(peak)]}, {0.0, gfp(peak)}, "peak", viz::Color{200, 0, 0},
                     viz::LineStyle::Dash);
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    viz::FigureWriter::save(chart.render(900, 450, metrics, viz::Font{"", 0.0, 13.0}), "global_field_power",
                            std::format("Global field power of the {} EEG channels of {} over the first {:.1f} s; the peak of {:.3g} \u00b5V "
                                        "is at {:.3f} s.",
                                        data.rows(), input.filename().string(), time.back(), gfp(peak), time[static_cast<std::size_t>(peak)]));
    return EXIT_SUCCESS;
}
