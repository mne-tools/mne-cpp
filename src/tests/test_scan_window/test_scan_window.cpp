//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_scan_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The MNE Scan window (T4.4) without a host: it starts the acquisition service, shows the welcome screen,
 *           replays the sample recording with the auditory setup, shows the views of the MEG/EEG layout from the
 *           service's shared-memory streams and published results, changes a node parameter from its generated
 *           panel, records and reviews, refuses to close silently while recording, and answers on its control
 *           endpoint (ui.inspect, ui.screenshot, ui.invoke) with the agent policy; and the parts it is built from.
 *
 * With MNE_SCAN_SCREENSHOT_DIR set, the screens are written there in both themes at 1280 x 800 and 1920 x 1200, at a
 * device pixel ratio of 1 and 2 (the screenshots of the documentation).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/fake_window_host.h"
#include "../common/mne_test.h"
#include <scan_command_model.h>
#include <scan_event_log.h>
#include <scan_session.h>
#include <scan_live_data.h>
#include <scan_modality_views.h>
#include <scan_panels.h>
#include <scan_signal_views.h>
#include <scan_source_view.h>
#include <scan_view.h>
#include <scan_window.h>
#include <scan_window_host.h>
#include <scan_window_private.h>
#include <mne/base/cbor.h>
#include <mne/core/constants.h>
#include <mne/base/process.h>
#include <mne/base/raster_image.h>
#include <mne/base/string_utils.h>
#include <mne/engine/agent_grant.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/control_channel.h>
#include <mne/engine/user_settings.h>
#include <mne/viz/app/application_window.h>
#include <mne/viz/app/window_endpoint.h>
#include <mne/viz/app/window_runner.h>
#include <mne/viz/panels/form_view.h>
#include <mne/viz/workbench/panel_dock.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/window_layout.h>
#include <mne/viz/workbench/workbench_host.h>
#include <mne/viz/workbench/workbench_shell.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/json.h>
#include <mne/base/log.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <span>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <cmath>
#include <algorithm>
#include <utility>
#include <optional>
#include <cstdint>
#include <cstddef>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

std::filesystem::path here()
{
    return mne::executable_dir();
}

/** @return The mne_scan executable next to this test, or in ../bin. */
std::filesystem::path mne_scan()
{
#if defined(_WIN32)
    return here() / "mne_scan.exe";
#else
    return here() / ".." / "bin" / "mne_scan";
#endif
}

/** @return The MNE-sample-data folder, or an empty path. */
std::filesystem::path sample_data()
{
    std::vector<std::filesystem::path> candidates;
    if (const char* env = std::getenv("MNE_DATA"); env != nullptr && *env != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
        candidates.emplace_back(std::filesystem::path(env) / "MNE-sample-data");
    }
    candidates.emplace_back(here() / ".." / "resources" / "data" / "MNE-sample-data");
    for (const auto& candidate : candidates) {
        if (std::filesystem::exists(candidate / "MEG" / "sample" / "sample_audvis_raw.fif")) {
            return candidate;
        }
    }
    return {};
}

std::int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** Runs the window's frame loop until @p done holds or @p timeout passes. */
bool pump(ScanWindow& window, const std::function<bool()>& done, std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        window.update(now_ms());
        window.root().tick(now_ms());
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

/** Runs @p call on another thread while the window's frame loop runs on this one, as a host would. */
CommandOutcome call_while_pumping(ScanWindow& window, const std::function<CommandOutcome()>& call)
{
    std::future<CommandOutcome> result = std::async(std::launch::async, call);
    pump(window, [&]() { return result.wait_for(0ms) == std::future_status::ready; }, 150s);
    return result.get();
}

/** @return Whether an image has more than one colour, i.e. something was drawn. */
bool drawn(const Image& image)
{
    if (image.width <= 0 || image.height <= 0) {
        return false;
    }
    const Color first = image.pixel(0, 0);
    int different = 0;
    for (int y = 0; y < image.height; y += 7) {
        for (int x = 0; x < image.width; x += 7) {
            const Color c = image.pixel(x, y);
            different += c.r != first.r || c.g != first.g || c.b != first.b ? 1 : 0;
        }
    }
    return different > 50;
}

/** A host surface with the services of the Qt and SDL hosts: file dialogs answered at once, a clipboard, text input. */
class ServiceSurface : public RenderSurface
{
public:
    void request_update() override
    {
    }

    std::int64_t now_ms() const override
    {
        return ::now_ms();
    }

    bool show_file_dialog(const FileDialogRequest& request, FileDialogCallback done) override
    {
        requests.push_back(request);
        done(answer.empty() ? std::vector<std::string>{} : std::vector<std::string>{answer});
        return true;
    }

    void set_clipboard_text(const std::string& text) override
    {
        clipboard = text;
    }

    std::string clipboard_text() const override
    {
        return clipboard;
    }

    void set_text_input(bool active, const Rect& caret) override
    {
        text_input = active;
        text_caret = caret;
    }

    std::vector<FileDialogRequest> requests;
    std::string answer;
    std::string clipboard;
    bool text_input = false;
    Rect text_caret;
};

/** A WorkbenchHost without a toolkit: ticks on its own clock, asks to close after @c ask_close_after frames. */
class FakeScanHost : public WorkbenchHost
{
public:
    explicit FakeScanHost(bool native)
    : m_native(native)
    {
    }

    bool is_open() const override
    {
        return true;
    }

    const std::string& error() const override
    {
        return m_error;
    }

    std::string renderer_name() const override
    {
        return "fake renderer";
    }

    bool native_menus() const override
    {
        return m_native;
    }

    void set_menus(const std::vector<MenuItemDescription>& items) override
    {
        menus = items;
    }

    int run(RenderSurfaceClient& root, const std::function<void(std::int64_t)>& tick) override
    {
        root.attach(&surface);
        root.resize(RenderSurfaceSize{1280, 800, 1280, 800, 1.0});
        int drawn = 0;
        while (!m_closed && drawn < 2000) {
            tick(::now_ms());
            ++drawn;
            ++frames;
            if (drawn == ask_close_after && may_close()) {
                break;
            }
        }
        m_closed = false;
        root.attach(nullptr);
        return drawn;
    }

    void close() override
    {
        m_closed = true;
    }

    int open_window(RenderSurfaceClient& /*client*/, const std::string& /*title*/, int /*width*/, int /*height*/) override
    {
        return ++windows;
    }

    void close_window(int /*id*/) override
    {
    }

    void post(std::function<void()> task) override
    {
        task();
    }

    double last_frame_ms() const override
    {
        return 2.0;
    }

    std::int64_t frame_count() const override
    {
        return frames;
    }

    ServiceSurface surface;
    std::vector<MenuItemDescription> menus;
    int ask_close_after = -1;
    int windows = 0;
    std::int64_t frames = 0;

private:
    bool m_native;
    bool m_closed = false;
    std::string m_error;
};

JSONObject tile_of(const JSONObject& inspected, const std::string& id)
{
    for (const JSONValue& tile : inspected["tiles"].to_array()) {
        if (tile["id"].to_string() == id) {
            return tile.to_object();
        }
    }
    return {};
}

/**
 * Renders the window at a size and checks the header of every shown tile: its icon and title region is there, the
 * title is drawn whole or is the region's tooltip, and a tile with a short badge (the averages) shows its badge.
 * Returns the problems found, empty if none.
 */
std::string header_problems(ScanWindow& window, int width, int height)
{
    if (!window.screenshot({}, width, height, 1.0)) {
        return "no screenshot";
    }
    std::string problems;
    TileWorkspace& workspace = window.workspace();
    for (const std::string& id : workspace.layout().tiles()) {
        const WorkbenchTile* tile = workspace.tile(id);
        if (tile == nullptr || !workspace.content_rect(id)) {
            continue; // a tab behind another
        }
        const std::optional<Rect> title = workspace.region_rect("tab:" + id);
        if (!title) {
            problems += std::format("{} ({}x{}): no header; ", id, width, height);
            continue;
        }
        const std::string tooltip = workspace.tooltip(title->x + 14.0, title->center().y);
        if (!tooltip.starts_with(tile->title)) {
            problems += std::format("{} ({}x{}): tooltip '{}' does not name '{}'; ", id, width, height, tooltip, tile->title);
        }
        if (!tile->short_badge.empty() && !workspace.region_rect("badge:" + id)) {
            problems += std::format("{} ({}x{}): badge '{}' not shown; ", id, width, height, tile->badge);
        }
    }
    return problems;
}

/** Closes the toasts of earlier steps, so the screenshots of the documentation show the window alone. */
void dismiss_toasts(ScanWindow& window)
{
    for (const std::string& id : window.shell().toasts()) {
        window.shell().dismiss_toast(id);
    }
    // They slide out with the frame clock
    pump(window, []() { return false; }, std::chrono::milliseconds(600));
}

} // namespace

//=============================================================================================================
/**
 * @brief The MNE Scan window on the service, without a host.
 */
class TestScanWindow
{
public:
    void initTestCase();
    void generatesControlsFromTheRegistry();
    void describesSetupsSourcesAndAxes();
    void readsStreamsAndResults();
    void takesTheTriggersOfAStreamWithoutAStimulusChannel();
    void parsesTheCommandLine();
    void drawsTheViewsInBothThemes();
    void sweepsTheLiveTracesInTheirDamage();
    void startsTheServiceAndShowsTheWelcome();
    void opensInItsHosts();
    void runsInAWorkbenchHost();
    void followsAnAgentStartFromWelcome();
    void monitorsAlphaFeedback();
    void walksTheWorkflowOnTheSampleReplay();
    void changesANodeParameterFromItsPanel();
    void usesTheServicesOfItsHost();
    void answersOnItsControlEndpoint();
    void recordsReviewsAndAsksBeforeClosing();
    void writesTheScreenshotsOfTheDocumentation();
    void showsEveryModality();
    void showsTheTaskBlocksOfFNIRSAndFUS();
    void showsTheSourceEstimateOnTheCortex();
    void digitizesTheHeadInItsStep();
    void keepsTheResultsOfAFinishedRun();
    void measuresTheImpedancesOfTheDevice();
    void projectsAVolumeEstimate();
    void filtersAListAsItIsTyped();
    void cleanupTestCase();

private:
    ScanWindow::Options options() const;

    mne::TemporaryDirectory m_dir;
    std::unique_ptr<ScanWindow> m_window;
    bool m_closed = false;
};

//=============================================================================================================

ScanWindow::Options TestScanWindow::options() const
{
    ScanWindow::Options options;
    options.service.executable = mne_scan();
    options.service.arguments = {"--output", mne::utf8_from_path(m_dir.file_path("output"))};
    options.service.name = "test window";
    options.resources = here() / ".." / "resources" / "mne_scan";
    options.sample_data = sample_data();
    options.control = true;
    options.host = "test";
    return options;
}

//=============================================================================================================

void TestScanWindow::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
    static_cast<void>(mne::test::set_environment("MNE_CPP_SETTINGS_DIR", mne::utf8_from_path(m_dir.file_path("settings"))));
}

//=============================================================================================================

void TestScanWindow::generatesControlsFromTheRegistry()
{
    // A registry as control.registry returns it: a node parameter in T/m, a list, a choice, a command, a status
    const auto entry = [](std::string id, std::string kind, JSONObject value, std::string group = "Averaging") {
        JSONObject params{{"type", "object"}};
        if (!value.empty()) {
            params.insert("properties", JSONObject{{"value", value}});
        }
        return JSONObject{{"id", id}, {"label", id.substr(id.rfind('/') + 1)}, {"group", group}, {"kind", kind}, {"params", params}, {"effects", JSONArray{"configure"}}, {"enabled", true}, {"menu_path", ""}, {"default_shortcut", ""}};
    };
    JSONArray commands{entry("pipeline/average/reject_grad", "parameter", JSONObject{{"type", "number"}, {"minimum", 0}, {"x-unit", "T/m"}}),
                       entry("pipeline/average/baseline", "parameter", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "number"}}}, {"x-unit", "s"}}),
                       entry("pipeline/filter/type", "parameter", JSONObject{{"type", "string"}, {"enum", JSONArray{"lowpass", "highpass"}}}, "Filter"),
                       entry("pipeline/average/averages", "parameter", JSONObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 1000}, {"x-step", 1}}),
                       entry("pipeline/average/results/evoked", "status", {}),
                       entry("devices/eeg/impedance", "command", {}, "Device"),
                       JSONObject{{"id", "scan.start"}, {"label", "Start"}, {"group", "Acquisition"}, {"kind", "instant"}, {"menu_path", "Acquisition/Start"}, {"default_shortcut", "F5"}, {"effects", JSONArray{"acquire"}}, {"enabled", true}, {"params", JSONObject{{"type", "object"}}}},
                       JSONObject{{"id", "setup.load"}, {"label", "Open setup"}, {"group", "Setup"}, {"kind", "dialog"}, {"menu_path", "File/Open Setup"}, {"effects", JSONArray{"configure"}}, {"enabled", true}, {"params", JSONObject{{"type", "object"}, {"properties", JSONObject{{"file", JSONObject{{"type", "string"}}}}}, {"required", JSONArray{"file"}}}}}};
    ScanCommandModel model;
    model.set_registry(JSONObject{{"version", 7}, {"commands", commands}});
    MNE_COMPARE(model.version(), std::uint64_t{7});
    MNE_COMPARE(model.parameter_nodes(), (std::vector<std::string>{"average", "filter"}));
    MNE_COMPARE(model.device_names(), std::vector<std::string>{"eeg"});
    MNE_COMPARE(model.live_entries("pipeline/average/").size(), std::size_t{3}); // results are left out
    MNE_VERIFY(model.find("setup.load")->needs_arguments());
    MNE_VERIFY(!model.find("scan.start")->needs_arguments());

    // T/m are shown in fT/cm and go back in T/m
    const ControlDescription reject = ScanCommandModel::control_of(*model.find("pipeline/average/reject_grad"), JSONValue(4e-10));
    MNE_COMPARE(reject.kind, ControlDescription::Kind::Double);
    MNE_COMPARE(reject.unit, std::string("fT/cm"));
    MNE_VERIFY(std::abs(std::get<double>(reject.value) - 4000.0) < 1e-6);
    MNE_VERIFY(reject.maximum >= 4000.0);
    MNE_VERIFY(std::abs(ScanCommandModel::json_of(*model.find("pipeline/average/reject_grad"), SettingValue(2000.0)).to_double() - 2e-10) < 1e-20);
    // A list is text
    const ControlDescription baseline = ScanCommandModel::control_of(*model.find("pipeline/average/baseline"), JSONValue(JSONArray{-0.2, 0.0}));
    MNE_COMPARE(baseline.kind, ControlDescription::Kind::Text);
    MNE_COMPARE(std::get<std::string>(baseline.value), std::string("-0.2, 0"));
    const JSONValue list = ScanCommandModel::json_of(*model.find("pipeline/average/baseline"), SettingValue(std::string("-0.1, 0.05")));
    MNE_COMPARE(list.to_array().size(), std::size_t{2});
    MNE_VERIFY(std::abs(list.to_array().at(0).to_double() + 0.1) < 1e-12);
    // A choice, an integer, a command and a status
    MNE_COMPARE(ScanCommandModel::control_of(*model.find("pipeline/filter/type"), JSONValue("highpass")).kind, ControlDescription::Kind::Choice);
    MNE_COMPARE(ScanCommandModel::json_of(*model.find("pipeline/average/averages"), SettingValue(12.4)).to_integer(), std::int64_t{12});
    MNE_COMPARE(ScanCommandModel::control_of(*model.find("devices/eeg/impedance"), JSONValue()).kind, ControlDescription::Kind::Command);
    MNE_COMPARE(ScanCommandModel::control_of(*model.find("pipeline/average/results/evoked"), JSONValue(3)).kind, ControlDescription::Kind::Status);
    MNE_COMPARE(ScanCommandModel::value_of_result(JSONValue(JSONObject{{"value", 5}})).to_integer(), std::int64_t{5});
    MNE_COMPARE(ScanCommandModel::owner_of("pipeline/filter/h_freq"), std::string("filter"));

    // Palette: window commands first, service commands without live entries; menus by path in their order
    WindowCommand mine;
    mine.entry.id = "view.add.spectrum";
    mine.entry.label = "Add view: Spectrum";
    mine.menu_path = "View/Add View/Spectrum";
    model.set_window_commands({mine});
    const std::vector<PaletteEntry> palette = model.palette_entries();
    MNE_COMPARE(palette.front().id, std::string("view.add.spectrum"));
    MNE_VERIFY(std::ranges::none_of(palette, [](const PaletteEntry& e) { return e.id.starts_with("pipeline/"); }));
    MNE_VERIFY(std::ranges::any_of(palette, [](const PaletteEntry& e) { return e.id == "setup.load" && e.label.ends_with("\xE2\x80\xA6"); }));
    const std::vector<MenuItemDescription> menus = model.menus();
    MNE_COMPARE(menus.size(), std::size_t{3});
    MNE_COMPARE(menus[0].label, std::string("File"));
    // The standard menus first, as on every platform: File, Edit, View, then the application's own
    MNE_COMPARE(menus[1].label, std::string("View"));
    MNE_COMPARE(menus[2].label, std::string("Acquisition"));
    MNE_COMPARE(menus[1].children.front().label, std::string("Add View"));
}

