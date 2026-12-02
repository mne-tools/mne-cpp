//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2019-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     11, 2019
 * @brief     Band-pass filter the MEG channels of a raw FIFF recording with a cosine FIR filter and write the result.
 *
 * With MNE_CPP_FIGURE_DIR set, a segment of the input and of the written file and the magnitude response of the
 * filter are written there as figures.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <math.h>
#include <mne/io/io.h>
#include <mne/dsp/filter/filter_kernel.h>
#include <mne/base/log.h>
#include <mne/dsp/filter/overlap_add_filter.h>

#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/filter_response_plot.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/ticks.h>
#include <mne/viz/views/trace_buffer.h>
#include <mne/viz/views/trace_geometry.h>
#include <mne/viz/views/trace_markers.h>
#include <mne/viz/views/trace_view.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtCore/QCoreApplication>
#include <QFile>
#include <QCommandLineParser>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <complex>
#include <filesystem>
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
/** Draws @p panel into @p figure with its top-left corner at (@p x, @p y). */
void place(viz::DisplayList& figure, const viz::DisplayList& panel, double x, double y)
{
    const viz::Affine2D shift = viz::Affine2D::translation(x, y);
    figure.commands.reserve(figure.commands.size() + panel.commands.size());
    for (viz::Command command : panel.commands) {
        command.transform = command.transform * shift;
        for (viz::Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        figure.commands.push_back(std::move(command));
    }
}

//=============================================================================================================
/**
 * Raw traces as the raw browser draws them (bad channels red, annotations as spans, events as lines), without the
 * per-second bands, with the channel names on the left, a title above and the time in seconds below.
 */
viz::DisplayList trace_panel(const std::string& title, const MatrixXd& data, double sfreq, const std::vector<viz::TraceBuffer::ChannelSpec>& channels,
                             const std::vector<viz::TraceView::Annotation>& spans, const viz::TraceMarkers& markers, double width,
                             double height, const viz::TextMetrics& metrics, const viz::Font& font)
{
    const double line = metrics.height(font);
    double nameWidth = 0.0;
    for (const viz::TraceBuffer::ChannelSpec& channel : channels) {
        nameWidth = std::max(nameWidth, metrics.advance(font, channel.name) + 16.0);
    }
    const double top = 2 * line + 8;
    const double traceWidth = std::floor(width - nameWidth - 16);
    const double traceHeight = std::floor(height - top - 2 * line - 18);

    viz::TraceBuffer buffer;
    buffer.set_channels(channels);
    buffer.set_sample_rate(static_cast<float>(sfreq));
    buffer.set_detrend(viz::Detrend::Mean);
    buffer.set_data(data, 0);
    viz::TraceView view;
    view.set_source(&buffer);
    view.set_view_size(static_cast<int>(traceWidth), static_cast<int>(traceHeight));
    view.set_sfreq(sfreq);
    view.set_first_file_sample(0);
    view.set_last_file_sample(static_cast<int>(data.cols()) - 1);
    view.set_samples_per_pixel(static_cast<double>(data.cols()) / traceWidth);
    view.set_scroll_sample(0.0);
    view.set_visible_channel_count(static_cast<int>(channels.size()));
    view.set_annotations(spans);
    viz::TraceStyle style;
    style.background = viz::Color::white();
    style.show_clipping = false;
    style.grid = false;
    viz::Canvas traces(traceWidth, traceHeight, viz::Color::white());
    viz::draw_trace_figure(traces, metrics, font, view, buffer, markers, style);

    viz::Canvas canvas(width, height, viz::Color::white());
    canvas.set_antialiasing(true);
    viz::Font titleFont = font;
    titleFont.pixel_size *= 1.25;
    titleFont.bold = true;
    canvas.set_font(titleFont);
    canvas.set_pen(viz::Color{51, 51, 51});
    canvas.draw_text(viz::Rect{0, 4, width, top - 4}, viz::Align::Center, title);
    canvas.set_font(font);
    const double lane = traceHeight / static_cast<double>(channels.size());
    for (std::size_t row = 0; row < channels.size(); ++row) {
        canvas.set_pen(channels[row].bad ? viz::Color{200, 0, 0} : viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{0, top + (static_cast<double>(row) + 0.5) * lane - line, nameWidth - 8, 2 * line},
                         viz::Align::Right | viz::Align::VCenter, channels[row].name);
    }
    canvas.set_pen(viz::Color{51, 51, 51});
    const double seconds = static_cast<double>(data.cols()) / sfreq;
    for (const double t : viz::nice_ticks(0.0, seconds, 10)) {
        if (t < 0.0 || t > seconds) {
            continue;
        }
        const double x = nameWidth + t / seconds * traceWidth;
        canvas.draw_line({x, top + traceHeight}, {x, top + traceHeight + 4});
        canvas.draw_text(viz::Rect{x - 50, top + traceHeight + 6, 100, line}, viz::Align::HCenter | viz::Align::Top, viz::tick_label(t));
    }
    canvas.draw_text(viz::Rect{nameWidth, height - line - 4, traceWidth, line}, viz::Align::Center, "time (s)");
    viz::DisplayList figure = canvas.take();
    place(figure, traces.take(), nameWidth, top);
    viz::Canvas frame(width, height);
    frame.set_pen(viz::Pen{{136, 136, 136}, 1});
    frame.draw_rect(viz::Rect{nameWidth, top, traceWidth, traceHeight});
    place(figure, frame.take(), 0.0, 0.0);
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
    QCommandLineOption outputOption("fileOut", "The output file <out>.", "out", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_filt_raw.fif");

    parser.addOption(inputOption);
    parser.addOption(outputOption);

    parser.process(a);

    // Init data loading and writing

    std::shared_ptr<Raw> pRaw = std::make_shared<Raw>(read_raw_fif(parser.value(inputOption).toStdString()).value());

    // Only filter MEG and EEG channels
    RowVectorXi picks = pRaw->info.pick_types(true, false, false);

    // Filtering
    printf("Filtering...");
    if (mne::filterFile(parser.value(outputOption).toStdU16String(),
                        pRaw,
                        FilterKernel::filter_type_index("BPF"),
                        10,
                        10,
                        0.1,
                        pRaw->info.sfreq,
                        1024,
                        mne::FilterKernel::design_method_index("Cosine"),
                        picks)) {
        printf("[done]\n");
    } else {
        printf("[failed]\n");
    }

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    const double sfreq = pRaw->info.sfreq;

    // Three seconds of the first six MEG channels, read from the input and from the written file
    const Raw filtered = read_raw_fif(parser.value(outputOption).toStdString()).value();
    const RowVectorXi shown = picks.head(std::min<Index>(6, picks.size()));
    const int offset = static_cast<int>(std::lround(20.0 * sfreq));
    const int length = static_cast<int>(std::lround(3.0 * sfreq));
    MatrixXd before;
    MatrixXd after;
    MatrixXd times;
    if (filtered.info.nchan > 0 && pRaw->read_raw_segment(before, times, pRaw->first_samp + offset, pRaw->first_samp + offset + length - 1, shown) &&
        filtered.read_raw_segment(after, times, filtered.first_samp + offset, filtered.first_samp + offset + length - 1, shown)) {
        std::vector<viz::TraceBuffer::ChannelSpec> channels;
        channels.reserve(static_cast<std::size_t>(shown.size()));
        for (Index row = 0; row < shown.size(); ++row) {
            const RowVectorXd centred = before.row(row).array() - before.row(row).mean();
            const double deviation = std::sqrt(centred.squaredNorm() / static_cast<double>(centred.size()));
            channels.push_back({.name = pRaw->info.ch_names[shown(row)], .type_label = {}, .color = viz::Color{20, 90, 180}, .scale_keys = {}, .default_scale = static_cast<float>(4.0 * deviation)});
        }
        viz::DisplayList traces = trace_panel("Input", before, sfreq, channels, {}, viz::TraceMarkers{}, 1000, 360, metrics, font);
        place(traces, trace_panel("Band-pass 5-15 Hz, read back from the written file", after, sfreq, channels, {}, viz::TraceMarkers{}, 1000, 360, metrics, font), 0.0, 360.0);
        traces.height = 720;
        viz::FigureWriter::save(traces, "filtered_raw",
                                std::format("Three seconds of six MEG channels of {} before (top) and after (bottom) the 5-15 Hz band-pass, each channel on the "
                                            "same scale in both: only the activity between 5 and 15 Hz remains.",
                                            std::filesystem::path(parser.value(inputOption).toStdString()).filename().string()));
    }

    // The magnitude response of the same kernel up to 50 Hz
    const double nyquist = sfreq / 2.0;
    const FilterKernel kernel("filter_kernel", FilterKernel::filter_type_index("BPF"), 1024, 10 / nyquist, 10 / nyquist, 0.1 / nyquist, sfreq,
                              FilterKernel::design_method_index("Cosine"));
    const RowVectorXd& taps = kernel.coefficients();
    std::vector<double> magnitude(501);
    for (std::size_t bin = 0; bin < magnitude.size(); ++bin) {
        const double omega = 2.0 * std::numbers::pi * 0.1 * static_cast<double>(bin) / sfreq;
        std::complex<double> response = 0.0;
        for (Index k = 0; k < taps.size(); ++k) {
            response += taps(k) * std::polar(1.0, -omega * static_cast<double>(k));
        }
        magnitude[bin] = std::abs(response);
    }
    viz::FilterResponsePlot responsePlot;
    responsePlot.set_title("Cosine FIR band-pass, 1024 taps");
    responsePlot.set_response(magnitude, 50.0);
    responsePlot.set_cutoffs({kernel.highpass_freq(), kernel.lowpass_freq()});
    viz::FigureWriter::save(responsePlot.render(900, 460, metrics, font), "filter_response",
                            std::format("Magnitude response of the 1024-tap cosine FIR band-pass the example applies, computed from its coefficients: the "
                                        "pass band from {:g} to {:g} Hz lies between the red lines.",
                                        kernel.highpass_freq(), kernel.lowpass_freq()));

    return 0;
}
