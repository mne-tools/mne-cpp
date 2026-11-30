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
 * @brief    Copy a raw FIFF recording buffer by buffer into a new file with FiffStream.
 *
 * With MNE_CPP_FIGURE_DIR set, a segment of the source and of the copy is written as a figure.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <math.h>
#include <mne/fiff/fiff.h>
#include <mne/base/log.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/views/trace_buffer.h>
#include <mne/viz/views/trace_geometry.h>
#include <mne/viz/views/trace_markers.h>
#include <mne/viz/views/trace_view.h>
#include <mne/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtCore/QCoreApplication>
#include <QFile>
#include <QCommandLineParser>
#include <QFileInfo>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iostream>
#include <string>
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
 * Draws @p part with its top left corner at (@p x, @p y) of @p figure, clipped to its size.
 *
 * @param[in, out] figure   The figure.
 * @param[in] part          The part, e.g. a panel.
 * @param[in] x             Left edge in the figure.
 * @param[in] y             Top edge in the figure.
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
 * @param[in] ch    A channel.
 * @param[in] bad   Whether it is marked bad.
 *
 * @return The channel as a lane of the raw traces, coloured by its type.
 */
viz::TraceBuffer::ChannelSpec trace_channel(const ChannelInfo& ch, bool bad)
{
    viz::TraceBuffer::ChannelSpec spec;
    spec.name = ch.ch_name;
    spec.bad = bad;
    switch (ch.kind) {
        case FIFFV_MEG_CH:
            spec.color = ch.unit == FIFF_UNIT_T_M ? viz::Color{20, 90, 180} : viz::Color{0, 130, 70};
            break;
        case FIFFV_EEG_CH:
            spec.color = viz::Color{40, 40, 40};
            break;
        case FIFFV_STIM_CH:
            spec.color = viz::Color{180, 100, 0};
            break;
        default:
            spec.color = viz::Color{130, 0, 130};
            break;
    }
    return spec;
}

//=============================================================================================================
/**
 * Draws raw traces as the raw browser shows them: one lane per channel with its name on the left, each channel
 * scaled so that its largest deviation from its mean reaches 80 % of the clipping level, and the time in seconds
 * from the first sample of the file below.
 *
 * @param[in] title             Title above the traces.
 * @param[in] channels          The channels, one per row of @p data.
 * @param[in] data              The samples.
 * @param[in] firstSample       Sample number of the first column of @p data.
 * @param[in] fileFirstSample   First sample of the file, where the time axis starts.
 * @param[in] sfreq             Sampling frequency in Hz.
 * @param[in] width             Width of the panel.
 * @param[in] height            Height of the panel.
 *
 * @return The panel.
 */