//=============================================================================================================

void TestScanWindow::describesSetupsSourcesAndAxes()
{
    // The examples are tagged by the modality of their setup, as the Record step lays them out
    const std::filesystem::path setups = here() / ".." / "resources" / "mne_scan" / "setups";
    if (!std::filesystem::exists(setups / "scan_rtfmri.mna")) {
        MNE_SKIP("the bundled setups are missing");
    }
    MNE_COMPARE(scan_describe_setup((setups / "scan_rtfmri.mna").string()).tags, std::vector<std::string>{"fMRI"});
    MNE_COMPARE(scan_describe_setup((setups / "scan_mri.mna").string()).tags, std::vector<std::string>{"MRI"});
    MNE_COMPARE(scan_describe_setup((setups / "scan_fnirs.mna").string()).tags, std::vector<std::string>{"fNIRS"});
    MNE_COMPARE(scan_describe_setup((setups / "scan_fus.mna").string()).tags, std::vector<std::string>{"fUS"});
    MNE_COMPARE(scan_describe_setup((setups / "scan_hpi.mna").string()).tags, (std::vector<std::string>{"MEG", "HPI"}));
    MNE_COMPARE(scan_describe_setup((setups / "scan_dspm.mna").string()).tags, (std::vector<std::string>{"MEG", "EEG"}));
    MNE_COMPARE(scan_describe_setup((setups / "scan_default.mna").string()).tags, std::vector<std::string>{"EEG"});
    MNE_COMPARE(scan_setup_modality(JSONObject{{"sources", JSONArray{JSONObject{{"type", "volume_folder_source"}}}}}), std::string("rtfmri"));

    // A source shows its scheme and file name; its folders stay off the screen
    MNE_COMPARE(scan_source_label("fiff:///Users/someone/data/sample_audvis_raw.fif?realtime=1"), std::string("fiff://sample_audvis_raw.fif"));
    MNE_COMPARE(scan_source_label("fiff://C:\\Data\\run_raw.fif"), std::string("fiff://run_raw.fif"));
    MNE_COMPARE(scan_source_label("/home/someone/recordings/"), std::string("recordings"));
    MNE_COMPARE(scan_source_label("synthetic://?eeg=32&sfreq=1000"), std::string("synthetic://?eeg=32&sfreq=1000"));
    MNE_COMPARE(scan_source_label("blochsim://?matrix=64"), std::string("blochsim://?matrix=64"));
    MNE_COMPARE(scan_source_label("volume_folder_source"), std::string("volume_folder_source"));

    // Time axes have round, distinct ticks, also while the window is still filling
    MNE_COMPARE(scan_time_ticks(0.0, 60.0), (std::vector<double>{0.0, 10.0, 20.0, 30.0, 40.0, 50.0, 60.0}));
    MNE_COMPARE(scan_time_ticks(0.4, 60.0, 4), (std::vector<double>{20.0, 40.0, 60.0}));
    MNE_COMPARE(scan_time_ticks(65.3, 60.0), (std::vector<double>{70.0, 80.0, 90.0, 100.0, 110.0, 120.0}));
    MNE_COMPARE(scan_time_ticks(3.0, 5.0), (std::vector<double>{3.0, 4.0, 5.0, 6.0, 7.0, 8.0}));
    MNE_VERIFY(scan_time_ticks(0.0, 0.0).empty());
}

//=============================================================================================================

void TestScanWindow::readsStreamsAndResults()
{
    // A stream as stream.info describes it: two EEG channels and a trigger channel at 100 Hz
    const JSONObject info{{"sfreq", 100.0},
                          {"decimation", 2},
                          {"channels", JSONArray{JSONObject{{"name", "EEG 001"}, {"type", "eeg"}, {"loc", JSONArray{0.05, 0.0, 0.08}}}, JSONObject{{"name", "EEG 002"}, {"type", "eeg"}, {"bad", true}}, JSONObject{{"name", "STI 014"}, {"type", "stim"}}}}};
    ScanStreamData stream;
    stream.configure("raw_view", info, 1.0);
    MNE_COMPARE(stream.channels().size(), std::size_t{3});
    MNE_VERIFY(stream.channels()[0].has_position);
    MNE_VERIFY(stream.channels()[1].bad);
    MNE_COMPARE(stream.capacity(), std::int64_t{100});
    Eigen::MatrixXd frames = Eigen::MatrixXd::Zero(3, 150);
    frames(2, 40) = 3.0;
    frames(2, 41) = 3.0;
    frames(2, 120) = 1.0;
    stream.append(frames);
    MNE_COMPARE(stream.frames(), std::int64_t{150});
    MNE_COMPARE(stream.oldest(), std::int64_t{50});
    // The trigger at 40 left the history but stays for the event strip's minute
    MNE_COMPARE(stream.triggers().size(), std::size_t{2});
    MNE_VERIFY(stream.triggers().front().frame < stream.oldest());
    MNE_COMPARE(stream.triggers().back().code, 1);
    MNE_VERIFY(stream.has_stimulus_channel());
    MNE_COMPARE(stream.index_of("STI 014"), 2);
    MNE_COMPARE(stream.first_of(ScanChannelType::EEG), 0);
    MNE_VERIFY(std::abs(stream.time_of(149) - stream.time_of(148) - 0.01) < 1e-9);
    MNE_COMPARE(scan_channel_type("grad"), ScanChannelType::Grad);
    MNE_COMPARE(scan_amplitude_text(ScanChannelType::Grad, 6e-11), std::string("600 fT/cm"));
    MNE_COMPARE(scan_amplitude_text(ScanChannelType::EEG, 5e-5), std::string("50 \xC2\xB5V"));

    // A published result in its CBOR form decodes; a JSON summary does not
    Eigen::MatrixXd matrix(2, 2);
    matrix << 1.0, 0.5, 0.5, 2.0;
    const std::vector<std::string> names{"A", "B"};
    CborByteArray bytes(sizeof(double) * 4);
    std::memcpy(bytes.data(), matrix.data(), bytes.size());
    const CborByteArray encoded = CBORValue(CBORMap{{"kind", "covariance"}, {"channels", CBORArray::from_string_list(names)}, {"nfree", std::int64_t{10}}, {"rows", std::int64_t{2}}, {"cols", std::int64_t{2}}, {"data", bytes}})
                                      .to_cbor();
    const std::optional<ScanResultData> decoded =
        decode_scan_result(JSONObject{{"node", "covariance"}, {"name", "covariance"}, {"encoding", "cbor"}, {"data", to_base64(encoded)}});
    MNE_VERIFY(decoded.has_value());
    MNE_COMPARE(decoded->kind, std::string("covariance"));
    MNE_COMPARE(decoded->channels, (std::vector<std::string>{"A", "B"}));
    MNE_VERIFY(decoded->matrix.isApprox(matrix));
    MNE_COMPARE(decoded->scalars["nfree"].to_integer(), std::int64_t{10});
    MNE_VERIFY(!decode_scan_result(JSONObject{{"encoding", "json"}}).has_value());
    MNE_COMPARE(scan_head_plane({Eigen::Vector3f(0.0f, 0.0f, 0.1f), Eigen::Vector3f(0.05f, 0.0f, 0.08f)}).size(), std::size_t{2});
}

//=============================================================================================================

void TestScanWindow::takesTheTriggersOfAStreamWithoutAStimulusChannel()
{
    // An fNIRS stream at 10 Hz without a stimulus channel; its task blocks (15 s) come as triggers the service logged
    JSONArray channels;
    for (int c = 0; c < 4; ++c) {
        channels.append(JSONObject{{"name", std::format("S{}_D{} {}", c / 2 + 1, c / 2 + 1, c % 2 == 0 ? "hbo" : "hbr")}, {"type", c % 2 == 0 ? "hbo" : "hbr"}});
    }
    ScanStreamData stream;
    stream.configure("nirs", JSONObject{{"sfreq", 10.0}, {"channels", channels}}, 120.0);
    MNE_VERIFY(!stream.has_stimulus_channel());
    // A trigger logged before its frame arrives waits for it, one logged after it is placed back in the history
    stream.add_trigger(150, 3, 150);
    MNE_VERIFY(stream.triggers().empty());
    Eigen::MatrixXd frames(4, 1000);
    for (int f = 0; f < 1000; ++f) {
        // A haemodynamic response to the blocks at 15 s and 45 s (frames 149 and 449)
        const double t = std::fmod(static_cast<double>(f) / 10.0 + 15.0, 30.0);
        for (int c = 0; c < 4; ++c) {
            frames(c, f) = (c % 2 == 0 ? 1e-6 : -0.4e-6) * (t >= 2.0 && t < 25.0 ? 1.0 : 0.0);
        }
    }
    stream.append(frames); // samples 1 to 1000
    stream.add_trigger(450, 3, 150);
    stream.add_trigger(5000, 3, 150); // not read yet
    MNE_COMPARE(stream.triggers().size(), std::size_t{2});
    MNE_COMPARE(stream.triggers()[0].frame, std::int64_t{149});
    MNE_COMPARE(stream.triggers()[1].frame, std::int64_t{449});
    MNE_COMPARE(stream.triggers()[0].code, 3);
    MNE_COMPARE(stream.triggers()[1].duration, std::int64_t{150});

    // The block average fills from them, with the block length they give
    const Theme theme = Theme::light(); // the view keeps a reference to it
    ScanBlockAverageView average(theme, stream);
    const FontTextMetrics metrics(FontLibrary::shared());
    average.set_text_metrics(&metrics);
    average.resize(RenderSurfaceSize{640, 480, 640, 480, 1.0});
    GPUFrameTarget target;
    target.pixel_width = 640;
    target.pixel_height = 480;
    target.device_pixel_ratio = 1.0;
    static_cast<void>(average.frame(target));
    MNE_COMPARE(average.blocks(), 2);
}

//=============================================================================================================

void TestScanWindow::parsesTheCommandLine()
{
    const auto parse = [](std::vector<std::string> words) {
        std::vector<char*> argv;
        argv.reserve(words.size());
        for (std::string& word : words) {
            argv.push_back(word.data());
        }
        return parse_scan_window_arguments(static_cast<int>(argv.size()), argv.data());
    };
    const ScanWindowArguments arguments = parse({"mne_scan", "project.mna", "--backend", "sdl", "--dark", "--attach", "--no-control", "--size", "1280x800", "--frames", "5"});
    MNE_VERIFY(arguments.window.error.empty());
    MNE_COMPARE(arguments.window.project, std::string("project.mna"));
    MNE_COMPARE(arguments.window.backend, std::string("sdl"));
    MNE_VERIFY(arguments.window.dark);
    MNE_VERIFY(!arguments.options.service.start_service);
    MNE_VERIFY(!arguments.window.control);
    MNE_COMPARE(arguments.window.width, 1280);
    MNE_COMPARE(arguments.window.height, 800);
    MNE_COMPARE(arguments.window.frames, 5);
    MNE_VERIFY(parse({"mne_scan"}).window.control);
    MNE_COMPARE(parse({"mne_scan", "--service", "/opt/mne_scan"}).options.service.executable, std::string("/opt/mne_scan"));
    MNE_VERIFY(!parse({"mne_scan", "--size", "10x10", "--bogus"}).window.error.empty());
    MNE_VERIFY(parse({"mne_scan", "--help"}).window.help);

    // The backend: the first one built by default; an unknown one or one not built is a wrong command line
    static bool made = false;
    const std::array<ApplicationBackend, 1> backends{ApplicationBackend{"sdl", [](const WorkbenchHostOptions& options) -> std::unique_ptr<WorkbenchHost> {
                                                                            made = options.title == "MNE Scan";
                                                                            return nullptr;
                                                                        }}};
    MNE_VERIFY(window_usage(scan_application_description(), backends).find("--backend") != std::string::npos);
    MNE_VERIFY(window_usage(scan_application_description(), backends).find("built: sdl; default sdl") != std::string::npos);
    MNE_VERIFY(window_usage(scan_application_description(), backends).find("--attach") != std::string::npos);
    MNE_COMPARE(run_scan_window(parse({"mne_scan", "--help"}), backends), int(ScanExitSuccess));
    MNE_COMPARE(run_scan_window(parse({"mne_scan", "--backend", "gtk"}), backends), int(ScanExitUsage));
    MNE_COMPARE(run_scan_window(parse({"mne_scan", "--backend", "qt"}), backends), int(ScanExitUsage));
    MNE_COMPARE(run_scan_window(parse({"mne_scan", "--bogus"}), backends), int(ScanExitUsage));
    MNE_COMPARE(run_scan_window(parse({"mne_scan"}), std::span<const ApplicationBackend>()), int(ScanExitUsage));
    MNE_VERIFY(!made);
    // A host that does not open fails
    MNE_COMPARE(run_scan_window(parse({"mne_scan", "--size", "800x500"}), backends), int(ScanExitFailure));
    MNE_VERIFY(made);
}

