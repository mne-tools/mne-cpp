//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Trace view in an SDL3 window, without Qt: the views and software renderer of mne_viz in another toolkit.
 *
 * The same TraceView, TraceBuffer and TraceFrameBuilder that drive the raw browser of MNE Browse run in an SDL3 window.
 * Every frame is executed by the software backend of the GPU frame description and shown as an SDL texture; SDL
 * mouse, wheel and key events are translated to scene input events, so wheel zoom, drag scrolling with inertia, the
 * ruler (right button) and the crosshair (c) work as in the Qt host. A synthetic 32-channel recording streams in
 * at 1 kHz and the view follows its end until the user scrolls.
 *
 * With --panel the window shows a tool panel instead (projectors, the default, or compensator) through FormView,
 * which draws and edits any SettingsForm without Qt and without a view written for the panel. The average and
 * spectrum panels show their figures, synthetic averages at their sensor positions or synthetic spectra, through
 * FigureView, which zooms, pans or scrolls and passes the pointer to any SceneFigure.
 *
 * The channels panel shows the item lists of the channel selection: its groups, their channels and the channels
 * picked by hand.
 *
 * With --browser the window shows the complete raw-data browser, TraceBrowserClient: the traces with the channel
 * labels, the time ruler, the overview bar and the scroll bars, all drawn into one GPU frame.
 *
 * Usage: ex_viz_sdl [--browser | --panel [projectors|compensator|average|spectrum|channels]] [--frames N]; with --frames the example
 * renders N frames and exits (SDL_VIDEODRIVER=dummy runs it without a display). With MNE_CPP_FIGURE_DIR set and without
 * --frames it opens no window: it draws the raw-data browser, the average and spectrum figures and the projectors panel
 * offscreen with the software renderer and saves them there. The spectra are Welch estimates of synthetic EEG with an alpha
 * rhythm at 9.8 Hz; the example prints where their peaks are.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
#include <mne/io/io.h>
#include <mne/viz/backends/sdl/viz_sdl.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <numbers>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

constexpr int kChannels = 32;
constexpr double kSfreq = 1000.0;

/** The next block of the synthetic recording: alpha-like oscillations, a slow drift and an occasional spike. */
Eigen::MatrixXd synthetic_block(int first, int samples)
{
    Eigen::MatrixXd block(kChannels, samples);
    for (int ch = 0; ch < kChannels; ++ch) {
        const double frequency = 6.0 + 0.4 * ch;
        for (int s = 0; s < samples; ++s) {
            const double t = (first + s) / kSfreq;
            double value = std::sin(2.0 * std::numbers::pi * frequency * t + ch) + 0.3 * std::sin(2.0 * std::numbers::pi * 0.3 * t);
            if ((first + s) % 2000 < 30 && ch % 4 == 0) {
                value += 2.5;
            }
            block(ch, s) = value * 20e-6;
        }
    }
    return block;
}

//=============================================================================================================
/**
 * Shows the averages of a synthetic evoked response at the positions of a 4 x 4 grid of EEG sensors through
 * FigureView: the wheel zooms, the right button pans, a double click fits and pressing a tile enlarges its name.
 *
 * @param[in] host      The window, or FigureHost for the gallery.
 * @param[in] metrics   Metrics of the fonts the host draws with.
 *
 * @return The number of frames drawn.
 */
