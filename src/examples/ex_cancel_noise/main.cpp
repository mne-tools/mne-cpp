//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2016
 * @brief    Build the CTF software gradient compensator that converts an evoked data set between compensation grades.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <math.h>
#include <mne/base/log.h>
#include <mne/io/io.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/mne/mne.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtCore/QCoreApplication>
#include <QCommandLineParser>
#include <QFile>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iostream>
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
    const viz::Affine2D shift{1.0, 0.0, 0.0, 1.0, x, y};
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
 * Compensates a CTF recording, which carries compensation data, from its stored grade to grade 3 with
 * EvokedSet::compensate_to(), prints how much the MEG signal shrinks and writes the MEG channels at both
 * grades side by side, on the same scale, as a figure.
 *
 * @param[in] path   CTF recording stored at grade 0.
 */
void cancel_ctf_noise(const std::string& path)
{
    const Raw raw = read_raw_fif(path).value();
    MatrixXd data;
    MatrixXd times;
    if (raw.info.nchan == 0 || !raw.read_raw_segment(data, times) || data.cols() < 2) {
        Log::warning("Cannot read the CTF recording {}", path);
        return;
    }

    // The recording as one response of an evoked data set, compensated as the evoked file above
    Evoked response;
    response.info = raw.info;
    response.comment = "CTF recording";
    response.nave = 1;
    response.first = 0;
    response.last = static_cast<int>(data.cols()) - 1;
    response.times = times.row(0).cast<float>();
    response.data = data;
    EvokedSet ctf;
    ctf.info = raw.info;
    ctf.evoked.push_back(response);
    const int grade = ctf.info.get_current_comp();
    if (!ctf.compensate_to(3)) {
        return;
    }
    const MatrixXd& compensated = ctf.evoked.front().data;

    std::vector<Index> meg;
    meg.reserve(raw.info.chs.size());
    for (std::size_t c = 0; c < raw.info.chs.size(); ++c) {
        if (raw.info.chs[c].kind == FIFFV_MEG_CH) {
            meg.push_back(static_cast<Index>(c));
        }
    }
    if (meg.empty()) {
        return;
    }
    double before = 0.0;
    double after = 0.0;
    for (const Index c : meg) {
        before += data.row(c).squaredNorm();
        after += compensated.row(c).squaredNorm();
    }
    const auto values = static_cast<double>(meg.size() * static_cast<std::size_t>(data.cols()));
    before = 1e15 * std::sqrt(before / values); // T -> fT
    after = 1e15 * std::sqrt(after / values);
    printf("CTF recording: compensation grade %d -> 3 lowers the RMS of the %d MEG channels from %.0f fT to %.0f fT.\n", grade, static_cast<int>(meg.size()), before, after);

    // One line per MEG channel at both grades; an invisible line spans the range of both, so they share a scale
    std::vector<double> t(static_cast<std::size_t>(data.cols()));
    for (std::size_t i = 0; i < t.size(); ++i) {
        t[i] = 1000.0 * times(0, static_cast<Index>(i));
    }
    double low = 0.0;
    double high = 0.0;
    for (const Index c : meg) {
        low = std::min({low, data.row(c).minCoeff(), compensated.row(c).minCoeff()});
        high = std::max({high, data.row(c).maxCoeff(), compensated.row(c).maxCoeff()});
    }
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    constexpr double kWidth = 480.0;
    constexpr double kHeight = 460.0;
    viz::DisplayList figure{2.0 * kWidth, kHeight, viz::Color::white(), {}};
    const std::array<std::pair<const MatrixXd*, std::string>, 2> panels{{{&data, std::format("grade {} (as recorded)", grade)}, {&compensated, "grade 3 (third-order gradient)"}}};
    for (std::size_t p = 0; p < panels.size(); ++p) {
        viz::LineChart chart;
        for (const Index c : meg) {
            std::vector<double> y(t.size());
            for (std::size_t i = 0; i < y.size(); ++i) {
                y[i] = 1e15 * (*panels[p].first)(c, static_cast<Index>(i));
            }
            chart.add_series(t, y);
        }
        chart.add_series({t.front(), t.back()}, {1e15 * low, 1e15 * high}, {}, viz::Color::white(), viz::LineStyle::None);
        chart.set_title(panels[p].second);
        chart.set_x_label("time (ms)");
        chart.set_y_label("fT");
        place(figure, chart.render(kWidth, kHeight, metrics, font), static_cast<double>(p) * kWidth, 0.0);
    }
    viz::FigureWriter::save(figure, "ctf_compensation",
                            std::format("The {} MEG channels of a CTF recording at compensation grade {} and after EvokedSet::compensate_to(3), "
                                        "on the same scale: subtracting the weighted reference channels removes the field common to all "
                                        "sensors, the RMS falls from {:.0f} fT to {:.0f} fT.",
                                        meg.size(), grade, before, after));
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
    QCoreApplication app(argc, argv);

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("Cancel Noise Example");
    parser.addHelpOption();

    QCommandLineOption evokedFileOption("ave", "Path to the evoked/average <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif");
    QCommandLineOption destCompsOption("destComps", "<Destination> of the compensator which is to be calculated.", "destination", "2");
    QCommandLineOption ctfOption("ctf", "CTF recording stored at compensation grade 0 <file>, compensated to grade 3.", "file", QString(MNE_CTF_FILE));

    parser.addOption(evokedFileOption);
    parser.addOption(destCompsOption);
    parser.addOption(ctfOption);

    parser.process(app);

    //generate EvokedSet
    EvokedSet p_EvokedSet = read_evokeds(parser.value(evokedFileOption).toStdU16String()).value();

    //cancelNoise example
    qint32 comp_now = p_EvokedSet.info.get_current_comp();
    qint32 dest_comp = parser.value(destCompsOption).toInt();

    if (comp_now != dest_comp)
        p_EvokedSet.compensate_to(dest_comp);

    //example for compensator generation
    Compensation comp;
    if (dest_comp > 0) {
        Log::debug("This part needs to be debugged");
        p_EvokedSet.info.make_compensator(comp_now, dest_comp, comp); //ToDo: make_compensator needs to be debugged
        printf("Appropriate forward operator compensator created.\n");
    } else
        printf("No forward operator compensator needed.\n");

    //Do the projection
    //this was already performed with the Evoked instantiation

    // The sample data carry no compensation data; a CTF recording does
    cancel_ctf_noise(parser.value(ctfOption).toStdString());

    return 0;
}

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================