//=============================================================================================================

void TestScanWindow::drawsTheViewsInBothThemes()
{
    // Every view draws something in both themes, with data and without (its empty state)
    for (const Theme& theme : {Theme::light(), Theme::dark()}) {
        ScanStreamData stream;
        JSONArray channels;
        for (int c = 0; c < 8; ++c) {
            channels.append(JSONObject{{"name", std::format("S{}_D{} {}", c / 2 + 1, c / 2 + 1, c % 2 == 0 ? "hbo" : "hbr")},
                                       {"type", c % 2 == 0 ? "hbo" : "hbr"},
                                       {"loc", JSONArray{0.03 * std::floor(c / 2.0), 0.02, 0.09}}});
        }
        channels.append(JSONObject{{"name", "STI 014"}, {"type", "stim"}});
        stream.configure("nirs", JSONObject{{"sfreq", 10.0}, {"channels", channels}}, 120.0);
        Eigen::MatrixXd frames(9, 1200);
        for (int f = 0; f < 1200; ++f) {
            for (int c = 0; c < 8; ++c) {
                frames(c, f) = 1e-6 * std::sin(f * 0.6 + c) * (c % 2 == 0 ? 1.0 : -0.4) + 2e-6 * ((f / 150) % 2);
            }
            frames(8, f) = f % 300 == 0 ? 3.0 : 0.0;
        }
        stream.append(frames);
        std::vector<std::unique_ptr<ScanView>> views;
        views.push_back(std::make_unique<ScanTraceView>(theme, stream));
        views.push_back(std::make_unique<ScanSpectrumView>(theme, stream));
        views.push_back(std::make_unique<ScanOptodeView>(theme, stream));
        views.push_back(std::make_unique<ScanHaemoglobinView>(theme, stream));
        views.push_back(std::make_unique<ScanBlockAverageView>(theme, stream));
        views.push_back(std::make_unique<ScanEvokedView>(theme, stream));
        views.push_back(std::make_unique<ScanTopographyView>(theme, stream));
        views.push_back(std::make_unique<ScanCovarianceView>(theme));
        views.push_back(std::make_unique<ScanHeadPositionView>(theme));
        views.push_back(std::make_unique<ScanImageView>(theme, ScanImageView::Mode::KSpace));
        views.push_back(std::make_unique<ScanClosedLoopView>(theme));
        views.push_back(std::make_unique<ScanConnectivityView>(theme));
        views.push_back(std::make_unique<ScanImpedanceView>(theme));
        auto list = std::make_unique<ScanListPanel>(theme, "devices", "Filter devices");
        list->set_rows({ScanListRow{"a", "Amplifiers", "BrainAmp", "brainamp://", Icon::Plug, StatusSeverity::Positive, {}, true, "brainamp://192.168.1.10"}});
        views.push_back(std::move(list));
        views.push_back(std::make_unique<ScanAboutPanel>(theme, nullptr, "3.0.0"));
        static_cast<ScanOptodeView*>(views[2].get())->update_quality();

        // Data for the result views
        ScanResultData head;
        head.kind = "head_position";
        head.values = Eigen::VectorXd::Constant(4, 0.99);
        head.values(3) = 0.95;
        head.scalars = JSONObject{{"version", 1}, {"movement", 0.0018}, {"rotation", 6.0}, {"large_movement", true}, {"movement_threshold_mm", 2.5}, {"rotation_threshold_deg", 5.0}};
        auto* hpi = static_cast<ScanHeadPositionView*>(views[8].get());
        hpi->add_fit(head, 10.0);
        MNE_VERIFY(hpi->above_limit()); // Rotation alone is outside the node's limits.
        MNE_COMPARE(hpi->inspect()["movement_threshold_mm"].to_double(), 2.5);
        MNE_COMPARE(hpi->inspect()["rotation_deg"].to_double(), 6.0);
        ScanResultData image;
        image.kind = "image";
        image.matrix = Eigen::MatrixXd::Random(32, 32).cwiseAbs();
        image.scalars = JSONObject{{"lines", 20}};
        static_cast<ScanImageView*>(views[9].get())->set_image(image);
        static_cast<ScanClosedLoopView*>(views[10].get())->set_loop({ScanClosedLoopStage{Icon::Magnet, "Scanner", "blochsim://", 2.0, StatusSeverity::Positive}, ScanClosedLoopStage{Icon::Cube, "Reconstruction", "recon", 17.0, StatusSeverity::Positive}}, "feedback", 100.0);
        auto network = std::make_shared<ScanResultData>();
        network->kind = "network";
        network->matrix = Eigen::MatrixXd::Random(12, 12).cwiseAbs();
        static_cast<ScanConnectivityView*>(views[11].get())->set_result(network);
        static_cast<ScanImpedanceView*>(views[12].get())->set_electrodes({ScanImpedanceView::Electrode{"Fp1", 4.0, false, {}}, ScanImpedanceView::Electrode{"Fp2", 30.0, false, {}}});

        SoftwareRenderer renderer;
        renderer.set_fonts(FontLibrary::shared());
        const FontTextMetrics metrics(FontLibrary::shared());
        for (const std::unique_ptr<ScanView>& view : views) {
            view->set_text_metrics(&metrics);
            RenderSurfaceSize size;
            size.width = 640;
            size.height = 480;
            size.pixel_width = 640;
            size.pixel_height = 480;
            size.device_pixel_ratio = 1.0;
            view->resize(size);
            GPUFrameTarget target;
            target.pixel_width = 640;
            target.pixel_height = 480;
            target.device_pixel_ratio = 1.0;
            // The frame before the resources: the order of function arguments is unspecified (GCC on x86-64 takes them
            // from the right), and a view knows its resources once it built a frame
            const GPUFrame frame = view->frame(target);
            const Image picture = renderer.render(frame, view->resources());
            MNE_VERIFY2(drawn(picture), view->kind().c_str());
            // The traces are drawn by mne_viz's raw browser, the other views paint their canvas once
            MNE_COMPARE(view->paints(), view->kind() == "traces" ? std::uint64_t{0} : std::uint64_t{1});
            MNE_VERIFY(!view->inspect()["kind"].to_string().empty());
        }
        // A row shows its full text as a tooltip, nothing beside the rows
        MNE_COMPARE(views[13]->tooltip(100.0, 90.0), std::string("brainamp://192.168.1.10"));
        MNE_VERIFY(views[13]->tooltip(100.0, 400.0).empty());
        MNE_COMPARE(static_cast<ScanImpedanceView*>(views[12].get())->good(), 1);
        MNE_VERIFY(static_cast<ScanBlockAverageView*>(views[4].get())->blocks() >= 2);
        MNE_VERIFY(std::abs(static_cast<ScanHeadPositionView*>(views[8].get())->displacement() - 1.8) < 1e-9);
    }
}

//=============================================================================================================

void TestScanWindow::sweepsTheLiveTracesInTheirDamage()
{
    // EEG and a trigger at 100 Hz: the traces sweep in the raw browser, a new block damages only its columns
    ScanStreamData stream;
    JSONArray channels;
    for (int c = 0; c < 6; ++c) {
        channels.append(JSONObject{{"name", std::format("EEG {:03}", c + 1)}, {"type", "eeg"}});
    }
    channels.append(JSONObject{{"name", "STI 014"}, {"type", "stim"}});
    stream.configure("raw", JSONObject{{"sfreq", 100.0}, {"channels", channels}}, 12.0);
    const auto frames = [](int first, int count) {
        Eigen::MatrixXd block(7, count);
        for (int f = 0; f < count; ++f) {
            for (int c = 0; c < 6; ++c) {
                block(c, f) = 40e-6 * std::sin((first + f) * 0.3 + c);
            }
            block(6, f) = (first + f) % 150 == 0 ? 2.0 : 0.0;
        }
        return block;
    };
    stream.append(frames(0, 400));
    Theme theme = Theme::light();
    ScanTraceView traces(theme, stream);
    const FontTextMetrics metrics(FontLibrary::shared());
    traces.set_text_metrics(&metrics);
    RenderSurfaceSize size{800, 400, 800, 400, 1.0};
    traces.resize(size);
    GPUFrameTarget target;
    target.pixel_width = 800;
    target.pixel_height = 400;

    // The first pull fills the sweep with the last window of the history
    MNE_COMPARE(traces.pull(), std::int64_t{400});
    MNE_COMPARE(traces.pull(), std::int64_t{0});
    SoftwareRenderer renderer;
    renderer.set_fonts(FontLibrary::shared());
    GPUFrame first = traces.frame(target);
    MNE_VERIFY(!first.damage.has_value());
    MNE_VERIFY(drawn(renderer.redraw(first, traces.resources())));
    MNE_COMPARE(traces.inspect()["shown"].to_integer(), std::int64_t{400});
    MNE_VERIFY(traces.browser().source().trigger_detection_active());

    // Half a second: a strip of the traces (and the level bars of the labels) is damaged, not the whole view
    stream.append(frames(400, 50));
    MNE_COMPARE(traces.pull(), std::int64_t{50});
    GPUFrame next = traces.frame(target);
    MNE_VERIFY(next.damage.has_value());
    MNE_VERIFY(!next.damage->empty());
    std::int64_t damaged = 0;
    for (const GPURect& rect : *next.damage) {
        damaged += static_cast<std::int64_t>(rect.width) * rect.height;
    }
    MNE_VERIFY2(damaged < 800 * 400 / 3, std::format("{} of {} pixels damaged", damaged, 800 * 400).c_str());
    // Redrawing only the damage gives the picture of a whole repaint
    const Image incremental = renderer.redraw(next, traces.resources());
    SoftwareRenderer whole;
    whole.set_fonts(FontLibrary::shared());
    GPUFrame full = next;
    full.damage.reset();
    const Image repainted = whole.render(full, traces.resources());
    MNE_COMPARE(incremental.width, repainted.width);
    int differing = 0;
    for (int y = 0; y < repainted.height; ++y) {
        for (int x = 0; x < repainted.width; ++x) {
            differing += incremental.pixel(x, y) == repainted.pixel(x, y) ? 0 : 1;
        }
    }
    MNE_COMPARE(differing, 0);

    // A theme switch, the gain and the window reach the browser; they repaint the whole view
    MNE_COMPARE(traces.browser().source().channel_colors().front(), theme.trace_color(Theme::TraceType::EEG));
    MNE_COMPARE(traces.browser().client().background_color(), theme.surface);
    theme = Theme::dark();
    traces.changed();
    MNE_VERIFY(!traces.frame(target).damage.has_value());
    MNE_COMPARE(traces.browser().client().background_color(), theme.surface);
    const float before = traces.browser().scale_map().at(FIFFV_EEG_CH);
    traces.set_gain(2.0);
    MNE_COMPARE(traces.browser().scale_map().at(FIFFV_EEG_CH), before / 2.f);
    traces.set_window(2.0);
    MNE_COMPARE(traces.browser().window_size(), 2);
    MNE_VERIFY(traces.scale_text().find("\xC2\xB5V") != std::string::npos);
}

//=============================================================================================================

void TestScanWindow::startsTheServiceAndShowsTheWelcome()
{
    if (!std::filesystem::exists(mne_scan())) {
        MNE_SKIP("mne_scan is not built");
    }
    m_window = std::make_unique<ScanWindow>(options());
    ApplicationHostHooks hooks;
    hooks.close = [this]() {
        m_closed = true;
    };
    m_window->set_host(hooks);
    m_window->start();
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->link().state() == ScanServiceLink::State::Connected && m_window->commands().version() > 0; }, 60s));
    const JSONObject inspected = m_window->inspect();
    MNE_COMPARE(inspected["connection"].to_string(), std::string_view("connected"));
    MNE_COMPARE(m_window->step(), std::string("session"));
    MNE_VERIFY(m_window->commands().find("scan.start") != nullptr);
    const std::vector<MenuItemDescription> menus = m_window->menus();
    MNE_VERIFY(std::ranges::any_of(menus, [](const MenuItemDescription& m) { return m.label == "File"; }));
    MNE_VERIFY(std::ranges::any_of(menus, [](const MenuItemDescription& m) { return m.label == "View"; }));
    // The View menu names the inspector with its shortcut and a check mark of its state; closed, the entry opens it again
    const auto inspector_entry = [this]() {
        for (const MenuItemDescription& menu : m_window->menus()) {
            for (const MenuItemDescription& item : menu.children) {
                if (item.id == "panel.inspector") {
                    return std::optional<MenuItemDescription>(item);
                }
            }
        }
        return std::optional<MenuItemDescription>();
    };
    MNE_VERIFY(inspector_entry() && inspector_entry()->checkable && inspector_entry()->label == "Inspector" && inspector_entry()->shortcut == "Ctrl+Alt+I");
    const bool open = m_window->shell().inspector_shown();
    MNE_COMPARE(inspector_entry()->checked, open);
    m_window->trigger("panel.inspector");
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->shell().inspector_shown() != open; }, 5s));
    MNE_COMPARE(inspector_entry()->checked, !open);
    m_window->trigger("panel.inspector");
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->shell().inspector_shown() == open; }, 5s));
    const std::optional<Image> welcome = m_window->screenshot({}, 1280, 800, 1.0);
    MNE_VERIFY(welcome.has_value());
    MNE_COMPARE(welcome->width, 1280);
    MNE_VERIFY(drawn(*welcome));
    // The palette opens with Ctrl+K and lists the registry's commands
    m_window->trigger("palette.open");
    MNE_VERIFY(m_window->shell().palette().is_open());
    m_window->shell().palette().close();
    // The Devices step lists the presets of the service
    m_window->trigger("step.devices");
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->inspect()["side_panel"].to_string() == "sources"; }, 10s));
    m_window->trigger("step.session");
}

//=============================================================================================================