template<typename Host>
int run_average_layout(Host& host, const TextMetrics& metrics)
{
    constexpr int kSensors = 16;
    constexpr int kSamples = 500; // -100 to 400 ms
    constexpr int kPreStimulus = 100;
    //! [average_layout_panel_usage]
    // An N100-like deflection that grows towards the back of the grid, and a later positive wave
    auto info = std::make_shared<mne::Info>();
    Eigen::MatrixXd auditory = Eigen::MatrixXd::Zero(kSensors, kSamples);
    std::vector<AverageLayoutFigure::Channel> selection;
    for (int i = 0; i < kSensors; ++i) {
        const int row = i / 4;
        const int column = i % 4;
        mne::ChannelInfo channel;
        channel.ch_name = "EEG " + std::to_string(i + 1);
        channel.kind = FIFFV_EEG_CH;
        channel.unit = FIFF_UNIT_V;
        info->chs.push_back(channel);
        info->ch_names.push_back(channel.ch_name);
        for (int s = kPreStimulus; s < kSamples; ++s) {
            const double t = (s - kPreStimulus) / kSfreq;
            const double n100 = -std::exp(-std::pow((t - 0.1) / 0.02, 2));
            const double p300 = 0.6 * std::exp(-std::pow((t - 0.3) / 0.05, 2));
            auditory(i, s) = (n100 * (1.0 + row) + p300) * 5e-6;
        }
        AverageLayoutFigure::Channel tile;
        tile.name = channel.ch_name;
        tile.number = i;
        tile.position = {0.8 * column, -0.45 * row}; // a 120 x 60 tile every 128 x 72 scene units, no space to spare
        selection.push_back(std::move(tile));
    }
    info->nchan = kSensors;

    AverageLayoutPanel panel;
    panel.set_info(info);
    panel.set_selection(std::move(selection));
    panel.set_scale_map({{FIFFV_EEG_CH, 2.5e-5f}}); // the bottom row reaches 20 uV
    panel.set_average_colors({{"auditory", Color{31, 111, 235}}});
    EvokedAverages evoked;
    evoked.averages = {{"auditory", auditory.data(), kSamples, kSensors}};
    evoked.first_sample = -kPreStimulus;
    evoked.bad.assign(kSensors, false);
    evoked.bad[5] = true;
    panel.set_evoked(std::move(evoked));

    // Any panel's figure, without a view written for it
    FigureView view(*panel.figure());
    view.set_text_metrics(&metrics);
    return host.run(view);
    //! [average_layout_panel_usage]
}

//=============================================================================================================
/**
 * Shows the spectra of eight synthetic channels with an alpha rhythm through FigureView: the wheel scrolls the rows,
 * the pointer reads out a bin and a double click freezes the spectra. The spectra are Welch estimates of 60 s of data,
 * as MNE-Python's compute_psd(method="welch") gives them.
 *
 * @param[in] host      The window, or FigureHost for the gallery.
 * @param[in] metrics   Metrics of the fonts the host draws with.
 *
 * @return The number of frames drawn.
 */
template<typename Host>
int run_spectrum(Host& host, const TextMetrics& metrics)
{
    constexpr int kSpectrumChannels = 8;
    constexpr double kSpectrumSfreq = 100.0; // EEG resampled to 100 Hz: the figure's grid falls on 10, 20, 30 and 40 Hz
    constexpr double kAlpha = 9.8;           // Hz
    constexpr int kSeconds = 60;
    // 60 s per channel: an AR(1) background, which falls as 1/f^2 above a few Hz, over white noise, and an alpha rhythm
    // at 9.8 Hz of 0.5 uV in EEG 1 to 4 uV in EEG 8
    const int samples = kSeconds * static_cast<int>(kSpectrumSfreq);
    Eigen::MatrixXd data(kSpectrumChannels, samples);
    std::mt19937 generator(42);
    const auto uniform = [&generator] {
        return 2.0 * (static_cast<double>(generator()) + 0.5) / 4294967296.0 - 1.0; // the same numbers on every platform
    };
    for (int i = 0; i < kSpectrumChannels; ++i) {
        double background = 0.0;
        for (int s = 0; s < samples; ++s) {
            background = 0.95 * background + 2e-6 * uniform();
            const double t = s / kSpectrumSfreq;
            data(i, s) = background + 1e-6 * uniform() + 0.5e-6 * (1.0 + i) * std::sin(2.0 * std::numbers::pi * kAlpha * t + i);
        }
    }

    //! [spectrum_panel_usage]
    // Welch's PSD with 5 s Hann segments overlapping by half: 0.2 Hz bins, as compute_psd(method="welch", n_fft=500)
    const mne::Spectrum psd = mne::Spectrum::welch(data, kSpectrumSfreq, 500, 0.5, mne::Spectrum::Hann);
    const Eigen::MatrixXd decibels = 10.0 * (psd.matPsd.array() / 1e-12).log10().matrix(); // dB re 1 uV^2/Hz
    auto info = std::make_shared<mne::Info>();
    info->sfreq = kSpectrumSfreq;
    for (int i = 0; i < kSpectrumChannels; ++i) {
        mne::ChannelInfo channel;
        channel.ch_name = "EEG " + std::to_string(i + 1);
        info->chs.push_back(channel);
        info->ch_names.push_back(channel.ch_name);
    }
    info->nchan = kSpectrumChannels;

    SpectrumPanel panel;
    panel.init(info, SpectrumTable::Scale::Linear);
    panel.add_data(decibels);
    panel.set_boundaries(1.0f, 45.0f);
    //! [spectrum_panel_usage]

    // The alpha peak of each channel, searched between 7 and 13 Hz (bins 35 to 65), and how far it rises above the
    // background 2 Hz to either side
    double lowest = kSpectrumSfreq;
    double highest = 0.0;
    double weakest = 1e9;
    double strongest = -1e9;
    for (int i = 0; i < kSpectrumChannels; ++i) {
        Eigen::Index peak = 0;
        const double top = decibels.row(i).segment(35, 31).maxCoeff(&peak);
        const Eigen::Index bin = 35 + peak;
        const double rise = top - 0.5 * (decibels(i, bin - 10) + decibels(i, bin + 10));
        lowest = std::min(lowest, psd.vecFreqs[bin]);
        highest = std::max(highest, psd.vecFreqs[bin]);
        weakest = std::min(weakest, rise);
        strongest = std::max(strongest, rise);
    }
    std::printf("Welch PSD of %d s at %g Hz in %.2f Hz bins: alpha peak at %.2f to %.2f Hz in EEG 1-%d (put in at %.1f Hz), "
                "%.1f to %.1f dB above the background 2 Hz away\n",
                kSeconds, kSpectrumSfreq, psd.vecFreqs[1] - psd.vecFreqs[0], lowest, highest, kSpectrumChannels, kAlpha, weakest, strongest);

    FigureView view(*panel.figure());
    view.set_text_metrics(&metrics);
    return host.run(view);
}

