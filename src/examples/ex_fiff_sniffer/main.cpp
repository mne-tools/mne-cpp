//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2010-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @brief    Read a FIFF file from a memory buffer with a chosen byte order and summarise its contents
 *
 * With MNE_CPP_FIGURE_DIR set, the first raw data buffers decoded in both byte orders are written as a figure.
 */


//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fiff/fiff.h>
#include <mne/mne/mne.h>
#include <mne/fiff/fiff_io.h>
#include <mne/fiff/fiff_stream.h>
#include <mne/core/digitizer_data.h>
////////////////////////
#include <mne/connectivity/network/network.h>
#include <mne/core/channel_info.h>
#include <mne/mne/mne_msh_display_surface_set.h>
#include <mne/mne/mne_surface_or_volume.h>
#include <mne/base/endian.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/views/trace_buffer.h>
#include <mne/viz/views/trace_geometry.h>
#include <mne/viz/views/trace_markers.h>
#include <mne/viz/views/trace_view.h>
#include <mne/fiff/fiff_dig_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
//////////////////////
#include <QCommandLineParser>
#include <QFile>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <memory>
#include <iostream>
#include <optional>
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

//=============================================================================================================
/**
 * Writes the first raw data buffers of @p stream, up to 3 s, decoded in the byte order of the stream and in the
 * other byte order, as a figure.
 *
 * @param[in] stream   The opened stream.
 * @param[in] info     Its measurement info.
 */