void TestScanWindow::opensInItsHosts()
{
    if (!m_window) {
        MNE_SKIP("no service");
    }
    // The window attaches to the running service in each backend built, draws a few frames and quits; the service
    // keeps running
    ProcessOptions offscreen;
    offscreen.environment = {{"QT_QPA_PLATFORM", "offscreen"}, {"SDL_VIDEODRIVER", "dummy"}};
    offscreen.timeout = 120s;
    const ProcessResult usage = run_process(mne_scan(), std::vector<std::string>{"--size", "1x1"}, offscreen);
    MNE_COMPARE(usage.exit_code, int(ScanExitUsage));
    MNE_COMPARE(run_process(mne_scan(), std::vector<std::string>{"--backend", "gtk"}, offscreen).exit_code, int(ScanExitUsage));
    const ProcessResult help = run_process(mne_scan(), std::vector<std::string>{"--help"}, offscreen);
    MNE_VERIFY(help.ok() && help.std_out.find("--frames") != std::string::npos && help.std_out.find("--backend") != std::string::npos &&
               help.std_out.find("--control") != std::string::npos);
    int opened = 0;
    bool windowless = false;
    for (const std::string backend : {"qt", "sdl"}) {
        // --stats draws every frame and reports the frame times and the renderer at the end
        const std::vector<std::string> args = {"--backend", backend, "--frames", "60", "--size", "800x500", "--no-control", "--stats"};
        const ProcessResult run = run_process(mne_scan(), args, offscreen);
        if (run.exit_code == int(ScanExitUsage) && run.std_err.find("built without the " + backend + " backend") != std::string::npos) {
            continue;
        }
        if (run.exit_code == int(ScanExitUsage) && run.std_err.find("built without a window") != std::string::npos) {
            windowless = true;
            break;
        }
        MNE_VERIFY2(run.ok(), (backend + ": " + run.std_out + run.std_err).c_str());
        MNE_VERIFY2(run.std_out.find("MNE Scan frame times, " + backend + " host, ") != std::string::npos && run.std_out.find("unchanged") != std::string::npos,
                    run.std_out.c_str());
        ++opened;
    }
    if (windowless) {
        MNE_SKIP("mne_scan is built without a window (neither Qt nor SDL)");
    }
    MNE_VERIFY(opened > 0);
    MNE_COMPARE(m_window->link().state(), ScanServiceLink::State::Connected);
}

//=============================================================================================================

void TestScanWindow::runsInAWorkbenchHost()
{
    if (!m_window) {
        MNE_SKIP("no service");
    }
    // The window logic of mne_scan in a host without a toolkit: menus, the close request and --frames
    ScanWindowArguments arguments;
    arguments.options = options();
    arguments.options.service.start_service = false;
    arguments.options.control = false;
    arguments.options.host = "fake";
    arguments.window.stats = true;
    FakeScanHost native(true);
    native.ask_close_after = 5;
    // Not recording: the window agrees to close when the user asks
    MNE_COMPARE(run_scan_window(native, arguments), int(ScanExitSuccess));
    MNE_COMPARE(native.frames, std::int64_t{5});
    MNE_VERIFY(std::ranges::any_of(native.menus, [](const MenuItemDescription& m) { return m.label == "File"; }));
    // Without native menus the window draws its own; --frames ends the loop
    FakeScanHost drawn(false);
    arguments.window.frames = 8;
    MNE_COMPARE(run_scan_window(drawn, arguments), int(ScanExitSuccess));
    MNE_COMPARE(drawn.frames, std::int64_t{8});
    MNE_COMPARE(m_window->link().state(), ScanServiceLink::State::Connected);
}

//=============================================================================================================

void TestScanWindow::monitorsAlphaFeedback()
{
    const auto theme = Theme::light();
    ScanAlphaView view(theme);
    JSONObject summary{{"name", "alpha"}, {"channel", "Oz"}, {"version", 1}, {"status", "feedback"}, {"sample", 274}, {"power_v2", 4e-12}, {"z_score", -1.0}};
    view.set_result(summary, 10);
    MNE_COMPARE(view.inspect()["level"].to_double(), 0.25);
    view.set_result(summary, 1009);
    MNE_COMPARE(view.inspect()["level"].to_double(), 0.25);
    view.expire(1010);
    view.set_result(summary, 1011);
    MNE_VERIFY(view.inspect()["level"].is_null() && view.inspect()["status"].to_string() == "stale");
    summary["version"] = 2;
    summary["z_score"] = 3.0;
    view.set_result(summary, 1100);
    MNE_COMPARE(view.inspect()["level"].to_double(), 1.0);
    summary["version"] = 3;
    summary["age_ns"] = 999'000'000;
    view.set_result(summary, 1101);
    MNE_VERIFY(view.inspect()["level"].is_number());
    view.expire(1102);
    MNE_VERIFY(view.inspect()["level"].is_null());
    summary["power_v2"] = -1;
    view.set_result(summary, 1103);
    MNE_VERIFY(view.inspect()["level"].is_null() && !view.inspect().contains("summary"));

    ScanSession::Options service;
    service.application = "test_scan_alpha";
    ScanSession session(service);
    const auto instance = session.open_control_channel();
    MNE_VERIFY(instance);
    ScanWindow::Options config;
    config.service.instance = *instance;
    config.resources = here() / ".." / "resources" / "mne_scan";
    config.sample_data = m_dir.path();
    ScanWindow window(config);
    window.start();
    const auto wait_for = [&](const std::function<bool()>& done) {
        return pump(window, [&]() {
            session.poll();
            return done(); }, 30s);
    };
    MNE_VERIFY(wait_for([&]() { return window.commands().version() > 0; }));
    const auto setup = config.resources / "setups" / "scan_alpha.mna";
    MNE_VERIFY(window.link().call_now("setup.load", JSONObject{{"file", mne::utf8_from_path(setup)}}));
    MNE_VERIFY(wait_for([&]() { return window.inspect()["state"].to_string() == "ready"; }));
    MNE_VERIFY(window.link().call_now("scan.start"));
    MNE_VERIFY(wait_for([&]() { return window.view("alpha") && window.view("alpha")->inspect()["level"].is_number(); }));
    const auto result = window.view("alpha")->inspect();
    MNE_COMPARE(result["summary"]["channel"].to_std_string(), std::string("EEG 002"));
    MNE_VERIFY(result["summary"]["sample"].to_integer() >= 274);
    const auto z = result["summary"]["z_score"].to_double();
    MNE_COMPARE(result["level"].to_double(), std::clamp((z + 2.0) / 4.0, 0.0, 1.0));
    const auto capture = [&](const char* name) {
        const auto image = window.screenshot("alpha", 390, 240, 1.0);
        MNE_VERIFY(image && drawn(*image));
        const char* dir = std::getenv("MNE_SCAN_SCREENSHOT_DIR"); // NOLINT(concurrency-mt-unsafe): read-only
        if (dir && *dir) {
            std::filesystem::create_directories(dir);
            const auto png = png_of(*image, "MNE Scan");
            std::ofstream file(std::filesystem::path(dir) / name, std::ios::binary);
            file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
            MNE_VERIFY(file.good());
        }
    };
    window.set_dark(false);
    capture("alpha_light.png");
    window.set_dark(true);
    capture("alpha_dark.png");
    MNE_VERIFY(window.link().call_now("scan.stop"));
    MNE_VERIFY(wait_for([&]() { return window.view("alpha") && window.view("alpha")->inspect()["status"].to_string() == "stopped"; }));
    MNE_VERIFY(window.view("alpha")->inspect()["level"].is_null());
    capture("alpha_stopped.png");
}

//=============================================================================================================

void TestScanWindow::followsAnAgentStartFromWelcome()
{
    // Use a private service so the grant, alerts and event history cannot affect other window tests.
    ScanSession::Options service;
    service.application = "test_scan_live";
    ScanSession session(service);
    const auto instance = session.open_control_channel();
    MNE_VERIFY(instance);
    ScanWindow::Options config;
    config.service.instance = *instance;
    config.resources = here() / ".." / "resources" / "mne_scan";
    config.sample_data = m_dir.path();
    ScanWindow window(config);
    window.start();
    const auto wait_for = [&](const std::function<bool()>& done) {
        return pump(window, [&]() {
            session.poll();
            return done(); }, 30s);
    };
    MNE_VERIFY(wait_for([&]() { return window.commands().version() > 0; }));
    auto agent = ControlClient::connect(*instance, "test agent", ControlClientKind::Agent);
    MNE_VERIFY(agent);
    const CommandOutcome refused = (*agent)->call("scan.start");
    MNE_VERIFY(!refused && refused.error().code == "forbidden");
    MNE_COMPARE(window.step(), std::string("session"));

    MNE_VERIFY(window.link().call_now("control.grant"));
    const auto setup = config.resources / "setups" / "scan_default.mna";
    MNE_VERIFY((*agent)->call("setup.load", JSONObject{{"file", mne::utf8_from_path(setup)}}));
    MNE_VERIFY(wait_for([&]() { return window.inspect()["state"].to_string() == "ready"; }));
    MNE_COMPARE(window.step(), std::string("session"));
    MNE_VERIFY((*agent)->call("scan.start"));
    MNE_VERIFY(wait_for([&]() { return tile_of(window.inspect(), "raw")["view"]["frames"].to_integer(0) > 0; }));
    MNE_COMPARE(window.step(), std::string("record"));
    MNE_COMPARE(window.modality(), std::string("eeg"));
    MNE_VERIFY(window.view("spectrum") != nullptr);
    MNE_COMPARE(window.shell().recording(), RecordingState::Idle);
    MNE_VERIFY(!window.inspect()["agents_remembered"].to_bool());

    // A burst updates one status field, leaving the alarm and each individual audit entry intact.
    ScanEvent alarm;
    alarm.kind = "alert";
    alarm.severity = "high";
    alarm.text = "Test alarm";
    const auto alarmId = session.events().append(alarm);
    for (const char* label : {"one", "two", "three"}) {
        MNE_VERIFY((*agent)->call("marker.add", JSONObject{{"label", label}}));
    }
    auto changes = session.events().since(alarmId, 0, "change");
    std::erase_if(changes, [](const ScanEvent& event) { return event.data["method"].to_string() != "marker.add"; });
    MNE_COMPARE(changes.size(), std::size_t{3});
    MNE_COMPARE(changes.back().data["params"]["label"].to_std_string(), std::string("three"));
    const std::string latest = std::format("#{}", changes.back().sequence);
    MNE_VERIFY(wait_for([&]() {
        return std::ranges::any_of(window.shell().status_items(), [&](const StatusItem& item) {
            return item.id == "agent_activity" && item.text.contains("marker.add") && item.text.ends_with(latest) && item.tooltip.contains("test agent");
        });
    }));
    MNE_COMPARE(std::ranges::count(window.shell().status_items(), "agent_activity", &StatusItem::id), 1);
    const auto toasts = window.shell().toasts();
    MNE_VERIFY(std::ranges::find(toasts, std::format("alert-{}", alarmId)) != toasts.end());
    MNE_VERIFY(std::ranges::none_of(toasts, [](const std::string& id) { return id.starts_with("agent"); }));
    MNE_VERIFY(window.trigger("status.agent_activity"));
    MNE_VERIFY(window.shell().panel_shown("events"));

    // A fresh running status must not pull the operator back from a deliberately selected step.
    window.trigger("step.session");
    session.control_server()->publish("observe.status", session.status());
    MNE_VERIFY(window.link().call_now("control.revoke"));
    MNE_VERIFY(wait_for([&]() { return !window.inspect()["agents_may_act"].to_bool(); }));
    MNE_COMPARE(window.step(), std::string("session"));
    const CommandOutcome denied = (*agent)->call("marker.add", JSONObject{{"label", "refused"}});
    MNE_VERIFY(!denied && denied.error().code == "forbidden");
    MNE_VERIFY(window.link().call_now("scan.stop"));
    MNE_VERIFY(wait_for([&]() { return window.inspect()["state"].to_string() == "stopped"; }));
    MNE_COMPARE(window.step(), std::string("session"));
}

//=============================================================================================================