//=============================================================================================================
/**
 * Shows the channel selection through FormView: the layout and group files, the selection groups, the channels of
 * the chosen group and the picked channels as lists that a click, the arrow keys and Delete edit.
 *
 * @param[in] host      The window, or FigureHost for the gallery.
 * @param[in] metrics   Metrics of the fonts the host draws with.
 *
 * @return The number of frames drawn.
 */
template<typename Host>
int run_channel_selection(Host& host, const TextMetrics& metrics)
{
    //! [channel_selection_panel_usage]
    // The Vectorview layout and the mne_browse_raw groups of the installed resources
    ChannelSelectionPanel panel;
    ChannelSelectionPanel::Callbacks callbacks;
    callbacks.channels_shown = [](const std::vector<std::string>& channels) {
        std::printf("Showing %zu channels\n", channels.size());
    };
    panel.set_callbacks(std::move(callbacks));
    panel.set_mapped_channels({"MEG 0111", "MEG 0112", "MEG 0113", "MEG 0121"});
    panel.select_channels({"MEG 0112"});

    // Any panel's lists, without a view written for them
    FormView view(panel);
    view.set_text_metrics(&metrics);
    return host.run(view);
    //! [channel_selection_panel_usage]
}

//=============================================================================================================
/**
 * Shows a 60 s synthetic recording in the complete raw-data browser: channel labels (click marks a channel bad,
 * Shift+drag moves it), time ruler (right click adds or removes a reference mark), overview bar and scroll bars.
 *
 * @param[in] host      The window, or FigureHost for the gallery.
 * @param[in] metrics   Metrics of the fonts the host draws with.
 *
 * @return The number of frames drawn.
 */