void write_byte_order_figure(FiffStream& stream, const FiffInfo& info)
{
    const std::vector<std::shared_ptr<FiffDirNode>> blocks = stream.dirtree()->dir_tree_find(FIFFB_RAW_DATA);
    if (blocks.empty() || info.nchan <= 0 || info.sfreq <= 0.0) {
        return;
    }
    const std::array<const char*, 10> names{"MEG 0113", "MEG 0112", "MEG 0111", "MEG 1332", "MEG 1333", "MEG 1331", "EEG 001", "EEG 002", "EOG 061", "STI 014"};
    std::vector<viz::TraceBuffer::ChannelSpec> channels;
    std::vector<std::size_t> rows;
    channels.reserve(names.size());
    rows.reserve(names.size());
    for (const char* name : names) {
        const auto found = std::ranges::find(info.ch_names, name);
        if (found != info.ch_names.end()) {
            rows.push_back(static_cast<std::size_t>(found - info.ch_names.begin()));
            channels.push_back(trace_channel(info.chs[rows.back()], std::ranges::contains(info.bads, name)));
        }
    }
    if (rows.empty()) {
        return;
    }

    // Every value is read in the byte order of the stream; swapping its bytes gives what the other order reads
    const auto maxSamples = static_cast<std::size_t>(3.0 * info.sfreq);
    const auto nchan = static_cast<std::size_t>(info.nchan);
    std::vector<std::vector<double>> asStream(rows.size());
    std::vector<std::vector<double>> asOther(rows.size());
    for (std::size_t c = 0; c < rows.size(); ++c) {
        asStream[c].reserve(maxSamples);
        asOther[c].reserve(maxSamples);
    }
    int firstSample = 0;
    bool integers = true;
    for (const FiffDirEntry& entry : blocks.front()->dir) {
        if (asStream.front().size() >= maxSamples) {
            break;
        }
        if (entry.kind == FIFF_FIRST_SAMPLE) {
            if (const std::optional<FiffTag> tag = stream.read_tag(entry.pos); tag && tag->to_int()) {
                firstSample = *tag->to_int();
            }
            continue;
        }
        if (entry.kind != FIFF_DATA_BUFFER) {
            continue;
        }
        const std::optional<FiffTag> tag = stream.read_tag(entry.pos);
        if (!tag || (tag->type != FIFFT_DAU_PACK16 && tag->type != FIFFT_SHORT && tag->type != FIFFT_INT && tag->type != FIFFT_FLOAT)) {
            return;
        }
        const std::size_t bytes = tag->type == FIFFT_INT || tag->type == FIFFT_FLOAT ? 4 : 2;
        // Each buffer is read through the accessor of its type; DAU_PACK16 holds 16-bit integers as SHORT does
        const std::int16_t* shorts = tag->type == FIFFT_SHORT ? tag->to_short() : tag->type == FIFFT_DAU_PACK16 ? tag->to_dau_pack16()
                                                                                                                : nullptr;
        const std::int32_t* ints = tag->type == FIFFT_INT ? tag->to_int() : nullptr;
        const float* floats = tag->type == FIFFT_FLOAT ? tag->to_float() : nullptr;
        if (!shorts && !ints && !floats) {
            return;
        }
        integers = tag->type != FIFFT_FLOAT;
        const std::size_t samples = tag->size() / bytes / nchan;
        for (std::size_t s = 0; s < samples && asStream.front().size() < maxSamples; ++s) {
            for (std::size_t c = 0; c < rows.size(); ++c) {
                const std::size_t i = s * nchan + rows[c];
                double value = 0.0;
                double other = 0.0;
                if (bytes == 2) {
                    const std::int16_t v = shorts[i];
                    value = v;
                    other = mne::byte_swap(v);
                } else if (tag->type == FIFFT_INT) {
                    const std::int32_t v = ints[i];
                    value = v;
                    other = mne::byte_swap(v);
                } else {
                    const float v = floats[i];
                    value = v;
                    other = std::isfinite(mne::byte_swap(v)) ? mne::byte_swap(v) : 0.0f;
                }
                const ChannelInfo& ch = info.chs[rows[c]];
                asStream[c].push_back(value * ch.cal * ch.range);
                asOther[c].push_back(other * ch.cal * ch.range);
            }
        }
    }

    if (asStream.front().empty()) {
        return;
    }
    MatrixXd stored(static_cast<Index>(rows.size()), static_cast<Index>(asStream.front().size()));
    MatrixXd swapped(stored.rows(), stored.cols());
    for (std::size_t c = 0; c < rows.size(); ++c) {
        stored.row(static_cast<Index>(c)) = Map<const RowVectorXd>(asStream[c].data(), stored.cols());
        swapped.row(static_cast<Index>(c)) = Map<const RowVectorXd>(asOther[c].data(), stored.cols());
    }
    const std::string order = stream.is_little_endian() ? "little-endian" : "big-endian";
    const std::string otherOrder = stream.is_little_endian() ? "big-endian" : "little-endian";
    viz::DisplayList figure = viz::Canvas(980, 520, viz::Color::white()).take();
    place(figure, raw_panel("Decoded " + order + " (the stream's order)", channels, stored, firstSample, firstSample, info.sfreq, 490, 520), 0, 0);
    place(figure, raw_panel("Decoded " + otherOrder, channels, swapped, firstSample, firstSample, info.sfreq, 490, 520), 490, 0);
    viz::FigureWriter::save(figure, "byte_orders",
                            std::format("The first {:.1f} s of {} channels decoded from the memory buffer {} (left), the byte order the stream was "
                                        "opened with, and {} (right): with the bytes of every sample swapped, {}.",
                                        static_cast<double>(stored.cols()) / info.sfreq, rows.size(), order, otherOrder,
                                        integers ? "integer samples that fit into one byte are only rescaled and the others turn into noise" : "the samples turn into noise"));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    QCoreApplication a(argc, argv);

    QCommandLineParser parser;
    parser.setApplicationDescription("Fiff Sniffer Example");
    parser.addHelpOption();

    QCommandLineOption inputOption({"file", "f"}, "The input file <in>.", "in", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif");
    QCommandLineOption endianOption({"endian", "e", "en"}, "The file's endianness. 'little' or 'big'", "endian", "big");
    QCommandLineOption padEndOption("pad", "Adds -1 to end of stream to account for unfinished file (use for neuromag2ft)");

    parser.addOption(inputOption);
    parser.addOption(endianOption);
    parser.addOption(padEndOption);

    parser.process(a);

    bool littleEndian = false;
    if (parser.value(endianOption) == "little") {
        littleEndian = true;
    }

    QFile t_fileRaw(parser.value(inputOption));

    std::cout << "\n------------ Fiff Sniffer ------------\n";
    std::cout << "Input file : " << t_fileRaw.fileName().toStdString() << "\n";

    if (!t_fileRaw.exists()) {
        std::cout << "File cannot be found.\n";
        std::cout << "\nBye!\n";

    } else { //file found
        if (!t_fileRaw.open(QIODevice::ReadOnly)) {
            std::cout << "Input file can't be opened.\n";
            return 1;
        }
        const QByteArray contents = t_fileRaw.readAll();
        t_fileRaw.close();

        const auto* begin = reinterpret_cast<const std::byte*>(contents.constData());
        std::vector<std::byte> bytes(begin, begin + contents.size());
        if (parser.isSet(padEndOption)) {
            bytes.insert(bytes.end(), 4 * sizeof(std::int32_t), std::byte{0xFF});
        }

        mne::FiffStream stream(std::make_unique<mne::MemoryByteStream>(std::move(bytes)));
        stream.set_little_endian(littleEndian);

        if (stream.open()) {
            mne::FiffInfo FifInfo;
            std::shared_ptr<mne::FiffDirNode> DirNode;

            if (stream.read_meas_info(stream.dirtree(), FifInfo, DirNode)) {
                mne::FiffIO p_fiffIO(parser.value(inputOption).toStdU16String());

                std::cout << "Num. raw dat sets: " << p_fiffIO.raw.size() << "\n";
                std::cout << "Num. evoked sets: " << p_fiffIO.evoked.size() << "\n";

                int count = 0;
                for (auto& data : p_fiffIO.raw) {
                    std::cout << "--- \n";
                    std::cout << "Raw Set " << count << "\n";
                    std::cout << "Sample frequency: " << data->info.sfreq << "\n";
                    std::cout << "LineFreq: " << data->info.linefreq << " | Highpass: " << data->info.highpass << " | Lowpass: " << data->info.lowpass << "\n";
                    std::cout << "First sample: " << data->first_samp << " | Last sample: " << data->last_samp << "\n";
                    std::cout << "Number of samples: " << data->last_samp - data->first_samp << " | Time: " << (data->last_samp - data->first_samp) / data->info.sfreq << " sec. \n";
                    std::cout << "Number of digitizer points: " << data->info.dig.size() << "\n";
                    for (auto& point : data->info.dig) {
                        if (point.kind == FIFFV_POINT_HPI) {
                            std::cout << "HPI Point " << point.ident << " - " << point.r[0] << ", " << point.r[1] << ", " << point.r[2] << "\n";
                        }
                    }
                }
                count = 0;
                for (auto& data : p_fiffIO.evoked) {
                    std::cout << "--- \n";
                    std::cout << "Evoked Set " << count << "\n";
                    std::cout << "Sample frequency: " << data->info.sfreq << "\n";
                    std::cout << "LineFreq: " << data->info.linefreq << " | Highpass: " << data->info.highpass << " | Lowpass: " << data->info.lowpass << "\n";
                    std::cout << "Num. averaged epochs: " << data->nave << "\n";
                }
                std::cout << "--- \n";
                std::cout << "--------------------------------------\n";
            }
            if (auto read = stream.read_digitizer_data(stream.dirtree())) {
                const DigitizerData& digData = *read;
                std::cout << "Digitizer data found.\n";
                std::cout << "Number of digitizer points: " << digData.points.size() << "\n";
                for (auto& point : digData.points) {
                    if (point.kind == FIFFV_POINT_HPI) {
                        std::cout << "HPI Point " << point.ident << " - " << point.r[0] << ", " << point.r[1] << ", " << point.r[2] << "\n";
                    }
                }
            }

            //! [fiff_sniffer_figure]
            if (viz::FigureWriter::enabled()) {
                write_byte_order_figure(stream, FifInfo);
            }
            //! [fiff_sniffer_figure]
        }
    }

    return 0;
}