void TestScanWindow::walksTheWorkflowOnTheSampleReplay()
{
    if (!m_window) {
        MNE_SKIP("no window");
    }
    if (sample_data().empty()) {
        MNE_SKIP("MNE-sample-data not found");
    }
    m_window->trigger("welcome.preset.replay");
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->step() == "record" && tile_of(m_window->inspect(), "raw").contains("view"); }, 90s));
    MNE_COMPARE(m_window->modality(), std::string("meg"));
    MNE_VERIFY(pump(
        *m_window,
        [&]() {
            const JSONObject raw = tile_of(m_window->inspect(), "raw");
            return raw["view"]["frames"].to_integer(0) > 600;
        },
        60s));
    // The averages of the four conditions arrive as tabs, the topography and the covariance beside them
    MNE_VERIFY(pump(*m_window, [&]() { return tile_of(m_window->inspect(), "evoked_0")["view"]["averages"].to_integer(0) > 0; }, 120s));
    MNE_VERIFY(pump(*m_window, [&]() { return !tile_of(m_window->inspect(), "evoked_3").empty(); }, 30s));
    MNE_VERIFY(!tile_of(m_window->inspect(), "topo").empty());
    MNE_VERIFY(tile_of(m_window->inspect(), "evoked_0")["title"].to_string().find("Auditory left") != std::string_view::npos);
    // Narrow windows, also with the Pipeline rail open: every shown tile keeps its icon and names itself, and the
    // evoked responses keep their averages
    for (const auto& [width, height] : {std::pair{1440, 900}, std::pair{1280, 800}, std::pair{1024, 640}}) {
        const std::string problems = header_problems(*m_window, width, height);
        MNE_VERIFY2(problems.empty(), problems.c_str());
    }
    m_window->trigger("rail.pipeline");
    for (const auto& [width, height] : {std::pair{1440, 900}, std::pair{1280, 800}}) {
        const std::string problems = header_problems(*m_window, width, height);
        MNE_VERIFY2(problems.empty(), problems.c_str());
    }
    m_window->trigger("rail.pipeline");
    // No two rail entries show the same panel (Protocol showed the pipeline again): each opens one of its own in the
    // dock, the entries at the rail's foot close theirs again
    {
        std::set<std::string> titles;
        const std::vector<RailEntry> rail = m_window->shell().rail_entries();
        for (const RailEntry& entry : rail) {
            m_window->trigger("rail." + entry.id);
            MNE_VERIFY(pump(*m_window, [&]() { return m_window->shell().panel_shown(entry.id) && m_window->shell().panel_client(entry.id) != nullptr; }, 5s));
            titles.insert(m_window->shell().panel_title(entry.id));
        }
        MNE_COMPARE(titles.size(), rail.size());
        MNE_VERIFY(rail.back().bottom);
        m_window->trigger("rail." + rail.back().id);
        MNE_VERIFY(m_window->shell().dock().group_of(rail.back().id) < 0);
    }
    const std::optional<Image> raw = m_window->screenshot("raw", 0, 0, 1.0);
    MNE_VERIFY(raw.has_value());
    MNE_VERIFY2(drawn(*raw), (std::to_string(raw->width) + "x" + std::to_string(raw->height)).c_str());
    // A view added from the palette, its kind switched, and the layout saved in the project
    m_window->trigger("view.add.spectrum");
    MNE_VERIFY(!tile_of(m_window->inspect(), "spectrum").empty());
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->link().call_now("workspace.get")->to_object()["workspace"]["tiles"].to_array().size() >= 4; }, 20s));
    // Switching the step and back restores the layout from the workspace
    m_window->trigger("step.check");
    MNE_VERIFY(!tile_of(m_window->inspect(), "raw").empty());
    m_window->trigger("step.record");
    MNE_VERIFY(pump(*m_window, [&]() { return !tile_of(m_window->inspect(), "spectrum").empty(); }, 10s));
    // A tile the person hides stays hidden in the Record step, after another step and back; Reset shows it (D57)
    MNE_VERIFY(m_window->window_layout().hide("topo"));
    MNE_COMPARE(m_window->window_layout().step(), std::string("record.meg"));
    m_window->trigger("step.check");
    MNE_VERIFY(!m_window->workspace().is_hidden("topo"));
    m_window->trigger("step.record");
    MNE_VERIFY(pump(*m_window, [&]() { return !tile_of(m_window->inspect(), "spectrum").empty(); }, 10s));
    MNE_VERIFY(m_window->workspace().is_hidden("topo"));
    m_window->trigger("layout.reset");
    MNE_VERIFY(!m_window->workspace().is_hidden("topo") && m_window->workspace().layout().contains("topo"));

    // The topography undocks into a window of its own and docks back when it closes (T18.12); without windows the
    // window says so. On the window's thread, between updates: the tiles are made anew when the service's workspace
    // changes
    MNE_VERIFY(m_window->endpoint() != nullptr);
    CommandRegistry& registry = m_window->endpoint()->registry();
    const CommandOutcome headless = registry.invoke("ui.tiles.undock", JSONObject{{"tile", "topo"}});
    MNE_VERIFY(!headless.has_value());
    MNE_COMPARE(headless.error().code, std::string("no_window_support"));
    mne::test::FakeWindowHost host;
    const mne::test::HostConnection connection(m_window->window_layout(), host);
    const CommandOutcome undocked = registry.invoke("ui.tiles.undock", JSONObject{{"tile", "topo"}});
    MNE_VERIFY2(undocked.has_value(), undocked ? "" : undocked.error().message.c_str());
    MNE_VERIFY((*undocked)["undocked"].to_bool() && host.windows.size() == 1 && !m_window->workspace().layout().contains("topo"));
    const std::optional<Image> window = m_window->screenshot("topo", 640, 400, 1.0);
    MNE_VERIFY(window.has_value() && drawn(*window));
    const CommandOutcome again = registry.invoke("ui.tiles.undock", JSONObject{{"tile", "topo"}});
    MNE_VERIFY(!again.has_value());
    MNE_COMPARE(again.error().code, std::string("already_undocked"));
    host.user_closes(host.detached_tile_window("topo"));
    host.run_posted();
    MNE_VERIFY(m_window->workspace().layout().contains("topo") && host.windows.empty());
    MNE_VERIFY(m_window->window_layout().undock("topo"));
    const CommandOutcome docked = registry.invoke("ui.tiles.dock", JSONObject{{"tile", "topo"}});
    MNE_VERIFY(docked.has_value() && !(*docked)["undocked"].to_bool() && host.windows.empty());
    MNE_VERIFY(m_window->workspace().layout().contains("topo"));
}

//=============================================================================================================

void TestScanWindow::changesANodeParameterFromItsPanel()
{
    if (!m_window || m_window->step() != "record") {
        MNE_SKIP("no running setup");
    }
    // The averaging node's panel in the inspector, generated from its registry entries
    FormView* panel = nullptr;
    MNE_VERIFY(pump(
        *m_window,
        [&]() {
            for (const InspectorSection& section : m_window->shell().inspector_sections()) {
                if (section.id == "average") {
                    panel = dynamic_cast<FormView*>(section.client);
                }
            }
            return panel != nullptr && panel->form().field("pipeline/average/averages") != nullptr;
        },
        20s));
    MNE_VERIFY(panel->form().set_value("pipeline/average/averages", SettingValue(37)));
    // The change goes to the service as a command and is applied by the graph
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->link().call_now("pipeline/average/averages")->to_object()["value"].to_integer(0) == 37; }, 20s));
    // A change by another client reaches the panel through the event log
    MNE_VERIFY(m_window->link().call_now("pipeline/average/averages", JSONObject{{"value", 52}}).has_value());
    MNE_VERIFY(pump(
        *m_window,
        [&]() {
            const std::optional<SettingValue> value = panel->form().value("pipeline/average/averages");
            return value && std::get<int>(*value) == 52;
        },
        20s));
}

//=============================================================================================================

void TestScanWindow::usesTheServicesOfItsHost()
{
    if (!m_window || m_window->inspect()["setup"].to_string().empty()) {
        MNE_SKIP("no setup");
    }
    ServiceSurface host;
    m_window->root().attach(&host);
    const auto key = [](char32_t character, Modifier modifiers) {
        KeyEvent event;
        event.key = Key::Character;
        event.character = character;
        event.modifiers = modifiers;
        return event;
    };

    // The palette takes input methods and the clipboard
    m_window->shell().open_palette();
    MNE_VERIFY(host.text_input);
    host.clipboard = "spectrum\nsecond line";
    MNE_VERIFY(m_window->root().handle_key(key(U'V', Modifier::Meta)));
    MNE_COMPARE(m_window->shell().palette().query(), std::string("spectrum"));
    TextEditingEvent composing;
    composing.text = "\xE3\x81\x8B";
    MNE_VERIFY(m_window->root().handle_text_editing(composing));
    MNE_COMPARE(m_window->shell().palette().composition(), composing.text);
    KeyEvent escape;
    escape.key = Key::Escape;
    m_window->root().handle_key(escape);
    MNE_VERIFY(!m_window->shell().palette().is_open());
    MNE_VERIFY(!host.text_input);

    // Save as and open through the host's file dialogs
    const std::filesystem::path saved = m_dir.path() / "saved_from_window.mna";
    host.answer = saved.string();
    m_window->trigger("file.save_as");
    MNE_VERIFY(pump(*m_window, [&]() { return std::filesystem::exists(saved); }, 30s));
    MNE_COMPARE(host.requests.back().kind, FileDialogRequest::Kind::Save);
    MNE_COMPARE(host.requests.back().filters.front().pattern, std::string("mna"));
    m_window->trigger("file.open");
    MNE_COMPARE(host.requests.back().kind, FileDialogRequest::Kind::Open);
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->inspect()["project"].to_string().ends_with("saved_from_window.mna"); }, 60s));
    host.answer.clear();
    const std::size_t before = host.requests.size();
    m_window->trigger("file.open"); // cancelled: nothing happens
    MNE_COMPARE(host.requests.size(), before + 1);

    // A file of a preset is browsed with the dialog; a text field pastes and composes
    m_window->trigger("preset.select.fiff_replay");
    const WorkbenchTile* tile = m_window->workspace().tile("preset");
    MNE_VERIFY(tile != nullptr);
    auto* form = dynamic_cast<FormView*>(tile->client);
    MNE_VERIFY(form != nullptr);
    form->attach(&host);
    form->resize(RenderSurfaceSize{560, 400, 560, 400, 1.0});
    const std::optional<Rect> browse = form->editor_rect("file", FormView::Part::Browse);
    MNE_VERIFY(browse.has_value());
    host.answer = "/data/run_01_raw.fif";
    PointerEvent press;
    press.type = PointerEvent::Type::Press;
    press.button = MouseButton::Left;
    press.x = browse->center().x;
    press.y = browse->center().y;
    MNE_VERIFY(form->handle_pointer(press));
    PointerEvent release = press;
    release.type = PointerEvent::Type::Release;
    MNE_VERIFY(form->handle_pointer(release));
    MNE_COMPARE(host.requests.back().kind, FileDialogRequest::Kind::Open);
    MNE_COMPARE(host.requests.back().filters.front().pattern, std::string("fif;fiff"));
    MNE_COMPARE(form->form().get<std::string>("file"), std::string("/data/run_01_raw.fif"));
    // Typing into the field: input methods on, a paste appends, a composition is shown until committed
    const std::optional<Rect> field = form->editor_rect("file");
    press.x = field->x + 20.0;
    press.y = field->center().y;
    MNE_VERIFY(form->handle_pointer(press));
    MNE_VERIFY(host.text_input);
    host.clipboard = "_tsss";
    MNE_VERIFY(form->handle_key(key(U'V', Modifier::Ctrl)));
    MNE_VERIFY(form->handle_text_editing(composing));
    MNE_VERIFY(form->handle_key(key(U'C', Modifier::Ctrl)));
    MNE_COMPARE(host.clipboard, std::string("/data/run_01_raw.fif_tsss"));
    KeyEvent enter;
    enter.key = Key::Return;
    MNE_VERIFY(form->handle_key(enter));
    MNE_VERIFY(!host.text_input);
    MNE_COMPARE(form->form().get<std::string>("file"), std::string("/data/run_01_raw.fif_tsss"));
    form->attach(nullptr);
    m_window->root().attach(nullptr);
    m_window->trigger("step.record");
}

//=============================================================================================================

void TestScanWindow::answersOnItsControlEndpoint()
{
    if (!m_window || m_window->endpoint() == nullptr) {
        MNE_SKIP("no window");
    }
    const ApplicationInstance instance = m_window->endpoint()->instance();
    MNE_VERIFY(std::ranges::any_of(find_instances(ScanWindow::kEndpointApplication), [&](const ApplicationInstance& i) { return i.pid == instance.pid; }));
    auto operatorClient = ControlClient::connect(instance, "test operator", ControlClientKind::Operator);
    MNE_VERIFY(operatorClient.has_value());
    const CommandOutcome inspected = call_while_pumping(*m_window, [&]() { return (*operatorClient)->call("ui.inspect"); });
    MNE_VERIFY(inspected.has_value());
    MNE_COMPARE(inspected->to_object()["step"].to_string(), std::string_view(m_window->step()));
    const CommandOutcome shot = call_while_pumping(*m_window, [&]() {
        // A whole window in software takes long on a loaded machine (the gate runs every test at once)
        return (*operatorClient)->call("ui.screenshot", JSONObject{{"width", 640}, {"height", 400}, {"theme", "dark"}}, 120s);
    });
    MNE_VERIFY2(shot.has_value(), shot.has_value() ? "" : (shot.error().code + ": " + shot.error().message).c_str());
    const std::optional<std::vector<std::byte>> png = from_base64(shot->to_object()["png"].to_string());
    MNE_VERIFY(png.has_value());
    const auto decoded = RasterImage::decode_png(std::span(reinterpret_cast<const std::uint8_t*>(png->data()), png->size())); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes
    MNE_VERIFY(decoded.has_value());
    MNE_COMPARE(decoded->width(), 640);
    MNE_COMPARE(decoded->height(), 400);
    MNE_VERIFY(!m_window->theme().is_dark); // the screenshot's theme does not stay
    const std::string file = mne::utf8_from_path(m_dir.file_path("tile.png"));
    MNE_VERIFY(call_while_pumping(*m_window, [&]() { return (*operatorClient)->call("ui.screenshot", JSONObject{{"tile", "unknown"}}); }).has_value() == false);
    MNE_VERIFY(call_while_pumping(*m_window, [&]() { return (*operatorClient)->call("ui.screenshot", JSONObject{{"file", file}, {"width", 320}, {"height", 200}}, 120s); }).has_value());
    MNE_VERIFY(std::filesystem::exists(file));
    MNE_VERIFY(call_while_pumping(*m_window, [&]() { return (*operatorClient)->call("ui.commands"); })->to_object()["commands"].to_array().size() > 20);

    // An agent observes until the operator grants it to act
    auto agent = ControlClient::connect(instance, "test agent", ControlClientKind::Agent);
    MNE_VERIFY(agent.has_value());
    MNE_VERIFY(call_while_pumping(*m_window, [&]() { return (*agent)->call("ui.inspect"); }).has_value());
    const CommandOutcome refused = call_while_pumping(*m_window, [&]() { return (*agent)->call("ui.invoke", JSONObject{{"command", "theme.toggle"}}); });
    MNE_VERIFY(!refused.has_value());
    m_window->trigger("agent.grant");
    MNE_COMPARE(m_window->inspect()["dialog"]["id"].to_string(), std::string_view("grant"));
    m_window->trigger("dialog.confirm.grant"); // refused until the operator ticked the acknowledgement
    MNE_VERIFY(!m_window->inspect()["agents_may_act"].to_bool());
    m_window->trigger("dialog.acknowledge.grant");
    m_window->trigger("dialog.confirm.grant");
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->inspect()["agents_may_act"].to_bool(); }, 20s));
    const CommandOutcome invoked = call_while_pumping(*m_window, [&]() { return (*agent)->call("ui.invoke", JSONObject{{"command", "theme.toggle"}}); });
    MNE_VERIFY2(invoked.has_value(), invoked ? "" : invoked.error().message.c_str());
    MNE_VERIFY(m_window->theme().is_dark);
    // The grant stays the operator's: no dialog, acknowledgement or revoke of it through the window for an agent
    for (const char* consent : {"agent.grant", "dialog.acknowledge.grant", "dialog.alternative.grant", "agent.revoke"}) {
        const CommandOutcome own = call_while_pumping(*m_window, [&]() { return (*agent)->call("ui.invoke", JSONObject{{"command", consent}}); });
        MNE_VERIFY2(!own && own.error().code == "forbidden", consent);
    }
    MNE_VERIFY(m_window->inspect()["agents_may_act"].to_bool() && !m_window->inspect()["agents_remembered"].to_bool());
    // So are the recording folder and the stimulation protocols with their limits (D67): neither the service's commands
    // nor the dialog through the window, nor the fields of the Settings
    for (const char* consent : {"recording.folder.set", "stimulation.confirm", "stimulation.reject", "dialog.confirm.stimulation", "dialog.cancel.stimulation",
                                "dialog.alternative.stimulation"}) {
        const CommandOutcome own = call_while_pumping(*m_window, [&]() { return (*agent)->call("ui.invoke", JSONObject{{"command", consent}}); });
        MNE_VERIFY2(!own && own.error().code == "forbidden", consent);
    }
    m_window->trigger("rail.settings");
    for (const auto& [key, value] : std::vector<std::pair<std::string, JSONValue>>{{"stim_max_rate", JSONValue(500.0)}, {"stim_max_intensity", JSONValue(50.0)}, {"recording_folder", JSONValue("/")}, {"agents_always", JSONValue(true)}}) {
        const CommandOutcome set = call_while_pumping(*m_window, [&]() {
            return (*agent)->call("ui.controls.set", JSONObject{{"surface", "panel:settings"}, {"control", key}, {"value", value}});
        });
        MNE_VERIFY2(!set && set.error().code == "forbidden", key.c_str());
    }
    MNE_COMPARE(m_window->settings_form().get<double>("stim_max_rate"), 10.0);
    MNE_VERIFY(call_while_pumping(*m_window, [&]() {
        return (*agent)->call("ui.controls.set", JSONObject{{"surface", "panel:settings"}, {"control", "theme"}, {"value", "dark"}});
    })); // the window's own settings stay the agent's to change
    // The operator's Settings remember the grant for every new service, and forget it, without changing this session
    m_window->settings_form().set_value("agents_always", true);
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->inspect()["agents_remembered"].to_bool() && read_remembered_grant(user_settings_file(), "mne_scan"); }, 20s));
    // The window's endpoint follows the service's grant, under the service's name
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->endpoint()->server()->agent_grant().remembered; }, 20s));
    MNE_VERIFY(!read_remembered_grant(user_settings_file(), ScanWindow::kEndpointApplication));
    // A command of the service run through the window counts with the service's effects: measuring impedances stimulates
    const std::optional<std::uint32_t> impedances = m_window->command_effects("device.impedances");
    MNE_VERIFY(impedances && (*impedances & EffectStimulate) != 0U);
    MNE_VERIFY(!m_window->command_effects("theme.toggle"));
    m_window->settings_form().set_value("agents_always", false);
    MNE_VERIFY(pump(*m_window, [&]() { return !m_window->inspect()["agents_remembered"].to_bool() && !read_remembered_grant(user_settings_file(), "mne_scan"); }, 20s));
    MNE_VERIFY(pump(*m_window, [&]() { return !m_window->endpoint()->server()->agent_grant().remembered; }, 20s));
    MNE_VERIFY(m_window->inspect()["agents_may_act"].to_bool());
    // A command neither the window nor the service knows is refused (it was reported as run)
    const CommandOutcome unknown = call_while_pumping(*m_window, [&]() { return (*agent)->call("ui.invoke", JSONObject{{"command", "theme.toggel"}}); });
    MNE_VERIFY(!unknown && unknown.error().code == "unknown_command");
    MNE_VERIFY(m_window->theme().is_dark);
    m_window->trigger("theme.toggle");
    m_window->trigger("agent.revoke");
    MNE_VERIFY(pump(*m_window, [&]() { return !m_window->inspect()["agents_may_act"].to_bool(); }, 20s));
}