template<typename Host>
int run_browser(Host& host, const TextMetrics& metrics)
{
    constexpr int kSeconds = 60;
    TraceBuffer buffer;
    std::vector<TraceBuffer::ChannelSpec> specs;
    specs.reserve(kChannels);
    for (int ch = 0; ch < kChannels; ++ch) {
        TraceBuffer::ChannelSpec spec;
        const bool eog = ch >= kChannels - 2;
        spec.name = eog ? "EOG " + std::to_string(ch - kChannels + 3) : "EEG " + std::to_string(ch + 1);
        spec.type_label = eog ? "EOG" : "EEG";
        spec.color = eog ? Color{20, 90, 170} : Color{170, 55, 10};
        spec.default_scale = 40e-6f;
        spec.bad = ch == 5;
        specs.push_back(std::move(spec));
    }
    buffer.set_channels(std::move(specs));
    buffer.set_sample_rate(static_cast<float>(kSfreq));
    buffer.set_capacity(kSeconds * static_cast<int>(kSfreq));
    buffer.set_data(synthetic_block(0, kSeconds * static_cast<int>(kSfreq)), 0);

    //! [trace_browser_client_usage]
    TraceBrowserClient browser;
    browser.set_source(&buffer);
    browser.set_text_metrics(&metrics);
    browser.set_sfreq(kSfreq);
    browser.set_window_seconds(10.0);
    browser.set_file_bounds(0, kSeconds * static_cast<int>(kSfreq) - 1);
    std::vector<TraceMarkers::Event> events;
    events.reserve(kSeconds / 2);
    for (int second = 2; second < kSeconds; second += 2) {
        const int type = 1 + (second / 2) % 3;
        events.push_back({second * static_cast<int>(kSfreq), type, type == 1 ? Color{200, 30, 30} : Color{30, 140, 60}, std::to_string(type)});
    }
    browser.set_events(std::move(events));
    browser.set_annotations({{5000, 6500, Color{0, 90, 200}, "blink"}});

    // The application owns the data and the reference marks; the browser asks for changes
    std::vector<TraceBrowserClient::ReferenceMark> marks;
    TraceBrowserClient::Callbacks callbacks;
    callbacks.channel_bad_toggled = [&](int channel, bool bad) {
        buffer.set_channel_bad(channel, bad);
        browser.data_changed();
    };
    callbacks.detrend_cycle_requested = [&] {
        buffer.set_detrend(buffer.detrend() == Detrend::None ? Detrend::Mean : buffer.detrend() == Detrend::Mean ? Detrend::Linear
                                                                                                                 : Detrend::None);
        browser.data_changed();
    };
    callbacks.ruler_menu_requested = [&](const TraceBrowserClient::RulerMenu& menu) {
        if (menu.nearest_marker >= 0) {
            marks.erase(marks.begin() + menu.nearest_marker);
        } else {
            marks.push_back({menu.sample, Color{120, 0, 160}, "M" + std::to_string(marks.size() + 1)});
        }
        browser.set_reference_markers(marks);
    };
    browser.set_callbacks(std::move(callbacks));
    return host.run(browser);
    //! [trace_browser_client_usage]
}

//=============================================================================================================
/**
 * Shows a tool panel through FormView, the toolkit-free view of any SettingsForm, without a view of its own.
 *
 * @param[in] host      The window, or FigureHost for the gallery.
 * @param[in] which     "projectors", "compensator", "average", "spectrum" or "channels".
 * @param[in] metrics   Metrics of the fonts the host draws with.
 *
 * @return The number of frames drawn.
 */
template<typename Host>
int run_panel(Host& host, const std::string& which, const TextMetrics& metrics)
{
    if (which == "average") {
        return run_average_layout(host, metrics);
    }
    if (which == "spectrum") {
        return run_spectrum(host, metrics);
    }
    if (which == "channels") {
        return run_channel_selection(host, metrics);
    }
    //! [form_view_usage]
    std::unique_ptr<Panel> panel;
    if (which == "compensator") {
        auto compensator = std::make_unique<CompensatorPanel>();
        std::vector<mne::Compensation> comps(3);
        for (int i = 0; i < 3; ++i) {
            comps[static_cast<std::size_t>(i)].kind = i + 1;
        }
        compensator->set_compensators(comps);
        compensator->set_selection_callback([](int to) {
            std::printf("Compensation grade %d\n", to);
        });
        panel = std::move(compensator);
    } else {
        auto projectors = std::make_unique<ProjectorsPanel>();
        std::vector<mne::Projection> projs(4);
        const char* descriptions[] = {"Average EEG reference", "PCA-v1 (planar)", "PCA-v2 (axial)", "ECG-planar-999--0.200-0.400-PCA-01"};
        for (std::size_t i = 0; i < projs.size(); ++i) {
            projs[i].desc = descriptions[i];
            projs[i].active = i != 2;
        }
        projectors->set_projectors(projs);
        projectors->set_selection_callback([](const std::vector<mne::Projection>& selected) {
            std::printf("Projectors:");
            for (const mne::Projection& proj : selected) {
                std::printf(" %d", proj.active ? 1 : 0);
            }
            std::printf("\n");
        });
        panel = std::move(projectors);
    }
    FormView view(*panel);
    view.set_text_metrics(&metrics);
    return host.run(view);
    //! [form_view_usage]
}

//=============================================================================================================
/**
 * Draws a client once offscreen, with the software renderer an SDLHost with Rendering::Software draws its frames with,
 * and saves the image as a figure: the host of the views for the gallery (MNE_CPP_FIGURE_DIR set), without a window.
 */
class FigureHost
{
public:
    /**
     * @param[in] width     Width in logical units.
     * @param[in] height    Height in logical units.
     * @param[in] name      Name of the figure.
     * @param[in] caption   Caption of the figure.
     */
    FigureHost(int width, int height, std::string name, std::string caption)
    : m_width(width)
    , m_height(height)
    , m_name(std::move(name))
    , m_caption(std::move(caption))
    {
    }