viz::DisplayList raw_panel(const std::string& title, std::vector<viz::TraceBuffer::ChannelSpec> channels, const Eigen::MatrixXd& data,
                           int firstSample, int fileFirstSample, double sfreq, double width, double height)
{
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    constexpr double kTitle = 28.0;
    constexpr double kNames = 80.0;
    constexpr double kAxis = 24.0;
    constexpr double kRight = 10.0;
    const int traceWidth = static_cast<int>(width - kNames - kRight);
    const int traceHeight = static_cast<int>(height - kTitle - kAxis);
    const int lanes = static_cast<int>(channels.size());

    for (std::size_t i = 0; i < channels.size(); ++i) {
        const Eigen::ArrayXd row = data.row(static_cast<Eigen::Index>(i)).transpose().array();
        channels[i].default_scale = static_cast<float>(1.25 * std::max((row - row.mean()).abs().maxCoeff(), 1e-30));
    }
    viz::TraceBuffer buffer;
    buffer.set_channels(channels);
    buffer.set_sample_rate(static_cast<float>(sfreq));
    buffer.set_detrend(viz::Detrend::Mean);
    buffer.set_data(data, firstSample);

    viz::TraceView view;
    view.set_source(&buffer);
    view.set_view_size(traceWidth, traceHeight);
    view.set_sfreq(sfreq);
    view.set_first_file_sample(fileFirstSample);
    view.set_last_file_sample(firstSample + static_cast<int>(data.cols()) - 1);
    view.set_samples_per_pixel(static_cast<double>(data.cols()) / traceWidth);
    view.set_scroll_sample(firstSample);
    view.set_visible_channel_count(lanes);
    view.set_first_visible_channel(0);
    viz::TraceStyle style;
    style.background = viz::Color::white();
    viz::Canvas traces(traceWidth, traceHeight, style.background);
    viz::draw_trace_figure(traces, metrics, font, view, buffer, viz::TraceMarkers{}, style);

    viz::Canvas panel(width, height, viz::Color::white());
    panel.set_pen(viz::Color::black());
    panel.set_font(viz::Font{"", 0.0, 14.0, true});
    panel.draw_text(viz::Rect{kNames, 0.0, width - kNames, kTitle}, viz::Align::Left | viz::Align::VCenter, title);
    panel.set_font(font);
    const double laneHeight = static_cast<double>(traceHeight) / lanes;
    for (int i = 0; i < lanes; ++i) {
        const viz::TraceBuffer::ChannelSpec& channel = channels[static_cast<std::size_t>(i)];
        panel.set_pen(channel.bad ? viz::Color{200, 40, 40} : viz::Color::black());
        panel.draw_text(viz::Rect{0.0, kTitle + i * laneHeight, kNames - 8.0, laneHeight}, viz::Align::Right | viz::Align::VCenter, channel.name);
    }

    // Time labels at the ticks of the trace grid: the first round interval at least 80 pixels wide
    const double pixelsPerSecond = traceWidth * sfreq / static_cast<double>(data.cols());
    double interval = 60.0;
    for (const double candidate : {0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 30.0, 60.0}) {
        if (candidate * pixelsPerSecond >= 80.0) {
            interval = candidate;
            break;
        }
    }
    const double start = (firstSample - fileFirstSample) / sfreq;
    const double end = start + static_cast<double>(data.cols()) / sfreq;
    panel.set_pen(viz::Color::black());
    for (long long tick = std::llround(std::ceil(start / interval)); static_cast<double>(tick) * interval < end; ++tick) {
        const double t = static_cast<double>(tick) * interval;
        const double x = kNames + (t - start) * pixelsPerSecond;
        if (x + 40.0 > width) {
            break;
        }
        panel.draw_text(viz::Rect{x - 40.0, kTitle + traceHeight + 2.0, 80.0, kAxis - 4.0}, viz::Align::HCenter | viz::Align::Top,
                        std::format("{:.{}f} s", t, interval < 1.0 ? 1 : 0));
    }
    panel.set_pen(viz::Pen{{150, 150, 160}, 1.0});
    panel.draw_rect(viz::Rect{kNames - 0.5, kTitle - 0.5, traceWidth + 1.0, traceHeight + 1.0});

    viz::DisplayList figure = panel.take();
    place(figure, traces.take(), kNames, kTitle);
    return figure;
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
    parser.setApplicationDescription("Read Write Raw Example");
    parser.addHelpOption();

    QCommandLineOption inputOption("fileIn", "The input file <in>.", "in", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif");
    QCommandLineOption outputOption("fileOut", "The output file <out>.", "out", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/test_output.fif");

    parser.addOption(inputOption);
    parser.addOption(outputOption);

    parser.process(a);

    // Init data loading and writing
    QFile t_fileOut(parser.value(outputOption));

    Raw raw = read_raw_fif(parser.value(inputOption).toStdString()).value();

    // Set up pick list: MEG + STI 014 - bad channels
    bool want_meg = true;
    bool want_eeg = true;
    bool want_stim = true;
    StringList include{"STI 014"};

    RowVectorXi picks = raw.info.pick_types(want_meg, want_eeg, want_stim, include, raw.info.bads);
    if (picks.cols() == 0) {
        include = {"STI 101", "STI 201", "STI 301"};
        picks = raw.info.pick_types(want_meg, want_eeg, want_stim, include, raw.info.bads);
        if (picks.cols() == 0) {
            printf("channel list may need modification\n");
            return -1;
        }
    }

    RowVectorXd cals;
    auto outfid = FiffStream::start_writing_raw(parser.value(outputOption).toStdString(), raw.info, cals /*, picks*/);
    if (!outfid) {
        printf("Cannot write %s\n", t_fileOut.fileName().toUtf8().constData());
        return -1;
    }

    // Set up the reading parameters
    fiff_int_t from = raw.first_samp;
    fiff_int_t to = raw.last_samp;
    //fiff_int_t to = raw.first_samp + raw.info.sfreq * 6;
    float quantum_sec = 10.0f; //read and write in 10 sec junks
    fiff_int_t quantum = ceil(quantum_sec * raw.info.sfreq);

    // To read the whole file at once set quantum = to - from + 1;
    // Read and write the data
    bool first_buffer = true;

    fiff_int_t first, last;
    MatrixXd data;
    MatrixXd times;

    for (first = from; first < to; first += quantum) {
        last = first + quantum - 1;
        if (last > to) {
            last = to;
        }

        if (!raw.read_raw_segment(data, times, first, last /*,picks*/)) {
            printf("error during read_raw_segment\n");
            return -1;
        }

        // You can add your own miracle here
        printf("Writing...");
        if (first_buffer) {
            if (first > 0) {
                outfid->write_int(FIFF_FIRST_SAMPLE, &first);
            }
            first_buffer = false;
        }

        outfid->write_raw_buffer(data, cals);
        printf("[done]\n");
    }

    outfid->finish_writing_raw();

    printf("Finished\n");

    //! [read_write_raw_figure]
    // Five seconds of a few channels, read from the source and from the copy
    if (viz::FigureWriter::enabled()) {
        Raw copy = read_raw_fif(parser.value(outputOption).toStdString()).value();
        const fiff_int_t segmentFirst = std::min(raw.first_samp + static_cast<fiff_int_t>(std::lround(30.0 * raw.info.sfreq)), raw.last_samp);
        const fiff_int_t segmentLast = std::min(segmentFirst + static_cast<fiff_int_t>(std::lround(5.0 * raw.info.sfreq)), raw.last_samp);
        MatrixXd source;
        MatrixXd copied;
        if (raw.read_raw_segment(source, times, segmentFirst, segmentLast) && copy.read_raw_segment(copied, times, segmentFirst, segmentLast)) {
            const std::array<const char*, 10> names{"MEG 0113", "MEG 0112", "MEG 0111", "MEG 1332", "MEG 1333", "MEG 1331", "EEG 001", "EEG 002", "EOG 061", "STI 014"};
            std::vector<viz::TraceBuffer::ChannelSpec> channels;
            std::vector<Index> rows;
            channels.reserve(names.size());
            rows.reserve(names.size());
            for (const char* name : names) {
                const auto found = std::ranges::find(raw.info.ch_names, name);
                if (found != raw.info.ch_names.end()) {
                    const auto row = static_cast<std::size_t>(found - raw.info.ch_names.begin());
                    rows.push_back(static_cast<Index>(row));
                    channels.push_back(trace_channel(raw.info.chs[row], std::ranges::contains(raw.info.bads, name)));
                }
            }
            const MatrixXd sourceRows = source(rows, Eigen::placeholders::all);
            const MatrixXd copiedRows = copied(rows, Eigen::placeholders::all);
            const double difference = (sourceRows - copiedRows).cwiseAbs().maxCoeff() / std::max(sourceRows.cwiseAbs().maxCoeff(), 1e-30);
            viz::DisplayList figure = viz::Canvas(980, 520, viz::Color::white()).take();
            place(figure, raw_panel("Source: " + QFileInfo(parser.value(inputOption)).fileName().toStdString(), channels, sourceRows, segmentFirst, raw.first_samp, raw.info.sfreq, 490, 520), 0, 0);
            place(figure, raw_panel("Copy: " + QFileInfo(parser.value(outputOption)).fileName().toStdString(), channels, copiedRows, segmentFirst, copy.first_samp, copy.info.sfreq, 490, 520), 490, 0);
            viz::FigureWriter::save(figure, "source_and_copy",
                                    std::format("The same 5 s of {} channels in the source (left) and in the copy written buffer by buffer (right): {}.",
                                                channels.size(), difference == 0.0 ? std::string("the samples are identical") : std::format("they differ by at most {:.1e} of the largest value, the precision of the float samples of the copy", difference)));
        }
    }
    //! [read_write_raw_figure]

    return 0;
}