//=============================================================================================================

void TestScanWindow::recordsReviewsAndAsksBeforeClosing()
{
    if (!m_window || m_window->step() != "record") {
        MNE_SKIP("no running setup");
    }
    m_window->trigger("record.toggle");
    const bool recording = pump(*m_window, [&]() { return m_window->status()["recording"]["state"].to_string() == "recording"; }, 30s);
    // What the window knows when the recording does not start (seen once on Windows CI)
    MNE_VERIFY2(recording, recording ? "" : JSONDocument(m_window->status()).to_json(JSONDocument::Compact).substr(0, 3000).c_str());
    MNE_COMPARE(m_window->shell().recording(), RecordingState::Recording);
    // Without a digitization and a head position the recording is made and says so (D36, D59)
    const std::vector<std::string> toasts = m_window->shell().toasts();
    MNE_VERIFY(std::ranges::find(toasts, std::string("digitization")) != toasts.end());
    m_window->trigger("marker.add.1");
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->status()["recording"]["samples"].to_integer(0) > 1200; }, 30s));
    // Closing the window while recording asks; the window stays
    MNE_VERIFY(!m_window->request_close());
    MNE_COMPARE(m_window->inspect()["dialog"]["id"].to_string(), std::string_view("close_keep"));
    m_window->shell().close_dialog();
    // Stopping asks for confirmation, then the Review step shows the file
    m_window->trigger("record.stop");
    MNE_COMPARE(m_window->inspect()["dialog"]["id"].to_string(), std::string_view("stop"));
    m_window->trigger("dialog.confirm.stop");
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->step() == "review" && !tile_of(m_window->inspect(), "review").empty(); }, 30s));
    const std::optional<Image> review = m_window->screenshot("review", 800, 500, 1.0);
    MNE_VERIFY(review.has_value() && drawn(*review));
    MNE_VERIFY(m_window->request_close()); // nothing records now
    // Close while recording again, and choose to stop: the host is asked to close once the recording stopped
    m_window->trigger("step.record");
    m_window->trigger("record.toggle");
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->status()["recording"]["state"].to_string() == "recording"; }, 30s));
    MNE_VERIFY(!m_window->request_close());
    m_window->trigger("dialog.cancel.close_keep");
    MNE_VERIFY(pump(*m_window, [&]() { return m_closed; }, 30s));
}

//=============================================================================================================

void TestScanWindow::writesTheScreenshotsOfTheDocumentation()
{
    const char* dir = std::getenv("MNE_SCAN_SCREENSHOT_DIR"); // NOLINT(concurrency-mt-unsafe): read-only
    if (!m_window || dir == nullptr || *dir == '\0') {
        MNE_SKIP("set MNE_SCAN_SCREENSHOT_DIR to write the screenshots of the documentation");
    }
    const std::filesystem::path out(dir);
    std::filesystem::create_directories(out);
    for (const std::string step : {"session", "devices", "check", "record", "review"}) {
        if (step == "review") {
            // A recording of a few seconds to review
            m_window->trigger("record.toggle");
            MNE_VERIFY(pump(*m_window, [&]() { return m_window->status()["recording"]["samples"].to_integer(0) > 3000; }, 30s));
            m_window->trigger("record.stop");
            m_window->trigger("dialog.confirm.stop");
            MNE_VERIFY(pump(*m_window, [&]() { return m_window->step() == "review" && !tile_of(m_window->inspect(), "review").empty(); }, 30s));
        }
        m_window->trigger("step." + step);
        if (step == "record") {
            m_window->trigger("layout.reset"); // the modality's layout, not the one the tests changed
        }
        pump(*m_window, []() { return false; }, step == "record" || step == "check" ? 3000ms : 500ms);
        dismiss_toasts(*m_window);
        for (const bool dark : {false, true}) {
            m_window->set_dark(dark);
            for (const auto& [width, height] : {std::pair{1280, 800}, std::pair{1920, 1200}}) {
                for (const double ratio : {1.0, 2.0}) {
                    const std::optional<Image> image = m_window->screenshot({}, width, height, ratio);
                    MNE_VERIFY(image.has_value());
                    const std::vector<std::uint8_t> png = png_of(*image, "MNE Scan");
                    const std::filesystem::path file = out / std::format("scan_{}_{}_{}x{}@{:.0f}x.png", step, dark ? "dark" : "light", width, height, ratio);
                    std::FILE* f = std::fopen(file.string().c_str(), "wb"); // NOLINT(cppcoreguidelines-owning-memory): closed below
                    MNE_VERIFY(f != nullptr);
                    std::fwrite(png.data(), 1, png.size(), f);
                    std::fclose(f);
                }
            }
        }
        m_window->set_dark(false);
    }
    // The Pipeline rail with the nodes of the setup, beside the recording
    m_window->trigger("step.record");
    m_window->trigger("rail.pipeline");
    pump(*m_window, []() { return false; }, 1000ms);
    dismiss_toasts(*m_window);
    for (const double ratio : {1.0, 2.0}) {
        const std::optional<Image> image = m_window->screenshot({}, 1280, 800, ratio);
        MNE_VERIFY(image.has_value());
        const std::vector<std::uint8_t> png = png_of(*image, "MNE Scan");
        std::FILE* f = std::fopen((out / std::format("scan_pipeline_light_1280x800@{:.0f}x.png", ratio)).string().c_str(), "wb"); // NOLINT(cppcoreguidelines-owning-memory): closed below
        MNE_VERIFY(f != nullptr);
        std::fwrite(png.data(), 1, png.size(), f);
        std::fclose(f);
    }
}

//=============================================================================================================

void TestScanWindow::showsEveryModality()
{
    if (!m_window) {
        MNE_SKIP("no window");
    }
    const char* dir = std::getenv("MNE_SCAN_SCREENSHOT_DIR"); // NOLINT(concurrency-mt-unsafe): read-only
    struct Modality
    {
        std::string preset;
        std::string setup;
        std::string modality;
        std::vector<std::string> tiles;
    };
    const std::vector<Modality> modalities = {{"synthetic_fnirs", "scan_fnirs.mna", "fnirs", {"optodes", "hb", "block"}},
                                              {"synthetic_fus", "scan_fus.mna", "fus", {"doppler"}},
                                              {"blochsim", "scan_mri.mna", "mri", {"kspace", "image", "raw", "loop"}},
                                              {"rtfmri_simulated", "scan_rtfmri.mna", "rtfmri", {"axial", "sagittal", "coronal"}}};
    for (const Modality& modality : modalities) {
        // The preset is chosen and connected in the Devices step, then recorded with the layout of its modality
        m_window->trigger("preset.select." + modality.preset);
        MNE_COMPARE(m_window->step(), std::string("devices"));
        m_window->trigger("device.connect");
        MNE_VERIFY2(pump(
                        *m_window,
                        [&]() {
                            const JSONObject inspected = m_window->inspect();
                            return inspected["project"].to_string().ends_with(modality.setup) && inspected["state"].to_string() == "ready";
                        },
                        60s),
                    (modality.preset + ": " + JSONDocument(m_window->inspect()).to_json(JSONDocument::Compact).substr(0, 1500)).c_str());
        m_window->trigger("step.record");
        MNE_VERIFY2(pump(
                        *m_window,
                        [&]() {
                            const JSONObject inspected = m_window->inspect();
                            return m_window->modality() == modality.modality &&
                                std::ranges::all_of(modality.tiles, [&](const std::string& tile) { return tile_of(inspected, tile).contains("view"); });
                        },
                        60s),
                    (modality.preset + ": " + JSONDocument(m_window->inspect()["tiles"].to_array()).to_json(JSONDocument::Compact).substr(0, 1500)).c_str());
        pump(*m_window, []() { return false; }, 3000ms);
        for (const auto& [width, height] : {std::pair{1280, 800}, std::pair{1024, 640}}) {
            const std::string problems = header_problems(*m_window, width, height);
            MNE_VERIFY2(problems.empty(), problems.c_str());
        }
        const std::optional<Image> image = m_window->screenshot(modality.tiles.front(), 640, 480, 1.0);
        MNE_VERIFY(image.has_value());
        MNE_VERIFY2(drawn(*image), modality.preset.c_str());
        if (dir == nullptr || *dir == '\0') {
            continue;
        }
        if (modality.modality == "rtfmri") {
            // The documentation shows the activation of the first task block (20 s rest, then the BOLD response)
            pump(*m_window, [&]() { return m_window->view("axial")->inspect()["peak_z"].to_double(0.0) > 6.0; }, 90s);
        }
        const std::filesystem::path out(dir);
        std::filesystem::create_directories(out);
        dismiss_toasts(*m_window);
        for (const bool dark : {false, true}) {
            m_window->set_dark(dark);
            for (const auto& [width, height] : {std::pair{1280, 800}, std::pair{1920, 1200}}) {
                const std::optional<Image> shot = m_window->screenshot({}, width, height, 1.0);
                MNE_VERIFY(shot.has_value());
                const std::vector<std::uint8_t> png = png_of(*shot, "MNE Scan");
                const std::filesystem::path file = out / std::format("scan_{}_{}_{}x{}.png", modality.modality, dark ? "dark" : "light", width, height);
                std::FILE* f = std::fopen(file.string().c_str(), "wb"); // NOLINT(cppcoreguidelines-owning-memory): closed below
                MNE_VERIFY(f != nullptr);
                std::fwrite(png.data(), 1, png.size(), f);
                std::fclose(f);
            }
        }
        m_window->set_dark(false);
    }
}

//=============================================================================================================

void TestScanWindow::showsTheTaskBlocksOfFNIRSAndFUS()
{
    if (!m_window) {
        MNE_SKIP("no service");
    }
    // The fNIRS and fUS setups with task blocks of 2 s at four times real time, opened through the host's file dialog
    ServiceSurface host;
    m_window->root().attach(&host);
    // The window lets go of the host however the test ends
    const auto detach = [](ScanWindow* window) {
        window->root().attach(nullptr);
    };
    const std::unique_ptr<ScanWindow, decltype(detach)> attached(m_window.get(), detach);
    struct Case
    {
        std::string setup;
        std::string from;
        std::string to;
        std::string modality;
        std::string tile;
    };
    const std::vector<Case> cases = {{"scan_fnirs.mna", "task_block=15&realtime=1", "task_block=2&realtime=1&speed=4", "fnirs", "block"},
                                     {"scan_fus.mna", "fus=64&design=blocks&task_block=10&realtime=1", "fus=24&design=blocks&task_block=2&realtime=1&speed=4", "fus", "doppler"}};
    for (const Case& c : cases) {
        std::ifstream in(here() / ".." / "resources" / "mne_scan" / "setups" / c.setup);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::size_t at = text.find(c.from);
        MNE_VERIFY2(at != std::string::npos, c.setup.c_str());
        text.replace(at, c.from.size(), c.to);
        const std::filesystem::path file = m_dir.path() / ("blocks_" + c.setup);
        std::ofstream(file) << text;
        host.answer = file.string();
        m_window->trigger("file.open");
        MNE_VERIFY2(pump(
                        *m_window,
                        [&]() {
                            const JSONObject inspected = m_window->inspect();
                            return inspected["project"].to_string().ends_with("blocks_" + c.setup) && m_window->modality() == c.modality &&
                                inspected["state"].to_string() == "running" && tile_of(inspected, c.tile).contains("view");
                        },
                        90s),
                    (c.setup + ": " + JSONDocument(m_window->inspect()).to_json(JSONDocument::Compact).substr(0, 1500)).c_str());
        // The task blocks reach the event strip as boxes, as the triggers of a stimulus channel do
        MNE_VERIFY2(pump(*m_window, [&]() { return m_window->inspect()["strip"]["blocks"].to_integer(0) >= 2; }, 60s), (c.setup + ": " + JSONDocument(m_window->inspect()["strip"].to_object()).to_json(JSONDocument::Compact)).c_str());
        MNE_VERIFY2(m_window->inspect()["strip"]["summary"].to_string().ends_with("blocks \xC2\xB7 0 markers in the last minute"),
                    std::string(m_window->inspect()["strip"]["summary"].to_string()).c_str());
        if (c.modality == "fnirs") {
            // The block average fills after the first block and its recovery (2 s of rest, 2 s of task, 10 s after)
            MNE_VERIFY2(pump(*m_window, [&]() { return tile_of(m_window->inspect(), "block")["view"]["blocks"].to_integer(0) >= 1; }, 60s), JSONDocument(tile_of(m_window->inspect(), "block")).to_json(JSONDocument::Compact).c_str());
        }
        const std::string problems = header_problems(*m_window, 1024, 640);
        MNE_VERIFY2(problems.empty(), problems.c_str());
    }
    host.answer.clear();
    m_window->trigger("scan.stop");
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->inspect()["state"].to_string() != "running"; }, 30s));
}