    /**
     * Draws @p client at twice the logical resolution and saves it.
     *
     * @param[in] client   The view, with its text metrics set.
     *
     * @return 1 for the frame drawn, 0 if the figure was not written.
     */
    int run(RenderSurfaceClient& client)
    {
        constexpr double kRatio = 2.0;
        RenderSurfaceSize size;
        size.width = m_width;
        size.height = m_height;
        size.pixel_width = static_cast<int>(m_width * kRatio);
        size.pixel_height = static_cast<int>(m_height * kRatio);
        size.device_pixel_ratio = kRatio;
        client.resize(size);
        GPUFrameTarget target;
        target.pixel_width = size.pixel_width;
        target.pixel_height = size.pixel_height;
        target.device_pixel_ratio = kRatio;
        SoftwareRenderer renderer;
        renderer.set_fonts(FontLibrary::shared());
        // The frame first: a client knows its resources once it built a frame
        const GPUFrame frame = client.frame(target);
        const Image image = renderer.render(frame, client.resources());
        return FigureWriter::save(image, m_name, m_caption).empty() ? 0 : 1;
    }

private:
    int m_width;
    int m_height;
    std::string m_name;
    std::string m_caption;
};

//=============================================================================================================
/**
 * For the gallery: draws the raw-data browser and the panels of the window offscreen and saves them as figures.
 *
 * @return 0 when every figure was written.
 */
