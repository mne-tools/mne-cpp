//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2012
 * @brief     List the evoked data sets (conditions) stored in a FIFF file.
 *
 * With MNE_CPP_FIGURE_DIR set, a butterfly plot of every condition found is written as a figure.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <math.h>
#include <mne/fiff/fiff.h>
#include <mne/fiff/fiff_evoked_io.h>
#include <mne/mne/mne.h>
#include <mne/base/log.h>
#include <mne/viz/figures/butterfly_plot.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtCore/QCoreApplication>
#include <QCommandLineParser>
#include <QFile>
#include <QFileInfo>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iostream>
#include <map>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

/** Channel types of the butterfly plots, with their colours. */
enum class ChannelType
{
    Grad,
    Mag,
    Eeg,
    Other
};

ChannelType channel_type(const ChannelInfo& ch)
{
    if (ch.kind == FIFFV_MEG_CH) {
        return ch.unit == FIFF_UNIT_T_M ? ChannelType::Grad : ChannelType::Mag;
    }
    return ch.kind == FIFFV_EEG_CH ? ChannelType::Eeg : ChannelType::Other;
}

Color type_color(ChannelType type)
{
    switch (type) {
        case ChannelType::Grad:
            return {20, 90, 180};
        case ChannelType::Mag:
            return {0, 140, 70};
        default:
            return {40, 40, 40};
    }
}

//=============================================================================================================
/**
 * Draws @p part with its top left corner at (@p x, @p y) of @p figure, clipped to its size.
 *
 * @param[in, out] figure   The figure.
 * @param[in] part          The part, e.g. a plot.
 * @param[in] x             Left edge in the figure.
 * @param[in] y             Top edge in the figure.
 */
void place(DisplayList& figure, const DisplayList& part, double x, double y)
{
    const Affine2D shift{1.0, 0.0, 0.0, 1.0, x, y};
    const Clip bounds{Rect{0.0, 0.0, part.width, part.height}, shift};
    figure.commands.reserve(figure.commands.size() + part.commands.size());
    for (Command command : part.commands) {
        command.transform = command.transform * shift;
        for (Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        command.clips.push_back(bounds);
        figure.commands.push_back(std::move(command));
    }
}

//=============================================================================================================
/**
 * Writes the butterfly plots of all conditions of @p set: the good MEG and EEG channels on top of each other,
 * each channel type scaled to its largest value over all conditions.
 *
 * @param[in] set    The evoked data sets.
 * @param[in] file   Name of the file they were read from.
 */
void write_butterfly_figure(const EvokedSet& set, const std::string& file)
{
    const Info& info = set.info;
    // Every channel relative to its mean before the stimulus, as mne.viz.plot_evoked shows it with baseline=(None, 0)
    std::vector<Eigen::MatrixXd> corrected;
    corrected.reserve(set.evoked.size());
    std::map<ChannelType, double> peaks;
    for (const Evoked& evoked : set.evoked) {
        const Eigen::Index preStim = std::clamp<Eigen::Index>(-evoked.first, 1, evoked.data.cols());
        corrected.emplace_back(evoked.data.colwise() - evoked.data.leftCols(preStim).rowwise().mean());
        for (int ch = 0; ch < info.nchan && ch < evoked.data.rows(); ++ch) {
            const ChannelType type = channel_type(info.chs[static_cast<std::size_t>(ch)]);
            if (type != ChannelType::Other && !std::ranges::contains(info.bads, info.ch_names[static_cast<std::size_t>(ch)])) {
                peaks[type] = std::max(peaks[type], corrected.back().row(ch).cwiseAbs().maxCoeff());
            }
        }
    }

    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    const Font titleFont{"", 0.0, 14.0, true};
    constexpr double kPanelWidth = 940.0;
    constexpr double kPlotHeight = 170.0;
    constexpr double kTitleHeight = 26.0;
    constexpr double kMargin = 10.0;
    constexpr double kLegendHeight = 28.0;
    const auto rows = static_cast<double>(set.evoked.size());
    Canvas canvas(kPanelWidth + 2 * kMargin, kLegendHeight + rows * (kTitleHeight + kPlotHeight + kMargin), Color::white());

    // Legend: one colour per channel type
    const std::array<std::pair<ChannelType, const char*>, 3> legend{{{ChannelType::Grad, "gradiometers"}, {ChannelType::Mag, "magnetometers"}, {ChannelType::Eeg, "EEG"}}};
    double legendX = kMargin;
    for (const auto& [type, label] : legend) {
        canvas.set_pen(Pen{type_color(type), 2.0});
        canvas.draw_line({legendX, 16.0}, {legendX + 24.0, 16.0});
        canvas.set_pen(Color::black());
        canvas.set_font(font);
        canvas.draw_text(Rect{legendX + 30.0, 4.0, 160.0, 24.0}, Align::Left | Align::VCenter, label);
        legendX += 40.0 + metrics.advance(font, label);
    }

    DisplayList figure = canvas.take();
    for (std::size_t i = 0; i < set.evoked.size(); ++i) {
        const Evoked& evoked = set.evoked[i];
        ButterflyPlot plot;
        plot.set_timing(static_cast<int>(evoked.data.cols()), -evoked.first, static_cast<float>(info.sfreq));
        plot.set_baseline(evoked.times(0), 0.0f);
        std::vector<ButterflyPlot::Channel> channels;
        channels.reserve(static_cast<std::size_t>(info.nchan));
        for (int ch = 0; ch < info.nchan && ch < evoked.data.rows(); ++ch) {
            const ChannelType type = channel_type(info.chs[static_cast<std::size_t>(ch)]);
            if (type == ChannelType::Other || std::ranges::contains(info.bads, info.ch_names[static_cast<std::size_t>(ch)])) {
                continue;
            }
            const Eigen::RowVectorXd row = corrected[i].row(ch);
            channels.push_back({{{std::vector<double>(row.data(), row.data() + row.size()), type_color(type)}}, peaks[type], false});
        }
        plot.set_channels(std::move(channels));

        const double left = kMargin;
        const double top = kLegendHeight + static_cast<double>(i) * (kTitleHeight + kPlotHeight + kMargin);
        Canvas title(kPanelWidth, kTitleHeight);
        title.set_font(titleFont);
        title.set_pen(Color::black());
        title.draw_text(Rect{0.0, 0.0, kPanelWidth, kTitleHeight}, Align::Left | Align::VCenter,
                        std::format("{} ({}, {} averages)", evoked.comment, evoked.aspectKindToString(), evoked.nave));
        place(figure, title.take(), left, top);
        place(figure, plot.render(kPanelWidth, kPlotHeight, font), left, top + kTitleHeight);
    }
    FigureWriter::save(figure, "butterfly",
                       std::format("Butterfly plots of the {} conditions found in {}: every good channel over time relative to its mean before "
                                   "the stimulus (red line), each channel type scaled to its peak over all conditions.",
                                   set.evoked.size(), file));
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

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("Find Evoked Example");
    parser.addHelpOption();
    QCommandLineOption evokedFileOption("ave", "Path to the evoked/average <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif");

    parser.addOption(evokedFileOption);

    parser.process(a);

    //generate EvokedSet
    EvokedSet p_EvokedSet = read_evokeds(parser.value(evokedFileOption).toStdU16String()).value();

    //run find_evoked function
    p_EvokedSet.find_evoked(p_EvokedSet);

    if (!p_EvokedSet.evoked.empty()) {
        write_butterfly_figure(p_EvokedSet, QFileInfo(parser.value(evokedFileOption)).fileName().toStdString());
    }

    return 0;
}

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================