//=============================================================================================================

void TestScanWindow::digitizesTheHeadInItsStep()
{
    if (!m_window) {
        MNE_SKIP("no window");
    }
    if (!std::filesystem::exists(here() / ".." / "resources" / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "test_hpiFit_raw.fif")) {
        MNE_SKIP("mne-cpp-test-data is missing");
    }
    // The cHPI example, its head digitized by the simulated stylus between Devices and Check (D59); loaded from a
    // stopped service, which the window knows before it loads the example
    static_cast<void>(m_window->link().call_now("scan.stop"));
    pump(*m_window, [&]() { return m_window->inspect()["state"].to_string() != "running"; }, 10s);
    m_window->trigger("example.scan_hpi");
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->step() == "record" && m_window->modality() == "hpi" && m_window->inspect()["state"].to_string() == "running"; }, 90s));
    m_window->trigger("step.digitize");
    MNE_COMPARE(m_window->step(), std::string("digitize"));
    MNE_VERIFY(tile_of(m_window->inspect(), "digitize_head").contains("view"));
    MNE_VERIFY(!tile_of(m_window->inspect(), "digitize_points").empty());
    const auto digitized = [&]() {
        return m_window->inspect()["digitize"].to_object();
    };
    m_window->trigger("digitize.action.connect_simulated");
    MNE_VERIFY(pump(*m_window, [&]() { return digitized()["device"].to_string() == "simulated" && digitized()["montage_electrodes"].to_integer(-1) == 0; }, 30s));
    m_window->trigger("digitize.action.take");
    MNE_VERIFY(pump(*m_window, [&]() { return digitized()["points"].to_integer(0) == 1; }, 30s));
    // A point clicked in the list is taken again
    m_window->trigger("digitize.select.LPA");
    MNE_COMPARE(digitized()["selected"].to_std_string(), std::string("LPA"));
    m_window->trigger("digitize.action.repeat");
    MNE_VERIFY(pump(*m_window, [&]() { return digitized()["next"].to_string() == "LPA"; }, 30s));
    m_window->trigger("digitize.select.LPA");
    MNE_VERIFY(digitized()["selected"].to_string().empty());
    m_window->trigger("digitize.action.take_all");
    MNE_VERIFY(pump(*m_window, [&]() { return digitized()["complete"].to_bool(); }, 30s));
    MNE_COMPARE(digitized()["points"].to_integer(), std::int64_t(178));
    m_window->trigger("digitize.action.verify");
    // The helmet around the head where the fit with the digitized coils puts it
    MNE_VERIFY(pump(*m_window, [&]() { return digitized()["helmet"].to_bool(); }, 60s));
    const JSONObject helmet = digitized()["scene"]["helmet"].to_object();
    MNE_COMPARE(helmet["system"].to_std_string(), std::string("306m"));
    MNE_VERIFY(helmet["top_mm"].to_double() > 100.0); // above the vertex of the head
    const std::optional<Image> head = m_window->screenshot("digitize_head", 640, 480, 1.0);
    MNE_VERIFY(head.has_value() && drawn(*head));
    m_window->set_dark(true);
    MNE_VERIFY(m_window->screenshot("digitize_points", 640, 480, 1.0).has_value());
    m_window->set_dark(false);
    // The inspector: the digitization and the digitizer with its actions
    std::vector<std::string> sections;
    for (const InspectorSection& section : m_window->shell().inspector_sections()) {
        sections.push_back(section.id);
    }
    MNE_COMPARE(sections, (std::vector<std::string>{"digitization", "digitizer"}));
    // A check that finds the head shape points off the sphere lists them in the inspector
    MNE_VERIFY(m_window->link().call_now("digitize.thresholds", JSONObject{{"head_shape_mm", 0.5}}));
    MNE_VERIFY(pump(
        *m_window,
        [&]() {
            const std::vector<InspectorSection> shown = m_window->shell().inspector_sections();
            return !shown.empty() && std::ranges::any_of(shown.front().rows, [](const InspectorRow& row) { return row.severity == StatusSeverity::Warning; });
        },
        30s));
    MNE_VERIFY(m_window->link().call_now("digitize.thresholds", JSONObject{{"head_shape_mm", 40.0}}));
    m_window->trigger("digitize.select.HPI 2");
    m_window->trigger("digitize.action.remove");
    MNE_VERIFY(pump(*m_window, [&]() { return digitized()["next"].to_string() == "HPI 2"; }, 30s));
    m_window->trigger("digitize.action.take");
    MNE_VERIFY(pump(*m_window, [&]() { return digitized()["complete"].to_bool(); }, 30s));
    m_window->trigger("digitize.action.save");
    MNE_VERIFY(!m_window->shell().inspector_sections().empty());
    m_window->trigger("step.digitize");
    m_window->trigger("digitize.action.load");
    m_window->trigger("step.digitize");
    m_window->trigger("digitize.action.disconnect");
    MNE_VERIFY(pump(*m_window, [&]() { return digitized()["device"].to_string().empty(); }, 30s));
    m_window->trigger("digitize.action.connect_polhemus"); // no Fastrak here: a toast says so
    m_window->trigger("digitize.action.check");
    MNE_COMPARE(m_window->step(), std::string("check"));
}

//=============================================================================================================

void TestScanWindow::showsTheSourceEstimateOnTheCortex()
{
    if (!m_window) {
        MNE_SKIP("no window");
    }
    const std::filesystem::path data = sample_data();
    if (data.empty() || !std::filesystem::exists(data / "MEG" / "sample" / "sample_audvis-meg-oct-6-fwd.fif")) {
        MNE_SKIP("the forward solution of MNE-sample-data is missing");
    }
    // The dSPM example: the MEG layout with the cortex next to the field map
    m_window->trigger("example.scan_dspm");
    MNE_VERIFY2(pump(
                    *m_window,
                    [&]() {
                        const JSONObject inspected = m_window->inspect();
                        return m_window->modality() == "meg" && tile_of(inspected, "sources").contains("view") && inspected["state"].to_string() == "running";
                    },
                    90s),
                JSONDocument(m_window->inspect()).to_json(JSONDocument::Compact).substr(0, 1500).c_str());
    auto* sources = dynamic_cast<ScanSourceView*>(m_window->view("sources"));
    MNE_VERIFY(sources != nullptr);
    // The source space of the forward solution, on the inflated cortex of the subject, then a first estimate
    MNE_VERIFY(pump(*m_window, [&]() { return sources->has_source_space(); }, 60s));
    MNE_VERIFY2(sources->inspect()["subject"].to_string() == "sample", JSONDocument(sources->inspect()).to_json(JSONDocument::Compact).c_str());
    MNE_VERIFY(sources->inspect()["sources"].to_integer() > 7000);
    MNE_VERIFY(sources->inflated());
    MNE_VERIFY2(pump(*m_window, [&]() { return sources->peak() > 0.0; }, 90s), JSONDocument(sources->inspect()).to_json(JSONDocument::Compact).c_str());
    MNE_VERIFY(sources->active_vertices() > 0);
    const std::optional<Image> image = m_window->screenshot("sources", 640, 480, 1.0);
    MNE_VERIFY(image.has_value());
    MNE_VERIFY(drawn(*image));

    // The side switches through the tile's views; a drag turns the brain
    m_window->workspace().callbacks().view_kind_changed("sources", 2);
    MNE_COMPARE(sources->side(), ScanSourceView::Side::Top);
    PointerEvent press;
    press.type = PointerEvent::Type::Press;
    press.button = MouseButton::Left;
    press.x = 100;
    press.y = 100;
    MNE_VERIFY(sources->handle_pointer(press));
    PointerEvent move = press;
    move.type = PointerEvent::Type::Move;
    move.x = 160;
    MNE_VERIFY(sources->handle_pointer(move));
    WheelEvent wheel;
    wheel.angle_delta_y = 120.0;
    MNE_VERIFY(sources->handle_wheel(wheel));
    MNE_VERIFY(!sources->tooltip(10, 10).empty());

    const char* dir = std::getenv("MNE_SCAN_SCREENSHOT_DIR"); // NOLINT(concurrency-mt-unsafe): read-only
    if (dir != nullptr && *dir != '\0') {
        const std::filesystem::path out(dir);
        std::filesystem::create_directories(out);
        for (int side = 0; side < 4; ++side) {
            m_window->workspace().callbacks().view_kind_changed("sources", side);
            const std::optional<Image> tile = m_window->screenshot("sources", 640, 480, 2.0);
            MNE_VERIFY(tile.has_value());
            const std::vector<std::uint8_t> png = png_of(*tile, "MNE Scan");
            std::FILE* f = std::fopen((out / std::format("scan_sources_tile_{}.png", side)).string().c_str(), "wb"); // NOLINT(cppcoreguidelines-owning-memory): closed below
            MNE_VERIFY(f != nullptr);
            std::fwrite(png.data(), 1, png.size(), f);
            std::fclose(f);
        }
        m_window->workspace().callbacks().view_kind_changed("sources", 0);
        dismiss_toasts(*m_window);
        for (const bool dark : {false, true}) {
            m_window->set_dark(dark);
            pump(*m_window, []() { return false; }, 500ms);
            for (const auto& [width, height] : {std::pair{1280, 800}, std::pair{1920, 1200}}) {
                for (const double ratio : {1.0, 2.0}) {
                    const std::optional<Image> shot = m_window->screenshot({}, width, height, ratio);
                    MNE_VERIFY(shot.has_value());
                    const std::vector<std::uint8_t> png = png_of(*shot, "MNE Scan");
                    const std::filesystem::path file = out / std::format("scan_sources_{}_{}x{}@{:.0f}x.png", dark ? "dark" : "light", width, height, ratio);
                    std::FILE* f = std::fopen(file.string().c_str(), "wb"); // NOLINT(cppcoreguidelines-owning-memory): closed below
                    MNE_VERIFY(f != nullptr);
                    std::fwrite(png.data(), 1, png.size(), f);
                    std::fclose(f);
                }
            }
        }
        m_window->set_dark(false);
    }
    m_window->trigger("scan.stop");
}

//=============================================================================================================

void TestScanWindow::keepsTheResultsOfAFinishedRun()
{
    if (!m_window) {
        MNE_SKIP("no window");
    }
    const std::filesystem::path raw = here() / ".." / "resources" / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
    if (!std::filesystem::exists(raw)) {
        MNE_SKIP("mne-cpp-test-data is missing");
    }
    // An agent replays a short recording to its end, as the workflow scenarios do, and the window learns that it ended
    static_cast<void>(m_window->link().call_now("scan.stop"));
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->inspect()["state"].to_string() != "running"; }, 30s));
    const std::filesystem::path setup = here() / ".." / "resources" / "mne_scan" / "setups" / "mna_scan_auditory.mna";
    const std::string uri = "fiff://" + std::filesystem::absolute(raw).lexically_normal().generic_string() + "?realtime=0";
    const CommandOutcome loaded = m_window->link().call_now("setup.load", JSONObject{{"file", mne::utf8_from_path(setup)}, {"uri", uri}});
    MNE_VERIFY2(loaded.has_value(), loaded ? "" : loaded.error().message.c_str());
    MNE_VERIFY(m_window->link().call_now("scan.start").has_value());
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->link().call_now("scan.status")->to_object()["state"].to_string() == "stopped"; }, 120s));
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->inspect()["state"].to_string() == "stopped"; }, 30s));
    const JSONObject run = m_window->link().call_now("scan.status")->to_object()["run"].to_object();
    MNE_VERIFY(run["samples"].to_integer(0) > 0);
    const JSONObject averages = m_window->link().call_now("observe.result", JSONObject{{"node", "average"}, {"name", "evoked"}})->to_object();
    MNE_VERIFY(averages.contains("summary"));
    const std::int64_t last = m_window->link().call_now("observe.events", JSONObject{{"after", 0}, {"limit", 1}})->to_object()["last"].to_integer(0);

    // Going to the Check and Record steps shows them; it does not start the setup again, which would replace them
    for (const std::string step : {"record", "check", "record"}) {
        m_window->trigger("step." + step);
        MNE_COMPARE(m_window->step(), step);
        pump(*m_window, []() { return false; }, 1000ms);
    }
    const JSONObject status = m_window->link().call_now("scan.status")->to_object();
    MNE_COMPARE(status["state"].to_std_string(), std::string("stopped"));
    MNE_VERIFY2(status["run"].to_object() == run, JSONDocument(status["run"].to_object()).to_json(JSONDocument::Compact).c_str());
    const JSONArray events = m_window->link().call_now("observe.events", JSONObject{{"after", last}, {"kind", "session"}})->to_object()["events"].to_array();
    for (const JSONValue& event : events) {
        MNE_VERIFY2(!event["text"].to_string().starts_with("Acquisition started") && !event["text"].to_string().starts_with("Setup "), event["text"].to_std_string().c_str());
    }
    const JSONObject kept = m_window->link().call_now("observe.result", JSONObject{{"node", "average"}, {"name", "evoked"}})->to_object();
    MNE_VERIFY2(kept == averages, JSONDocument(kept).to_json(JSONDocument::Compact).substr(0, 1500).c_str());
}

//=============================================================================================================