int save_figures()
{
    const FontTextMetrics metrics(FontLibrary::shared());
    FigureHost browser(1200, 720, "raw_browser",
                       "TraceBrowserClient, the raw-data browser of the SDL window: 0 to 10 s (time ruler in seconds) of EEG 1 to "
                       "EEG 12 of a synthetic 32-channel recording at 1 kHz, sinusoids of 6 Hz (EEG 1) to 10.4 Hz (EEG 12) with spikes "
                       "every 2 s on EEG 1, 5 and 9, drawn at the default scale of 40 uV without an amplitude axis; EEG 6 marked bad, "
                       "the events 2, 3, 1 and 2 at 2, 4, 6 and 8 s, a blink annotation from 5 to 6.5 s and, at the bottom, the "
                       "overview bar of all 60 s.");
    FigureHost average(1000, 560, "average_layout",
                       "AverageLayoutFigure through FigureView: a synthetic auditory response at 16 EEG sensors in a 4 x 4 grid (EEG 1-4 "
                       "the top row, EEG 13-16 the bottom row). Each tile spans -100 to 400 ms; the red vertical line marks the stimulus "
                       "(0 ms), the red horizontal line 0 uV, and the top and bottom edges of a tile are +25 and -25 uV (the figure draws "
                       "no tick labels). A negative N100-like deflection at 100 ms grows from 5 uV in the top row to 20 uV in the bottom "
                       "row, followed by a positive wave of 3 uV at 300 ms; EEG 6 is bad and drawn faded.");
    FigureHost spectrum(800, 1140, "spectrum",
                        "SpectrumFigure through FigureView: Welch power spectral density (5 s Hann segments, 50 % overlap, 0.2 Hz bins) "
                        "of 60 s of eight synthetic EEG channels sampled at 100 Hz, 1 to 45 Hz with grid lines at 10, 20, 30 and 40 Hz. "
                        "Each row is in dB re 1 uV^2/Hz, scaled to its own range (the figure draws no power axis): a background falling "
                        "with frequency and the alpha peak at 9.8 Hz, one bin left of the 10 Hz line, about 8 dB above the background "
                        "2 Hz away in EEG 1, growing to about 25 dB in EEG 8.");
    FigureHost projectors(420, 360, "projectors_panel",
                          "ProjectorsPanel through FormView, the toolkit-free view of any SettingsForm: the check boxes of four SSP "
                          "projectors (average EEG reference, PCA-v1 planar, PCA-v2 axial and an ECG projector), all on except "
                          "PCA-v2 (axial), and Enable all.");
    const int written = run_browser(browser, metrics) + run_panel(average, "average", metrics) + run_panel(spectrum, "spectrum", metrics) +
        run_panel(projectors, "projectors", metrics);
    std::printf("Saved %d figures of the SDL3 example's views, drawn offscreen by the software renderer of mne_viz\n", written);
    return written == 4 ? 0 : 1;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    sdl::SDLHost::Options options;
    options.title = "MNE-CPP trace view (SDL3, no Qt)";
    std::string panel;
    bool browser = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--browser") == 0) {
            browser = true;
            options.title = "MNE-CPP raw-data browser (SDL3, no Qt)";
        } else if (std::strcmp(argv[i], "--panel") == 0) {
            const bool named = i + 1 < argc && std::strncmp(argv[i + 1], "--", 2) != 0;
            panel = named ? argv[++i] : "projectors";
            options.title = "MNE-CPP " + panel + " panel (SDL3, no Qt)";
            options.width = 420;
            options.height = 360;
        } else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            const std::string_view value(argv[i + 1]);
            if (std::from_chars(value.data(), value.data() + value.size(), options.frame_limit).ec != std::errc()) {
                std::fprintf(stderr, "--frames expects a number, got %s\n", argv[i + 1]);
                return 1;
            }
        }
    }

    // The gallery (MNE_CPP_FIGURE_DIR set) gets the views as figures instead of a window, unless --frames asks for one
    if (FigureWriter::enabled() && options.frame_limit < 0) {
        return save_figures();
    }

    //! [sdl_host_usage]
    sdl::SDLHost host(options);
    if (!host.is_open()) {
        std::fprintf(stderr, "Cannot open the window: %s\n", host.error().c_str());
        return 1;
    }
    // The layouts measure the text with the fonts the host draws it with
    const FontTextMetrics metrics(options.fonts);
    //! [sdl_host_usage]

    if (browser) {
        const int frames = run_browser(host, metrics);
        std::printf("Rendered %d frames of the raw-data browser with the SDL3 backend of mne_viz\n", frames);
        return 0;
    }
    if (!panel.empty()) {
        const int frames = run_panel(host, panel, metrics);
        std::printf("Rendered %d frames of the %s panel with the SDL3 backend of mne_viz\n", frames, panel.c_str());
        return 0;
    }

    // The channels and the first seconds of the recording
    TraceBuffer buffer;
    std::vector<TraceBuffer::ChannelSpec> specs;
    for (int ch = 0; ch < kChannels; ++ch) {
        TraceBuffer::ChannelSpec spec;
        spec.name = "EEG " + std::to_string(ch + 1);
        spec.type_label = "EEG";
        spec.color = Color{170, 55, 10};
        spec.default_scale = 40e-6f;
        spec.bad = ch == 5;
        specs.push_back(std::move(spec));
    }
    buffer.set_channels(std::move(specs));
    buffer.set_sample_rate(static_cast<float>(kSfreq));
    buffer.set_capacity(60 * static_cast<int>(kSfreq));
    int recorded = 4 * static_cast<int>(kSfreq);
    buffer.set_data(synthetic_block(0, recorded), 0);

    //! [trace_view_client_usage]
    TraceViewClient client;
    client.style().background = Color{250, 250, 250};
    TraceView& view = client.view();
    view.set_sfreq(kSfreq);
    view.set_first_file_sample(0);
    view.set_visible_channel_count(16);
    view.set_samples_per_pixel(5.0);
    view.set_scalebars_visible(true);
    client.set_source(&buffer);
    client.set_text_metrics(&metrics);
    //! [trace_view_client_usage]

    // The view follows the end of the recording until the user scrolls
    bool followEnd = true;
    bool following = false; // the scroll below is the example's, not the user's
    TraceView::Effects effects;
    effects.scroll_changed = [&](double /*sample*/) {
        followEnd = followEnd && following;
    };
    client.set_effects(std::move(effects));

    host.set_key_handler([&](const KeyEvent& key) {
        if (key.is_character(U'c')) {
            view.set_crosshair_enabled(!view.crosshair_enabled());
            return true;
        }
        if (key.key == Key::End) {
            followEnd = true;
            return true;
        }
        return false;
    });

    const int frames = host.run(client, [&](std::int64_t now) {
        // 1 kHz streaming: append what arrived since the last frame
        const int target = static_cast<int>(4 * kSfreq + static_cast<double>(now));
        if (target > recorded) {
            const int samples = std::min(target - recorded, 200);
            buffer.append_data(synthetic_block(recorded, samples));
            recorded += samples;
            client.data_changed();
        }
        if (followEnd) {
            const double visible = view.view_width() * view.samples_per_pixel();
            following = true;
            view.set_scroll_sample(std::max(0.0, recorded - visible));
            following = false;
        }
    });

    std::printf("Rendered %d frames with the SDL3 backend of mne_viz (SDL %s)\n", frames, sdl::SDLHost::sdl_version().c_str());
    return 0;
}
