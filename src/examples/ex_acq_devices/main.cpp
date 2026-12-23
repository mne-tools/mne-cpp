//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Pick an acquisition device or its simulator, watch it, record it to FIFF and play the recording back.
 *
 * The device list holds every registered URI scheme. A device that needs hardware offers its simulator, which
 * serves the device's own wire format, so the whole acquisition path runs without an amplifier. The settings
 * form is generated from the parameters the scheme declares (DeviceSchemeInfo) and builds the source URI.
 *
 * Start shows the source in a sweep display; Record also writes it to a FIFF file with FIFFRecorder. Stopping a
 * recording adds it to the recordings, and Play replays the selected one through fiff:// in real time.
 *
 * Run it without arguments; --source <uri> --record <s> [--screenshot <prefix>] records a source for s seconds,
 * plays the recording back as long and saves both views, for unattended runs. --modalities prints the streams of
 * simulated fNIRS (optode positions, short channels), functional ultrasound and MRI (blochsim://); --brainflow sends synthetic://
 * in BrainFlow's streaming format with BrainFlowStreamer and checks what streaming_board:// receives. With MNE_CPP_FIGURE_DIR set and no
 * --source it opens no window: it records 4 s of synthetic://, reads the FIFF file back and saves its traces there.
 * The window is drawn by mne_viz, a panel next to the trace browser; --backend qt (default) or sdl chooses its host.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

#include <mne/acq/acq.h>
#include <mne/acq/devices/brainflow/brainflow_streamer.h>
#include <mne/acq/fiff/acq_fiff.h>
#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>
#include <mne/math/math.h>
#include <mne/network/network.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace std::chrono_literals;

//=============================================================================================================
// STATIC HELPERS
//=============================================================================================================

namespace
{

constexpr double kWindowSeconds = 10.0;
constexpr const char* kSimulationPrefix = "Simulation:"; // parameters that only the simulator reads

enum class Mode
{
    Idle,
    Live,
    Recording,
    Playback
};

/** The settings, transport and recordings of the window, without a toolkit: a viz::Panel shown by a PanelView. */
class DevicePanel : public Panel
{
public:
    explicit DevicePanel(const std::vector<DeviceSchemeInfo>& schemes)
    : Panel("ExAcqDevices", "Device")
    {
        set_width(400);
        SettingsForm& f = form();
        f.add_info("status", "Status", "IDLE");
        StringList names;
        names.reserve(schemes.size());
        for (const DeviceSchemeInfo& scheme : schemes) {
            names.push_back(scheme.scheme);
        }
        auto devices = std::make_shared<ItemList>();
        devices->set_items(std::move(names));
        devices->set_visible_rows(8);
        add_list("devices", {}, devices, kDeviceGroup);
        f.add_info("about", {}, {}, kDeviceGroup);
        f.add_flag("hasSimulator");
        SettingField simulate;
        simulate.key = "simulate";
        simulate.kind = SettingField::Kind::Bool;
        simulate.label = "Use the simulator (no hardware needed)";
        simulate.default_value = false;
        simulate.group = kDeviceGroup;
        simulate.visible_if = "hasSimulator";
        simulate.persistent = false;
        f.add(simulate);
        add_text_field("target", "Target", "address, board or file, as the device describes", kDeviceGroup);
        f.add_info("uri", "Source URI", {}, kDeviceGroup);

        f.add_action("start", "▶  Start", "2  Acquire");
        f.add_action("record", "●  Record", "2  Acquire");
        f.add_action("stop", "■  Stop", "2  Acquire");

        auto recordings = std::make_shared<ItemList>();
        recordings->set_visible_rows(6);
        add_list("recordings", {}, recordings, kRecordingsGroup);
        f.add_action("play", "▶  Play selected recording", kRecordingsGroup);
        SettingField open;
        open.key = "open";
        open.kind = SettingField::Kind::Path;
        open.label = "Open FIFF file…";
        open.default_value = std::string();
        open.file_filter = "FIFF (*.fif)";
        open.group = kRecordingsGroup;
        open.persistent = false;
        f.add(open);
        f.add_action("reveal", "Show folder", kRecordingsGroup);
    }

    /** Adds a text field that is not stored with the settings. */
    void add_text_field(const std::string& key, const std::string& label, const std::string& tooltip, const std::string& group)
    {
        SettingField field;
        field.key = key;
        field.kind = SettingField::Kind::Text;
        field.label = label;
        field.tooltip = tooltip;
        field.default_value = std::string();
        field.group = group;
        field.persistent = false;
        form().add(field);
    }

    static constexpr const char* kDeviceGroup = "1  Device";
    static constexpr const char* kRecordingsGroup = "3  Recordings";
    static constexpr const char* kSettingsGroup = "4  Settings of the device";
};

/** The window: device and settings, transport and recordings next to the sweep display, in either backend. */
class DeviceWindow
{
public:
    explicit DeviceWindow(std::filesystem::path folder)
    : m_folder(std::move(folder))
    , m_schemes(DeviceRegistry::instance().schemes())
    , m_panel(std::make_shared<DevicePanel>(m_schemes))
    , m_panelView(m_panel)
    {
        //! [raw_trace_buffer_usage]
        // The channels of the measurement info, as the trace browser shows them; it redraws on every change
        m_browser.set_source(&m_buffer);
        m_browser.set_overview_visible(false);
        TraceBrowserClient::Callbacks callbacks;
        callbacks.channel_bad_toggled = [this](int channel, bool bad) {
            m_buffer.mark_bad(channel, bad);
        };
        m_browser.set_callbacks(std::move(callbacks));
        m_buffer.add_listener([this](TraceBuffer::Change /*change*/) {
            m_browser.data_changed();
        });
        //! [raw_trace_buffer_usage]
        add_tiles(m_workspace, {{"Device", &m_panelView}, {"Display", &m_browser}});

        form().add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
            changed(key, value);
        });
        devices().add_listener([this](ItemList::Change /*change*/) {
            selectDevice(devices().current());
        });
        recordings().add_listener([this](ItemList::Change /*change*/) {
            setMode(m_mode);
        });

        std::vector<std::filesystem::path> existing;
        for (const auto& entry : std::filesystem::directory_iterator(m_folder)) {
            if (entry.path().string().ends_with("_raw.fif")) {
                existing.push_back(entry.path());
            }
        }
        std::sort(existing.begin(), existing.end());
        for (const auto& path : existing) {
            addRecording(path, {});
        }
        devices().set_selected({0});
        setMode(Mode::Idle);
    }

    ~DeviceWindow()
    {
        stop_source();
    }

    DeviceWindow(const DeviceWindow&) = delete;
    DeviceWindow& operator=(const DeviceWindow&) = delete;

    /** @return The window's content: the panel and the display side by side. */
    RenderSurfaceClient& client()
    {
        return m_workspace;
    }

    /** Shows @p uri in the settings: its device, simulation, target and parameters. @return false if no device has its scheme. */
    bool apply_uri(const std::string& uri)
    {
        auto parsed = DeviceURI::parse(uri);
        if (!parsed) {
            return fail(parsed.error().text());
        }
        const auto it = std::find_if(m_schemes.begin(), m_schemes.end(), [&](const DeviceSchemeInfo& s) { return s.scheme == parsed->scheme; });
        if (it == m_schemes.end()) {
            return fail("no device for " + parsed->scheme + "://");
        }
        devices().set_selected({static_cast<int>(it - m_schemes.begin())});
        fill(*parsed);
        return true;
    }

    /** Starts the device of the settings, recording it to a new FIFF file when @p recording. */
    bool start(bool recording)
    {
        std::string label = m_schemes[static_cast<std::size_t>(devices().current())].scheme;
        if (simulating()) {
            label += " (simulated)";
        }
        return run(form().get<std::string>("uri"), recording ? Mode::Recording : Mode::Live, label);
    }

    /** Replays the recording at @p path in real time. */
    bool play(const std::filesystem::path& path)
    {
        return run(DeviceURI{"fiff", utf8_from_path(path), {}}.toString(), Mode::Playback, utf8_from_path(path.filename()));
    }

    /** Stops the source; a recording is finished and becomes the selected recording. */
    void stop_source()
    {
        m_reader.reset();
        if (m_device) {
            m_device->close();
            m_device.reset();
        }
        if (m_recorder) {
            static_cast<void>(m_recorder->stop());
            const FIFFRecorderStats stats = m_recorder->stats();
            m_recorder.reset();
            addRecording(m_path, std::format("{} samples · {} events", stats.samples, stats.events));
        }
        setMode(Mode::Idle);
    }

    /** @return Samples shown since the last source was opened. */
    [[nodiscard]] std::uint64_t shown() const noexcept
    {
        return m_next;
    }

    /** @return The selected recording, empty if there is none. */
    [[nodiscard]] std::filesystem::path selectedRecording()
    {
        const int row = recordings().current();
        return row < 0 ? std::filesystem::path() : m_recordingPaths[static_cast<std::size_t>(row)];
    }

    /** Moves the samples that arrived into the sweep, which the newest overwrite from left to right. */
    void poll()
    {
        if (!m_reader) {
            return;
        }
        bool added = false;
        bool ended = false;
        for (;;) {
            auto view = m_reader->acquire(0, 0ms);
            if (!view) {
                ended = view.error() == StreamErrorCode::EndOfStream || view.error() == StreamErrorCode::DeviceStopped;
                break;
            }
            if (view->sampleCount() == 0) {
                static_cast<void>(m_reader->release(*view));
                break;
            }
            m_block.resize(m_channels, static_cast<Eigen::Index>(view->sampleCount()));
            const auto destination = StridedMatrixRef<double>::columnMajor(m_block.data(), static_cast<std::size_t>(m_channels), view->sampleCount());
            const StreamError decoded = decode(*view, destination);
            for (const auto* part : {&view->events().first, &view->events().second}) {
                m_events.insert(m_events.end(), part->begin(), part->end());
                m_eventCount += part->size();
            }
            const std::uint64_t first = view->firstSample();
            if (m_reader->release(*view).ok() && decoded.ok()) {
                for (Eigen::Index i = 0; i < m_block.cols(); ++i) {
                    m_sweep.col(static_cast<Eigen::Index>((first + static_cast<std::uint64_t>(i)) % static_cast<std::uint64_t>(m_width))) = m_block.col(i);
                }
                m_next = first + static_cast<std::uint64_t>(m_block.cols());
                added = true;
            }
        }
        if (added) {
            const auto width = static_cast<std::uint64_t>(m_width);
            std::erase_if(m_events, [&](const StreamEvent& e) { return e.sample + width < m_next; }); // overwritten
            std::vector<TraceMarkers::Event> markers;
            markers.reserve(m_events.size() + 1);
            for (const StreamEvent& e : m_events) {
                markers.push_back({static_cast<int>(e.sample % width), e.code, Color::black(), std::to_string(e.code)});
            }
            markers.push_back({static_cast<int>(m_next % width), 0, Color{0, 110, 230}, "now"});
            std::sort(markers.begin(), markers.end(), [](const auto& a, const auto& b) { return a.sample < b.sample; });
            m_buffer.set_data(m_sweep, 0);
            m_browser.set_events(std::move(markers));
            updateHeader();
        }
        if (ended) {
            stop_source();
            form().set_value("status", m_label + " ended");
        }
    }

    /** Writes the window as it is drawn at @p width x @p height to the PNG @p path, with the software renderer. */
    bool screenshot(const std::filesystem::path& path, int width, int height)
    {
        const FontTextMetrics metrics(FontLibrary::shared());
        m_workspace.set_text_metrics(&metrics);
        RenderSurfaceSize size;
        size.width = width;
        size.height = height;
        size.pixel_width = width;
        size.pixel_height = height;
        m_workspace.resize(size);
        GPUFrameTarget target;
        target.pixel_width = width;
        target.pixel_height = height;
        SoftwareRenderer renderer;
        renderer.set_fonts(FontLibrary::shared());
        const Image image = renderer.render(m_workspace.frame(target), m_workspace.resources());
        mne::RasterImage rgb(image.width, image.height);
        for (int y = 0; y < image.height; ++y) {
            for (int x = 0; x < image.width; ++x) {
                const Color c = image.pixel(x, y);
                rgb.set_pixel(x, y, {c.r, c.g, c.b});
            }
        }
        return rgb.save_png(path).has_value();
    }

private:
    SettingsForm& form()
    {
        return m_panel->form();
    }

    ItemList& devices()
    {
        return *m_panel->list("devices");
    }

    ItemList& recordings()
    {
        return *m_panel->list("recordings");
    }

    [[nodiscard]] bool simulating() const
    {
        return m_panel->form().get<bool>("hasSimulator") && m_panel->form().get<bool>("simulate");
    }

    bool fail(const std::string& text)
    {
        m_recorder.reset();
        form().set_value("status", "Error: " + text);
        form().set_tone("status", SettingField::Tone::Negative);
        return false;
    }

    /** Reacts to the panel: settings rebuild the URI, the buttons start, stop and play. */
    void changed(const std::string& key, const std::optional<SettingValue>& value)
    {
        if (!value) {
            if (key == "start" || key == "record") {
                start(key == "record");
            } else if (key == "stop") {
                stop_source();
            } else if (key == "play") {
                if (const std::filesystem::path path = selectedRecording(); !path.empty()) {
                    play(path);
                }
            } else if (key == "reveal") {
                if (const auto opened = open_with_default_application(m_folder); !opened) {
                    form().set_value("status", opened.error().what());
                }
            }
            return;
        }
        if (key == "open") {
            if (const std::string path = form().get<std::string>("open"); !path.empty()) {
                addRecording(path_from_utf8(path), {});
            }
        } else if (key == "simulate" || key == "target" || key.starts_with("param.")) {
            refreshUri();
        }
    }

    /** Rebuilds the settings fields for device @p row from its example URI. */
    void selectDevice(int row)
    {
        if (row < 0 || row == m_selected) {
            return;
        }
        m_selected = row;
        const DeviceSchemeInfo& scheme = m_schemes[static_cast<std::size_t>(row)];
        m_updating = true;
        form().set_value("about", scheme.description);
        for (const DeviceParameterInfo& parameter : m_parameters) {
            form().remove("param." + parameter.name);
        }
        m_parameters.clear();
        bool simulator = false;
        for (const DeviceParameterInfo& parameter : scheme.parameters) {
            if (parameter.name == "simulate") {
                simulator = true;
                continue;
            }
            SettingField field;
            field.key = "param." + parameter.name;
            field.label = parameter.name;
            field.tooltip = parameter.description;
            field.group = DevicePanel::kSettingsGroup;
            field.persistent = false;
            if (parameter.type == "bool") {
                field.kind = SettingField::Kind::Bool;
                field.default_value = parameter.defaultValue == "1" || parameter.defaultValue == "true";
            } else if (parameter.type.starts_with("enum:")) {
                field.kind = SettingField::Kind::Choice;
                for (const std::string& choice : split(parameter.type.substr(5), '|')) {
                    field.choices.push_back({choice, choice});
                }
                field.default_value = parameter.defaultValue;
            } else {
                field.kind = SettingField::Kind::Text;
                field.default_value = parameter.defaultValue;
            }
            form().add(field);
            m_parameters.push_back(parameter);
        }
        form().set_value("hasSimulator", simulator);
        form().set_value("target", std::string());
        m_updating = false;
        if (auto example = DeviceURI::parse(scheme.exampleUri)) {
            fill(*example);
        }
        refreshUri();
    }

    /** Sets the simulation, target and parameters from @p uri. */
    void fill(const DeviceURI& uri)
    {
        m_updating = true;
        form().set_value("simulate", uri.param("simulate").value_or("0") == "1");
        form().set_value("target", uri.target);
        for (const auto& [key, value] : uri.params) {
            const auto it = std::find_if(m_parameters.begin(), m_parameters.end(), [&](const DeviceParameterInfo& p) { return p.name == key; });
            if (it == m_parameters.end()) {
                continue;
            }
            if (it->type == "bool") {
                form().set_value("param." + key, value == "1" || value == "true");
            } else {
                form().set_value("param." + key, value);
            }
        }
        m_updating = false;
        refreshUri();
    }

    /** @return The value of a parameter to put into the URI, empty when its default stands. */
    std::string parameterValue(const DeviceParameterInfo& parameter)
    {
        const std::string key = "param." + parameter.name;
        if (parameter.type == "bool") {
            const bool fallback = parameter.defaultValue == "1" || parameter.defaultValue == "true";
            const bool on = form().get<bool>(key);
            return on == fallback ? std::string() : (on ? "1" : "0");
        }
        const std::string v(trimmed(form().get<std::string>(key)));
        return v == parameter.defaultValue ? std::string() : v;
    }

    /** Builds the source URI from the settings; simulation parameters only count while simulating. */
    void refreshUri()
    {
        if (m_updating || devices().current() < 0) {
            return;
        }
        const bool isSimulating = simulating();
        DeviceURI uri{m_schemes[static_cast<std::size_t>(devices().current())].scheme, std::string(trimmed(form().get<std::string>("target"))), {}};
        if (isSimulating) {
            uri.params.emplace_back("simulate", "1");
        }
        for (const DeviceParameterInfo& parameter : m_parameters) {
            const bool relevant = !parameter.description.starts_with(kSimulationPrefix) || isSimulating;
            form().set_enabled("param." + parameter.name, relevant && m_mode == Mode::Idle);
            if (const std::string value = parameterValue(parameter); relevant && !value.empty()) {
                uri.params.emplace_back(parameter.name, value);
            }
        }
        form().set_value("uri", uri.toString());
    }

    void addRecording(const std::filesystem::path& path, const std::string& detail)
    {
        const std::string file = utf8_from_path(path.filename());
        m_recordingPaths.push_back(path);
        recordings().append(detail.empty() ? file : file + "  ·  " + detail);
        recordings().set_selected({recordings().count() - 1});
    }

    /** Opens @p uri and shows it in @p mode, recording it when Mode::Recording. */
    bool run(const std::string& uri, Mode mode, const std::string& label)
    {
        stop_source();
        auto device = AcquisitionDevice::open(uri);
        if (!device) {
            return fail(device.error().text());
        }
        auto reader = device->stream().reader(StreamReader::ReadMode::Lossless);
        if (!reader) {
            return fail(reader.error().text());
        }
        auto fiffInfo = to_info(*device->stream().info());
        if (!fiffInfo) {
            return fail(fiffInfo.error().text());
        }
        if (mode == Mode::Recording) {
            // Named by the UTC time the recording started
            const std::string name = std::format("{}{}_{:%Y%m%d_%H%M%S}_raw.fif", m_schemes[static_cast<std::size_t>(devices().current())].scheme,
                                                 simulating() ? "_sim" : "", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
            m_path = m_folder / name;
            FIFFRecorderOptions options;
            options.device = device->description();
            auto recorder = FIFFRecorder::start(device->stream(), m_path.string(), options);
            if (!recorder) {
                return fail(recorder.error().text());
            }
            m_recorder.emplace(std::move(*recorder));
        }
        const auto info = device->stream().info();
        m_channels = static_cast<Eigen::Index>(info->channelCount());
        m_sfreq = info->sfreq;
        m_width = std::max<Eigen::Index>(2, static_cast<Eigen::Index>(kWindowSeconds * m_sfreq));
        m_sweep = Eigen::MatrixXd::Zero(m_channels, m_width);
        m_browser.set_sfreq(fiffInfo->sfreq);
        m_buffer.set_info(std::make_shared<mne::Info>(std::move(*fiffInfo)));
        m_browser.set_window_seconds(kWindowSeconds);
        m_browser.set_file_bounds(0, static_cast<int>(m_width) - 1);
        m_buffer.set_data(m_sweep, 0);
        m_browser.scroll_to_sample(0, false);
        if (const StreamError e = device->start(); !e.ok()) {
            m_recorder.reset();
            return fail(e.text());
        }
        m_device.emplace(std::move(*device));
        m_reader.emplace(std::move(*reader));
        m_next = 0;
        m_eventCount = 0;
        m_events.clear();
        m_label = label;
        setMode(mode);
        return true;
    }

    /** Shows @p mode in the status and enables what can be done in it. */
    void setMode(Mode mode)
    {
        m_mode = mode;
        const bool idle = mode == Mode::Idle;
        form().set_enabled("start", idle);
        form().set_enabled("record", idle);
        form().set_enabled("stop", !idle);
        form().set_enabled("play", idle && recordings().current() >= 0);
        form().set_enabled("simulate", idle);
        form().set_enabled("target", idle);
        form().set_enabled("open", idle);
        for (const DeviceParameterInfo& parameter : m_parameters) {
            form().set_enabled("param." + parameter.name, idle);
        }
        refreshUri();
        updateHeader();
    }

    void updateHeader()
    {
        static constexpr std::array<std::pair<const char*, SettingField::Tone>, 4> kBadges = {
            {{"IDLE", SettingField::Tone::Normal}, {"▶ LIVE", SettingField::Tone::Positive}, {"● REC", SettingField::Tone::Negative}, {"▶ PLAYBACK", SettingField::Tone::Normal}}};
        const auto& [text, tone] = kBadges[static_cast<std::size_t>(m_mode)];
        form().set_tone("status", tone);
        if (m_mode == Mode::Idle) {
            form().set_value("status", std::string(text));
            return;
        }
        const double seconds = m_sfreq > 0.0 ? static_cast<double>(m_next) / m_sfreq : 0.0;
        std::string line = std::format("{}  ·  {}  ·  {} channels at {} Hz  ·  {:.1f} s  ·  {} events", text, m_label, m_channels, m_sfreq, seconds, m_eventCount);
        if (m_recorder) {
            line += std::format("  →  {} ({} samples written)", m_path.filename().string(), m_recorder->stats().samples);
        }
        form().set_value("status", line);
    }

    std::filesystem::path m_folder;
    std::filesystem::path m_path; // of the running recording
    std::vector<DeviceSchemeInfo> m_schemes;
    std::shared_ptr<DevicePanel> m_panel;
    PanelView m_panelView;
    RawTraceBuffer m_buffer;
    TraceBrowserClient m_browser;
    TileWorkspace m_workspace;
    std::vector<DeviceParameterInfo> m_parameters; // of the selected device, shown as "param.<name>"
    std::vector<std::filesystem::path> m_recordingPaths;
    int m_selected = -1;
    bool m_updating = false;
    Mode m_mode = Mode::Idle;
    std::optional<AcquisitionDevice> m_device;
    std::optional<StreamReader> m_reader;
    std::optional<FIFFRecorder> m_recorder;
    std::string m_label;
    Eigen::Index m_channels = 0;
    Eigen::Index m_width = 0;
    double m_sfreq = 0.0;
    Eigen::MatrixXd m_sweep;
    Eigen::MatrixXd m_block;
    std::uint64_t m_next = 0;
    std::size_t m_eventCount = 0;
    std::vector<StreamEvent> m_events;
};

/** Draws @p panel into @p figure with its top-left corner at (@p x, @p y). */
void place(DisplayList& figure, const DisplayList& panel, double x, double y)
{
    const Affine2D shift = Affine2D::translation(x, y);
    figure.commands.reserve(figure.commands.size() + panel.commands.size());
    for (Command command : panel.commands) {
        command.transform = command.transform * shift;
        for (Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        figure.commands.push_back(std::move(command));
    }
}

/**
 * Raw traces as the raw browser draws them, with the events as lines, the channel names on the left, a title above
 * and the time in seconds below.
 */
DisplayList trace_panel(const std::string& title, const Eigen::MatrixXd& data, double sfreq, const std::vector<TraceBuffer::ChannelSpec>& channels,
                        const TraceMarkers& markers, double width, double height, const TextMetrics& metrics, const Font& font)
{
    const double line = metrics.height(font);
    double nameWidth = 0.0;
    for (const TraceBuffer::ChannelSpec& channel : channels) {
        nameWidth = std::max(nameWidth, metrics.advance(font, channel.name) + 16.0);
    }
    const double top = 2 * line + 8;
    const double traceWidth = std::floor(width - nameWidth - 16);
    const double traceHeight = std::floor(height - top - 2 * line - 18);

    TraceBuffer buffer;
    buffer.set_channels(channels);
    buffer.set_sample_rate(static_cast<float>(sfreq));
    buffer.set_detrend(Detrend::Mean);
    buffer.set_data(data, 0);
    TraceView view;
    view.set_source(&buffer);
    view.set_view_size(static_cast<int>(traceWidth), static_cast<int>(traceHeight));
    view.set_sfreq(sfreq);
    view.set_first_file_sample(0);
    view.set_last_file_sample(static_cast<int>(data.cols()) - 1);
    view.set_samples_per_pixel(static_cast<double>(data.cols()) / traceWidth);
    view.set_scroll_sample(0.0);
    view.set_visible_channel_count(static_cast<int>(channels.size()));
    TraceStyle style;
    style.background = Color::white();
    style.show_clipping = false;
    style.grid = false;
    Canvas traces(traceWidth, traceHeight, Color::white());
    draw_trace_figure(traces, metrics, font, view, buffer, markers, style);

    Canvas canvas(width, height, Color::white());
    canvas.set_antialiasing(true);
    Font titleFont = font;
    titleFont.pixel_size *= 1.25;
    titleFont.bold = true;
    canvas.set_font(titleFont);
    canvas.set_pen(Color{51, 51, 51});
    canvas.draw_text(Rect{0, 4, width, top - 4}, Align::Center, title);
    canvas.set_font(font);
    const double lane = traceHeight / static_cast<double>(channels.size());
    for (std::size_t row = 0; row < channels.size(); ++row) {
        canvas.draw_text(Rect{0, top + (static_cast<double>(row) + 0.5) * lane - line, nameWidth - 8, 2 * line}, Align::Right | Align::VCenter,
                         channels[row].name);
    }
    const double seconds = static_cast<double>(data.cols()) / sfreq;
    for (const double t : nice_ticks(0.0, seconds, 10)) {
        const double x = nameWidth + t / seconds * traceWidth;
        canvas.draw_line({x, top + traceHeight}, {x, top + traceHeight + 4});
        canvas.draw_text(Rect{x - 50, top + traceHeight + 6, 100, line}, Align::HCenter | Align::Top, tick_label(t));
    }
    canvas.draw_text(Rect{nameWidth, height - line - 4, traceWidth, line}, Align::Center, "time (s)");
    DisplayList figure = canvas.take();
    place(figure, traces.take(), nameWidth, top);
    Canvas frame(width, height);
    frame.set_pen(Pen{{136, 136, 136}, 1});
    frame.draw_rect(Rect{nameWidth, top, traceWidth, traceHeight});
    place(figure, frame.take(), 0.0, 0.0);
    return figure;
}

/**
 * For the gallery (MNE_CPP_FIGURE_DIR set): records a 4 s synthetic:// session into a FIFF file with FIFFRecorder, as
 * Record does, reads the file back and writes its traces as a figure, instead of opening the window.
 */
int recordSyntheticFigure(const std::filesystem::path& folder)
{
    auto device = AcquisitionDevice::open("synthetic://?duration=4&speed=4"); // a 4 s session, paced 4 times faster than real time
    if (!device) {
        std::fprintf(stderr, "%s\n", device.error().text().c_str());
        return 1;
    }
    auto reader = device->stream().reader(StreamReader::ReadMode::Lossless);
    const std::filesystem::path path = folder / "synthetic_gallery_raw.fif";
    FIFFRecorderOptions options;
    options.device = device->description();
    auto recorder = FIFFRecorder::start(device->stream(), path.string(), options);
    if (!reader || !recorder || !device->start().ok()) {
        std::fprintf(stderr, "cannot record synthetic://\n");
        return 1;
    }
    std::vector<StreamEvent> events;
    for (;;) {
        auto view = reader->acquire(1, 2s);
        if (!view) {
            break; // end of the session
        }
        for (const auto* part : {&view->events().first, &view->events().second}) {
            events.insert(events.end(), part->begin(), part->end());
        }
        static_cast<void>(reader->release(*view));
    }
    device->close();
    static_cast<void>(recorder->stop());
    const FIFFRecorderStats stats = recorder->stats();

    mne::Raw raw = read_raw_fif(path).value();
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    if (raw.empty() || !raw.read_raw_segment(data, times) || data.rows() != raw.info.nchan || data.cols() == 0) {
        std::fprintf(stderr, "cannot read %s back\n", path.string().c_str());
        return 1;
    }
    std::printf("recorded %llu samples and %llu events of synthetic:// into %s, read back %lld x %lld\n",
                static_cast<unsigned long long>(stats.samples), static_cast<unsigned long long>(stats.events), path.filename().string().c_str(),
                static_cast<long long>(data.rows()), static_cast<long long>(data.cols()));

    std::vector<TraceBuffer::ChannelSpec> channels;
    channels.reserve(static_cast<std::size_t>(data.rows()));
    for (Eigen::Index row = 0; row < data.rows(); ++row) {
        const Eigen::RowVectorXd centred = data.row(row).array() - data.row(row).mean();
        const double spread = std::max(1e-30, std::sqrt(centred.squaredNorm() / static_cast<double>(centred.size())));
        const bool stim = raw.info.ch_names[static_cast<std::size_t>(row)].starts_with("STI");
        channels.push_back({.name = raw.info.ch_names[static_cast<std::size_t>(row)],
                            .type_label = {},
                            .color = stim ? Color{200, 60, 40} : Color{20, 90, 180},
                            .scale_keys = {},
                            .default_scale = static_cast<float>(stim ? std::max(1.0, data.row(row).cwiseAbs().maxCoeff()) : 4.0 * spread)});
    }
    std::vector<TraceMarkers::Event> markerEvents;
    markerEvents.reserve(events.size());
    for (const StreamEvent& e : events) {
        markerEvents.push_back({static_cast<int>(e.sample) - raw.first_samp, e.code, Color::black(), std::to_string(e.code)});
    }
    TraceMarkers markers;
    markers.set_events(std::move(markerEvents));
    const FontTextMetrics metrics(FontLibrary::shared());
    FigureWriter::save(trace_panel("synthetic:// recorded with FIFFRecorder, read back from FIFF", data, raw.info.sfreq, channels, markers, 1000, 560, metrics,
                                   Font{"", 0.0, 13.0}),
                       "recording",
                       std::format("{:g} s of the synthetic oddball session recorded to FIFF and read back: 8 EEG channels with the alpha "
                                   "rhythm and evoked responses after each trigger in STI 014 ({} events).",
                                   static_cast<double>(data.cols()) / raw.info.sfreq, events.size()));
    std::filesystem::remove(path);
    return 0;
}

/** Opens a simulated fNIRS montage, functional ultrasound and an MR scanner and prints what their streams carry. */
int show_modalities()
{
    //! [acq_devices_modalities]
    // fNIRS: 4 long and 2 short source-detector pairs on the head, motion artefacts and blocks of a task;
    // functional ultrasound: power-Doppler frames of 32 x 24 pixels; blochsim: a simulated MR scanner.
    for (const char* uri : {"synthetic://?eeg=1&fnirs=4&fnirs_short=2&fnirs_motion=2&design=blocks&task_block=15&realtime=0&duration=60",
                            "synthetic://?eeg=1&fus=32&fus_depth=24&design=blocks&task_block=10&realtime=0&duration=40",
                            "blochsim://?matrix=16&pacing=free&frames=1"}) {
        auto device = AcquisitionDevice::open(uri);
        if (!device) {
            std::fprintf(stderr, "%s: %s\n", uri, device.error().text().c_str());
            return 1;
        }
        std::printf("%s\n", device->description().device.c_str());
        for (const SampleStream& stream : device->streams()) {
            const StreamInfo& info = *stream.info();
            std::printf("  %-12s %8.2f Hz %5zu channels, geometry %u x %u x %u\n", info.name.c_str(), info.sfreq, info.channels.size(),
                        info.geometry.shape[0], info.geometry.shape[1], info.geometry.shape[2]);
            for (const StreamChannelInfo& channel : info.channels) {
                if (channel.location && channel.name.ends_with("hbo")) {
                    const StreamChannelLocation& at = *channel.location;
                    const double separation = std::hypot(at.source[0] - at.detector[0], at.source[1] - at.detector[1], at.source[2] - at.detector[2]);
                    std::printf("    %-10s source-detector %4.1f mm\n", channel.name.c_str(), 1000.0 * separation);
                }
            }
        }
        device->close();
    }
    //! [acq_devices_modalities]
    return 0;
}

/**
 * Publishes a synthetic:// session in BrainFlow's streaming format, as mne_acq --brainflow-multicast does, and reads
 * it back through streaming_board://, the receiver of BrainFlow's STREAMING_BOARD: the EEG must arrive as it was sent.
 */
int stream_brainflow()
{
    // The receiver, on a free port of the loopback interface
    std::uint16_t port = 0;
    if (auto probe = UDPSocket::bind("127.0.0.1", 0)) {
        port = probe->port();
    }
    auto receiver = AcquisitionDevice::open(std::format("streaming_board://127.0.0.1:{}?board=synthetic", port));
    if (!receiver) {
        std::fprintf(stderr, "%s\n", receiver.error().text().c_str());
        return 1;
    }
    auto received = receiver->stream().reader(StreamReader::ReadMode::Lossless);
    if (!received || !receiver->start().ok()) {
        std::fprintf(stderr, "cannot start streaming_board://\n");
        return 1;
    }

    //! [brainflow_streamer_usage]
    // 4 s of 8 EEG channels and the trigger channel at the 250 Hz of BrainFlow's synthetic board, paced 4 times faster
    // than real time, sent in the layout of that board
    auto source = AcquisitionDevice::open("synthetic://?sfreq=250&eeg=8&stim=1&duration=4&speed=4&seed=7");
    auto streamer = BrainFlowStreamer::open("synthetic", "127.0.0.1", port);
    if (!source || !streamer) {
        std::fprintf(stderr, "%s\n", (!source ? source.error() : streamer.error()).text().c_str());
        return 1;
    }
    std::printf("Sending as BrainFlow board %d (%s): %zu doubles per sample, EEG in rows %d-%d, marker in row %d, %zu samples per datagram\n",
                streamer->board_id(), streamer->board_name().c_str(), streamer->rows(), streamer->eeg_rows().front(), streamer->eeg_rows().back(),
                streamer->marker_row(), streamer->batch());
    auto reader = source->stream().reader(StreamReader::ReadMode::Lossless);
    if (!reader || !source->start().ok()) {
        std::fprintf(stderr, "cannot start synthetic://\n");
        return 1;
    }
    const std::size_t channels = source->stream().info()->channelCount(); // the EEG, then STI 014
    const std::size_t eegChannels = channels - 1;
    const double sfreq = streamer->sampling_rate();
    const double t0 = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    Matrix<double> block(channels, 25);
    const auto samples = StridedMatrixRef<double>::columnMajor(block.data_handle(), channels, block.extent(1));
    std::vector<double> sent; // the EEG sent, in volts, sample after sample
    std::vector<double> eeg(eegChannels);
    double previous = 0.0;
    std::size_t pushed = 0;
    int markers = 0;
    while (auto got = reader->read(samples, 2s)) {
        for (std::size_t s = 0; s < got->samples; ++s, ++pushed) {
            for (std::size_t c = 0; c < eegChannels; ++c) {
                eeg[c] = 1e6 * block[c, s]; // BrainFlow's ExG unit is the microvolt
                sent.push_back(block[c, s]);
            }
            const double code = block[eegChannels, s];
            const double marker = previous == 0.0 ? code : 0.0; // a marker at the onset of each trigger
            previous = code;
            markers += marker != 0.0 ? 1 : 0;
            if (const StreamError error = streamer->push(eeg, marker, t0 + static_cast<double>(pushed) / sfreq); !error.ok()) {
                std::fprintf(stderr, "%s\n", error.text().c_str());
                return 1;
            }
        }
    }
    source->close();
    //! [brainflow_streamer_usage]

    // A datagram goes out once it holds a batch, so the last samples of an incomplete one stay behind
    const std::size_t whole = pushed - pushed % streamer->batch();
    Matrix<double> back(receiver->stream().info()->channelCount(), whole);
    const auto got = received->read(StridedMatrixRef<double>::columnMajor(back.data_handle(), back.extent(0), whole), 3s);
    receiver->close();
    if (!got || got->samples != whole) {
        std::fprintf(stderr, "streaming_board:// received %zu of %zu samples\n", got ? got->samples : std::size_t(0), whole);
        return 1;
    }
    double largest = 0.0;
    double difference = 0.0;
    int receivedMarkers = 0;
    for (std::size_t s = 0; s < whole; ++s) {
        for (std::size_t c = 0; c < eegChannels; ++c) {
            const double value = back[streamer->eeg_rows()[c], s];
            largest = std::max(largest, std::abs(sent[s * eegChannels + c]));
            difference = std::max(difference, std::abs(value - sent[s * eegChannels + c]));
        }
        receivedMarkers += back[streamer->marker_row(), s] != 0.0 ? 1 : 0;
    }
    std::printf("Sent %zu samples with %d markers; streaming_board:// received %zu with %d markers: EEG up to %.1f uV, largest "
                "difference %.3g V\n",
                pushed, markers, whole, receivedMarkers, 1e6 * largest, difference);
    // Microvolts as doubles and back: equal to rounding
    return difference <= 1e-12 * largest ? 0 : 1;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Pick an acquisition device or its simulator, watch it, record it and play it back.");
    parser.add_help_option();
    parser.add_option({{"source"}, "URI to record unattended.", "uri", {}});
    parser.add_option({{"record"}, "Seconds to record, then as long to play back.", "s", "5"});
    parser.add_option({{"screenshot"}, "Prefix of the PNGs of the recording and the playback.", "prefix", {}});
    parser.add_option({{"folder"}, "Folder of the recordings (default: a temporary folder).", "dir", {}});
    parser.add_option({{"modalities"}, "Print the streams of simulated fNIRS, functional ultrasound and MRI, then quit.", {}, {}});
    parser.add_option({{"brainflow"}, "Send synthetic:// in BrainFlow's streaming format, read it back through streaming_board://, then quit.", {}, {}});
    parser.add_option({{"backend"}, "Window of the example: qt or sdl.", "name", "qt"});
    parser.process(argc, argv, "ex_acq_devices", MNE_CPP_VERSION);

    register_fiff_scheme();
    register_lsl_scheme();
    static_cast<void>(register_device_schemes());
    if (parser.is_set("modalities")) {
        return show_modalities();
    }
    if (parser.is_set("brainflow")) {
        return stream_brainflow();
    }

    const std::filesystem::path folder = parser.is_set("folder") ? path_from_utf8(parser.value("folder"))
                                                                 : std::filesystem::temp_directory_path() / "mne_acq_recordings";
    std::filesystem::create_directories(folder);
    if (!parser.is_set("source") && FigureWriter::enabled()) {
        return recordSyntheticFigure(folder); // the gallery shows a recording instead of the interactive window
    }
    const std::unique_ptr<WorkbenchHost> host = make_window_host(parser.value("backend"), "MNE-CPP acquisition devices", 1500, 900);
    if (!host) {
        return 1;
    }
    DeviceWindow window(folder);
    // The window polls the source about 30 times a second
    std::int64_t lastPoll = std::numeric_limits<std::int64_t>::min();
    const auto runFor = [&](double seconds) {
        std::int64_t start = -1;
        return run_window(*host, window.client(), -1, [&](std::int64_t now) {
            start = start < 0 ? now : start;
            if (now - lastPoll >= 33) {
                window.poll();
                lastPoll = now;
            }
            if (seconds > 0.0 && static_cast<double>(now - start) >= 1000.0 * seconds) {
                host->close();
            }
        });
    };
    if (!parser.is_set("source")) {
        return runFor(0.0);
    }

    // Unattended: record, then play the recording back
    const double seconds = to_double(parser.value("record")).value_or(0.0);
    const std::string shot = parser.value("screenshot");
    if (!window.apply_uri(parser.value("source")) || !window.start(true)) {
        return 1;
    }
    runFor(seconds);
    window.poll();
    if (!shot.empty()) {
        window.screenshot(path_from_utf8(shot + "_record.png"), 1500, 900);
    }
    window.stop_source();
    if (window.selectedRecording().empty() || !window.play(window.selectedRecording())) {
        return 1;
    }
    runFor(seconds);
    window.poll();
    if (!shot.empty()) {
        window.screenshot(path_from_utf8(shot + "_playback.png"), 1500, 900);
    }
    const bool replayed = window.shown() > 0;
    window.stop_source();
    return replayed ? 0 : 1;
}