void TestScanWindow::cleanupTestCase()
{
    if (m_window) {
        if (!m_window->link().call_now("scan.quit")) {
            mne::Log::warning("the service did not answer scan.quit");
        }
        m_window.reset();
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

//=============================================================================================================

void TestScanWindow::measuresTheImpedancesOfTheDevice()
{
    if (!m_window) {
        MNE_SKIP("no window");
    }
    // The synthetic EEG amplifier, connected in the Devices step, measures its electrodes from the quick control of
    // the device tile: the Impedances tile lists every EEG electrode the service measured, with its value
    m_window->trigger("preset.select.synthetic");
    MNE_COMPARE(m_window->step(), std::string("devices"));
    m_window->trigger("device.connect");
    const auto connected = [&]() {
        const CommandOutcome devices = m_window->link().call_now("device.list");
        return devices && std::ranges::any_of(devices->to_object()["devices"].to_array(), [](const JSONValue& d) { return d["name"].to_string() == "synthetic"; });
    };
    MNE_VERIFY2(pump(*m_window, connected, 60s), JSONDocument(m_window->inspect()).to_json(JSONDocument::Compact).substr(0, 1500).c_str());
    // Impedances are measured while the device does not acquire
    if (m_window->link().call_now("scan.status")->to_object()["state"].to_string() == "running") {
        static_cast<void>(m_window->link().call_now("scan.stop"));
    }
    MNE_VERIFY(pump(*m_window, [&]() { return m_window->inspect()["state"].to_string() != "running"; }, 30s));
    m_window->workspace().callbacks().quick_control("device", "impedances", QuickControlAction::Trigger, 0);
    const auto events = [&]() {
        const CommandOutcome logged = m_window->link().call_now("observe.events", JSONObject{{"after", 0}});
        return logged ? JSONDocument(logged->to_object()["events"].to_array()).to_json(JSONDocument::Compact) : std::string();
    };
    MNE_VERIFY2(pump(*m_window, [&]() { return tile_of(m_window->inspect(), "impedance").contains("view"); }, 90s), (JSONDocument(m_window->inspect()["tiles"].to_array()).to_json(JSONDocument::Compact).substr(0, 800) + " " + events().substr(0, 3000)).c_str());
    const CommandOutcome measured = m_window->link().call_now("device.impedances", JSONObject{{"name", "synthetic"}});
    MNE_VERIFY(measured.has_value());
    const std::size_t electrodes = measured->to_object()["electrodes"].to_array().size();
    MNE_VERIFY(electrodes > 0);
    const JSONObject tile = tile_of(m_window->inspect(), "impedance");
    MNE_COMPARE(tile["badge"].to_std_string(), std::format("{} electrodes", electrodes));
    const std::optional<Image> image = m_window->screenshot("impedance", 640, 480, 1.0);
    MNE_VERIFY(image.has_value() && drawn(*image));
}

//=============================================================================================================

void TestScanWindow::projectsAVolumeEstimate()
{
    // A volume of 6 x 5 x 4 sources 5 mm apart, as stream.source_space publishes it (positions in m, no triangles)
    constexpr int kNx = 6;
    constexpr int kNy = 5;
    constexpr int kNz = 4;
    constexpr int kSources = kNx * kNy * kNz;
    std::vector<std::int32_t> vertices;
    std::vector<float> positions;
    for (int ix = 0; ix < kNx; ++ix) {
        for (int iy = 0; iy < kNy; ++iy) {
            for (int iz = 0; iz < kNz; ++iz) {
                vertices.push_back(static_cast<std::int32_t>(vertices.size()) * 2);
                positions.insert(positions.end(), {-0.0125f + 0.005f * static_cast<float>(ix), -0.01f + 0.005f * static_cast<float>(iy), 0.04f + 0.005f * static_cast<float>(iz)});
            }
        }
    }
    const auto bytes_of = [](const void* data, std::size_t size) {
        CborByteArray bytes(size);
        std::memcpy(bytes.data(), data, size);
        return bytes;
    };
    const auto published = [&](std::int64_t nuse, std::int64_t np, CborByteArray triangles) {
        const CborByteArray encoded = CBORValue(CBORMap{{"subject", "sample"},
                                                        {"hemispheres", CBORArray{CBORValue(CBORMap{{"hemi", std::int64_t{0}}, {"volume", true}, {"np", np}, {"nuse", nuse}, {"vertices", bytes_of(vertices.data(), vertices.size() * sizeof(std::int32_t))}, {"positions", bytes_of(positions.data(), positions.size() * sizeof(float))}, {"triangles", std::move(triangles)}})}}})
                                          .to_cbor();
        return JSONObject{{"node", "inverse"}, {"encoding", "cbor"}, {"data", to_base64(encoded)}};
    };
    const std::optional<ScanSourceSpace> decoded = decode_scan_source_space(published(kSources, 2 * kSources, {}));
    MNE_VERIFY(decoded.has_value());
    MNE_COMPARE(decoded->sources(), Eigen::Index{kSources});
    MNE_VERIFY(decoded->hemispheres.front().volume);
    MNE_COMPARE(decoded->hemispheres.front().positions(kSources - 1, 0), 0.0125f);
    // What does not describe a source space is refused: another encoding, no base64, no map, more sources than
    // vertices, a vertex beyond the full source space, a triangle beyond the vertices
    MNE_VERIFY(!decode_scan_source_space(JSONObject{{"encoding", "json"}, {"data", ""}}));
    MNE_VERIFY(!decode_scan_source_space(JSONObject{{"encoding", "cbor"}, {"data", "%%%"}}));
    MNE_VERIFY(!decode_scan_source_space(JSONObject{{"encoding", "cbor"}, {"data", to_base64(CBORValue(std::int64_t{3}).to_cbor())}}));
    MNE_VERIFY(!decode_scan_source_space(published(kSources + 1, 2 * kSources, {})));
    MNE_VERIFY(!decode_scan_source_space(published(kSources, kSources, {})));
    const std::array<std::int32_t, 3> outside{0, 1, kSources};
    MNE_VERIFY(!decode_scan_source_space(published(kSources, 2 * kSources, bytes_of(outside.data(), sizeof(outside)))));

    const Theme theme = Theme::dark();
    const FontTextMetrics metrics(FontLibrary::shared());
    ScanSourceView view(theme);
    view.set_text_metrics(&metrics);
    view.resize(RenderSurfaceSize{900, 500, 900, 500, 1.0});
    SoftwareRenderer renderer;
    renderer.set_fonts(FontLibrary::shared());
    const auto render = [&]() {
        GPUFrameTarget target;
        target.pixel_width = 900;
        target.pixel_height = 500;
        target.device_pixel_ratio = 1.0;
        const GPUFrame frame = view.frame(target);
        return renderer.render(frame, view.resources());
    };
    MNE_VERIFY(drawn(render())); // "No source space yet"
    view.set_source_space(std::make_shared<const ScanSourceSpace>(*decoded));
    MNE_VERIFY(view.volume() && view.has_source_space() && !view.inflated());
    MNE_COMPARE(view.inspect()["subject"].to_std_string(), std::string("sample"));
    MNE_VERIFY(!view.handle_pointer(PointerEvent{})); // a volume does not turn
    MNE_VERIFY(drawn(render()));                      // the grid, waiting for the first estimate

    // An estimate of an average peaking at the source of the smallest or the largest x (left, right): the hot cells
    // of the coronal and axial projections (x to the right, as their L and R say) move with it
    const auto hot_centre = [&](int peakX) {
        ScanResultData estimate;
        estimate.kind = "estimate";
        estimate.matrix.resize(kSources, 1);
        for (int ix = 0; ix < kNx; ++ix) {
            for (int iy = 0; iy < kNy; ++iy) {
                for (int iz = 0; iz < kNz; ++iz) {
                    const double d2 = (ix - peakX) * (ix - peakX) + (iy - 2) * (iy - 2) + (iz - 2) * (iz - 2);
                    estimate.matrix((ix * kNy + iy) * kNz + iz, 0) = (peakX == 0 ? -1.0 : 1.0) * std::exp(-d2 / 2.0);
                }
            }
        }
        estimate.course = Eigen::VectorXd::LinSpaced(40, 0.0, 2.0);
        estimate.largest = estimate.course * 1.5;
        estimate.scalars = JSONObject{{"nave", 55}, {"time", 0.1}, {"tmin", -0.1}, {"sfreq", 100.0}};
        view.set_estimate(estimate, "dSPM", "Auditory");
        const Image image = render();
        double sum = 0.0;
        int count = 0;
        for (int y = 0; y < image.height; ++y) {
            for (int x = 0; x < image.width; ++x) {
                const Color c = image.pixel(x, y);
                if (c.r > 150 && c.b < 90 && c.r > c.g + 40) {
                    sum += x;
                    ++count;
                }
            }
        }
        return count > 0 ? sum / count : -1.0;
    };
    const double left = hot_centre(0);
    MNE_COMPARE(view.peak(), 1.0); // the magnitude
    MNE_COMPARE(view.inspect()["averages"].to_integer(), std::int64_t{55});
    MNE_COMPARE(view.inspect()["time_course"].to_integer(), std::int64_t{40});
    const double right = hot_centre(kNx - 1);
    MNE_VERIFY2(left > 0.0 && right > left + 20.0, std::format("hot cells around x = {} px for the left peak, {} px for the right", left, right).c_str());
    // An estimate of another source space is not shown
    ScanResultData other;
    other.matrix = Eigen::MatrixXd::Ones(kSources + 1, 1);
    view.set_estimate(other, "MNE", "");
    MNE_COMPARE(view.inspect()["method"].to_std_string(), std::string("dSPM"));
    view.set_source_space(nullptr);
    MNE_VERIFY(!view.has_source_space());
}

//=============================================================================================================

void TestScanWindow::filtersAListAsItIsTyped()
{
    const Theme theme = Theme::light();
    const FontTextMetrics metrics(FontLibrary::shared());
    ScanListPanel list(theme, "devices", "Filter devices");
    list.set_text_metrics(&metrics);
    std::vector<std::string> chosen;
    list.set_handler([&](const std::string& id) { chosen.push_back(id); });
    std::vector<ScanListRow> rows;
    for (int i = 0; i < 12; ++i) {
        rows.push_back(ScanListRow{std::format("amp{}", i), "Amplifiers", std::format("Amplifier {}", i), "brainamp://", Icon::Plug, StatusSeverity::Neutral, i == 3 ? "2 min" : "", false, {}});
    }
    rows.push_back(ScanListRow{"geraet", "Simulators", "Gerät € \xF0\x9F\xA7\xA0", "synthetic://", Icon::Cube, StatusSeverity::Positive, {}, false, {}});
    list.set_rows(rows);
    list.resize(RenderSurfaceSize{360, 300, 360, 300, 1.0});
    SoftwareRenderer renderer;
    renderer.set_fonts(FontLibrary::shared());
    const auto render = [&]() {
        GPUFrameTarget target;
        target.pixel_width = 360;
        target.pixel_height = 300;
        target.device_pixel_ratio = 1.0;
        const GPUFrame frame = list.frame(target);
        return renderer.render(frame, list.resources());
    };
    const auto type = [&](char32_t character) {
        KeyEvent key;
        key.key = Key::Character;
        key.character = character;
        return list.handle_key(key);
    };
    const auto press = [&](Key k) {
        KeyEvent key;
        key.key = k;
        return list.handle_key(key);
    };
    MNE_VERIFY(drawn(render()));

    // Thirteen rows do not fit: the wheel scrolls down to the last one and no further up than the top
    WheelEvent down;
    down.angle_delta_y = -120.0;
    WheelEvent up;
    up.angle_delta_y = 120.0;
    MNE_VERIFY(!list.handle_wheel(up));
    MNE_VERIFY(list.handle_wheel(down));
    MNE_VERIFY(list.handle_wheel(up));
    MNE_VERIFY(!list.handle_wheel(up));

    // The pointer highlights a row and a click chooses it; nothing beside the rows
    PointerEvent move;
    move.type = PointerEvent::Type::Move;
    move.x = 100.0;
    move.y = 90.0;
    MNE_VERIFY(list.handle_pointer(move));
    PointerEvent release = move;
    release.type = PointerEvent::Type::Release;
    release.button = MouseButton::Left;
    MNE_VERIFY(list.handle_pointer(release));
    MNE_VERIFY(chosen.size() == 1 && chosen.front() == "amp0");
    move.x = 2.0;
    MNE_VERIFY(!list.handle_pointer(move));

    // Typing filters case-insensitively by title, detail or group, in UTF-8 (two-, three- and four-byte characters),
    // Backspace removes a whole character and Return chooses the first row left
    for (const char32_t c : {U'g', U'E', U'R', U'\u00E4'}) {
        MNE_VERIFY(type(c));
    }
    MNE_COMPARE(list.inspect()["filter"].to_std_string(), std::string("gER\xC3\xA4"));
    MNE_VERIFY(drawn(render()));
    MNE_VERIFY(type(U'\u20AC') && type(U'\U0001F9E0'));
    MNE_COMPARE(list.inspect()["filter"].to_std_string(), std::string("gER\xC3\xA4\xE2\x82\xAC\xF0\x9F\xA7\xA0"));
    MNE_VERIFY(press(Key::Backspace) && press(Key::Backspace));
    MNE_COMPARE(list.inspect()["filter"].to_std_string(), std::string("gER\xC3\xA4"));
    MNE_VERIFY(press(Key::Return));
    MNE_COMPARE(chosen.back(), std::string("geraet"));
    // A filter nothing matches leaves the empty text and Return chooses nothing
    for (const char32_t c : {U'x', U'y', U'z'}) {
        MNE_VERIFY(type(c));
    }
    list.set_empty_text("No device matches");
    MNE_VERIFY(drawn(render()));
    MNE_VERIFY(!press(Key::Return));
    MNE_COMPARE(chosen.size(), std::size_t{2});
    // The filter matches the group as well: "simul" leaves the simulator
    while (!list.inspect()["filter"].to_std_string().empty()) {
        MNE_VERIFY(press(Key::Backspace));
    }
    MNE_VERIFY(!press(Key::Backspace));
    for (const char32_t c : {U'S', U'i', U'm', U'u', U'l'}) {
        MNE_VERIFY(type(c));
    }
    MNE_VERIFY(press(Key::Return));
    MNE_COMPARE(chosen.back(), std::string("geraet"));
    MNE_VERIFY(!list.choose("unknown"));
    // A list without a filter field takes no keys
    ScanListPanel plain(theme, "presets", "");
    MNE_VERIFY(!plain.handle_key(KeyEvent{}));
}

MNE_TEST_MAIN(TestScanWindow, MNE_TEST(generatesControlsFromTheRegistry), MNE_TEST(describesSetupsSourcesAndAxes), MNE_TEST(readsStreamsAndResults), MNE_TEST(takesTheTriggersOfAStreamWithoutAStimulusChannel), MNE_TEST(parsesTheCommandLine), MNE_TEST(drawsTheViewsInBothThemes), MNE_TEST(sweepsTheLiveTracesInTheirDamage), MNE_TEST(startsTheServiceAndShowsTheWelcome), MNE_TEST(opensInItsHosts), MNE_TEST(runsInAWorkbenchHost), MNE_TEST(followsAnAgentStartFromWelcome), MNE_TEST(monitorsAlphaFeedback), MNE_TEST(walksTheWorkflowOnTheSampleReplay), MNE_TEST(changesANodeParameterFromItsPanel), MNE_TEST(usesTheServicesOfItsHost), MNE_TEST(answersOnItsControlEndpoint), MNE_TEST(recordsReviewsAndAsksBeforeClosing), MNE_TEST(writesTheScreenshotsOfTheDocumentation), MNE_TEST(showsEveryModality), MNE_TEST(showsTheTaskBlocksOfFNIRSAndFUS), MNE_TEST(showsTheSourceEstimateOnTheCortex), MNE_TEST(digitizesTheHeadInItsStep), MNE_TEST(keepsTheResultsOfAFinishedRun), MNE_TEST(measuresTheImpedancesOfTheDevice), MNE_TEST(projectsAVolumeEstimate), MNE_TEST(filtersAListAsItIsTyped))
