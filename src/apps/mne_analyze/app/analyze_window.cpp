//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnalyzeWindow: the chrome and views of MNE Analyze on the shared application frame.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_window.h"
#include <analyze_anatomy.h>
#include <analyze_command_line.h>
#include <analyze_inverse.h>
#include <analyze_results.h>
#include <analyze_schema.h>

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <iterator>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <cctype>
#include <format>
#include <functional>
#include <future>
#include <map>
#include <optional>
#include <string>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The raw tile needs the samples only when drawn (including a screenshot) or queried by a tool. */
class RawPreview final : public TraceBrowserClient
{
public:
    explicit RawPreview(std::function<void()> load)
    : m_load(std::move(load))
    {
    }

    GPUFrame frame(const GPUFrameTarget& target) override
    {
        ensureLoaded();
        return TraceBrowserClient::frame(target);
    }

    std::expected<JSONValue, std::string> apply_tool(const std::string& tool, const JSONObject& params) override
    {
        ensureLoaded();
        return TraceBrowserClient::apply_tool(tool, params);
    }

private:
    void ensureLoaded()
    {
        if (auto load = std::exchange(m_load, {})) {
            load();
            data_changed();
        }
    }

    std::function<void()> m_load;
};

/** The layout of every view: the File contents tile, the brain with the multimodal scene, the MRI over the responses; each
 *  step shows some of them (step_layouts()). */
constexpr const char* kLayout = R"({"version": 1, "focus": "brain", "maximised": "", "detached": [],
 "root": {"split": "horizontal", "weights": [0.3, 0.4, 0.3], "children": [
   {"tabs": ["files"], "active": 0},
   {"tabs": ["brain", "inspect", "raw"], "active": 0},
   {"split": "vertical", "weights": [0.52, 0.48], "children": [{"tabs": ["mri"], "active": 0}, {"tabs": ["evoked", "labels", "dipoles"], "active": 0}]}]}})";

/** @return What each step shows: what it works on and what it produces (D57). */
std::vector<StepLayout> step_layouts()
{
    const auto step = [](std::string id, std::vector<std::string> tiles, std::string active) {
        StepLayout layout;
        layout.step = std::move(id);
        layout.tiles = std::move(tiles);
        layout.active = std::move(active);
        return layout;
    };
    // The File contents tile, the brain, the multimodal scene, the raw data, the MRI and the responses of what is open
    return {step("data", {"files", "brain", "inspect", "raw", "mri", "evoked"}, "files"),
            // The source space and the BEM on the cortex and in the MRI
            step("anatomy", {"brain", "mri"}, "brain"),
            // The scalp with the digitized points and the helmet, the fiducials in the MRI
            step("alignment", {"brain", "mri"}, "brain"),
            // The source space and the sensors the gain connects, the solution's structure
            step("forward", {"brain", "files"}, "brain"),
            // Compare the recording, accepted average and noise covariance in the same step.
            step("covariance", {"files", "raw", "evoked"}, "files"),
            // The operator's structure, and the estimate it gives with the responses it explains
            step("inverse", {"files", "brain", "evoked"}, "brain"),
            step("results", {"brain", "mri", "evoked", "inspect"}, "brain"),
            // The estimate on the cortex with the parcellation, and the time courses of the labels
            step("labels", {"brain", "labels"}, "labels"),
            step("morph", {"brain", "evoked"}, "brain"),
            step("movie", {"brain"}, "brain"),
            // The dipoles in the brain and at the MRI crosshair, and their goodness of fit and amplitude over time
            step("dipoles", {"brain", "mri", "dipoles"}, "brain")};
}

/** @return The viewer's one step. A content-based base already has the right tab in front. */
std::vector<StepLayout> viewer_layouts(const std::vector<std::string>& extension, bool explicitLayout)
{
    StepLayout layout;
    layout.step = "data";
    layout.tiles = {"files", "brain", "inspect", "raw", "mri", "evoked", "dipoles"};
    layout.tiles.insert(layout.tiles.end(), extension.begin(), extension.end());
    if (explicitLayout) {
        layout.active = extension.empty() ? std::string("files") : extension.front();
    }
    return {layout};
}

/** Keep every viewer tab reachable. Split off only views with data alongside a primary view. */
TileLayout viewer_layout(const std::vector<std::string>& extension, std::string primary, bool mri, bool evoked, bool dipoles)
{
    TileLayout layout;
    for (const std::string& id : extension) {
        layout.add_tile(id);
    }
    for (const char* id : {"raw", "files", "brain", "inspect", "mri", "evoked", "dipoles", "labels"}) {
        layout.add_tile(id);
    }
    layout.hide("labels"); // As in the viewer step
    const bool sideMri = mri && !primary.empty();
    if (sideMri) {
        layout.move_tile("mri", primary, DockSide::Right);
    } else if (mri) {
        primary = "mri";
    }
    if (evoked || dipoles) {
        const std::string response = evoked ? "evoked" : "dipoles";
        if (primary.empty()) {
            primary = response;
        } else {
            layout.move_tile(response, sideMri ? "mri" : primary, sideMri ? DockSide::Bottom : DockSide::Right);
            if (evoked && dipoles) {
                layout.move_tile("dipoles", "evoked", DockSide::Center);
                layout.activate("evoked");
            }
        }
    }
    layout.activate(primary.empty() ? "files" : primary);
    return layout;
}

/** @return The steps a job of a command belongs to: its panel shows it. */
std::vector<std::string> job_steps(std::string_view command)
{
    static const std::vector<std::pair<std::string_view, std::vector<std::string>>> steps = {
        {"analyze.anatomy.", {"anatomy"}}, {"analyze.coreg.", {"alignment"}}, {"analyze.forward.", {"forward"}}, {"analyze.covariance.", {"covariance"}}, {"analyze.evoked.", {"covariance"}}, {"analyze.inverse.", {"inverse"}}, {"analyze.results.", {"results", "inverse"}}, {"analyze.labels.", {"labels"}}, {"analyze.morph.", {"morph"}}, {"analyze.movie.", {"movie"}}, {"analyze.dipoles.", {"dipoles"}}};
    for (const auto& [prefix, of] : steps) {
        if (command.starts_with(prefix)) {
            return of;
        }
    }
    return {};
}

/** The view form's key of a layer. */
constexpr const char* kLayerPrefix = "layer:";

/** The commands of the view form, in their order. */
constexpr std::array<const char*, 6> kViewCommands = {"analyze.view.surface", "analyze.view.hemisphere", "analyze.view.preset",
                                                      "analyze.view.colormap", "analyze.view.time", "analyze.view.condition"};

/** The layers the view form switches. */
constexpr std::array<const char*, 12> kFormLayers = {"annotation", "estimate", "dipoles", "sensors", "digitizer", "helmet", "bem", "source_space", "field", "network", "mri", "electrodes"};

/** A switch of the view form for a flag of a map of the view state: its key, label, group, command and parameter. */
struct ViewFlag
{
    const char* key;       /**< The form's key, e.g. "bem_layer:head". */
    const char* label;     /**< Shown name. */
    const char* group;     /**< The form's group. */
    const char* command;   /**< The command it runs, e.g. "analyze.view.bem_layer". */
    const char* parameter; /**< The command's parameter naming it, e.g. "layer". */
    const char* name;      /**< Its value of that parameter, e.g. "head". */
};

/** The switches of each BEM layer, sensor type and digitizer kind. */
constexpr std::array<ViewFlag, 9> kViewFlags = {{{"bem_layer:head", "Head (scalp)", "BEM layers", "analyze.view.bem_layer", "layer", "head"},
                                                 {"bem_layer:outer_skull", "Outer skull", "BEM layers", "analyze.view.bem_layer", "layer", "outer_skull"},
                                                 {"bem_layer:inner_skull", "Inner skull", "BEM layers", "analyze.view.bem_layer", "layer", "inner_skull"},
                                                 {"sensors:meg", "MEG sensors", "Sensors and digitizer points", "analyze.view.sensors", "type", "meg"},
                                                 {"sensors:eeg", "EEG sensors", "Sensors and digitizer points", "analyze.view.sensors", "type", "eeg"},
                                                 {"digitizer:cardinal", "Cardinal points", "Sensors and digitizer points", "analyze.view.digitizer", "kind", "cardinal"},
                                                 {"digitizer:hpi", "HPI coils", "Sensors and digitizer points", "analyze.view.digitizer", "kind", "hpi"},
                                                 {"digitizer:eeg", "EEG electrodes", "Sensors and digitizer points", "analyze.view.digitizer", "kind", "eeg"},
                                                 {"digitizer:extra", "Head shape points", "Sensors and digitizer points", "analyze.view.digitizer", "kind", "extra"}}};

/** @return The flag of a switch of kViewFlags in the view state. */
bool view_flag(const AnalyzeViewState& view, const ViewFlag& flag)
{
    const std::string_view command = flag.command;
    const std::map<std::string, bool>& map = command == "analyze.view.bem_layer" ? view.bem_layers : (command == "analyze.view.sensors" ? view.sensor_types : view.digitizer_kinds);
    const auto found = map.find(flag.name);
    return found == map.end() || found->second;
}

// Why a button of the cookbook cannot run yet, with what makes it run
constexpr const char* kNoSubject = "No subject: open one (File \xE2\x80\xBA Open Subject) or the MNE sample data";
constexpr const char* kNoPoints = "No digitized points: load them above (Digitized points)";
constexpr const char* kNoFiducials = "No MRI fiducials yet: pick them or estimate them above";
constexpr const char* kNoEstimate = "Needs a source estimate: compute one in the Inverse or Results step";

/** @return The text with its first letter in lower case, to follow a colon. */
std::string lowercase_first(std::string text)
{
    if (!text.empty()) {
        text.front() = static_cast<char>(std::tolower(static_cast<unsigned char>(text.front())));
    }
    return text;
}

std::string layer_label(const std::string& layer)
{
    if (layer == "source_space") {
        return "Source space";
    }
    if (layer == "mri") {
        return "MRI slices (multimodal)";
    }
    if (layer == "bem") {
        return "BEM surfaces";
    }
    if (layer == "annotation") {
        return "Parcellation (aparc)";
    }
    if (layer == "field") {
        return "Sensor field";
    }
    if (layer == "network") {
        return "Connectivity network";
    }
    if (layer == "estimate") {
        return "Source estimate";
    }
    std::string label = layer;
    label.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(label.front())));
    return label;
}

/** @return A tile of the window that cannot be closed; built by assignment, so every other member keeps its default. */
WorkbenchTile tile_of(std::string id, std::string title, Icon icon, RenderSurfaceClient* client)
{
    WorkbenchTile tile;
    tile.id = std::move(id);
    tile.title = std::move(title);
    tile.icon = icon;
    tile.client = client;
    tile.closable = false;
    return tile;
}

/** @return A field of the status bar. */
StatusItem status_of(std::string id, std::string text, std::optional<Icon> icon, StatusSeverity severity = StatusSeverity::Neutral, bool right = false,
                     std::string tooltip = {})
{
    StatusItem item;
    item.id = std::move(id);
    item.text = std::move(text);
    item.icon = icon;
    item.severity = severity;
    item.right = right;
    item.tooltip = std::move(tooltip);
    return item;
}

Theme inspector_theme(const Theme& theme)
{
    Theme panel = theme;
    panel.background = theme.surface;
    panel.padding = 10.0;
    return panel;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

AnalyzeWindow::AnalyzeWindow(ApplicationFrame& frame, Application& application, AnalyzeSession& session, AnalyzeWindowProfile profile)
: m_frame(frame)
, m_application(application)
, m_session(session)
, m_profile(std::move(profile))
, m_theme(frame.theme())
{
    const Dispatcher dispatcher = [&application](std::function<void()> task) {
        application.post(std::move(task));
    };
    m_brain = std::make_unique<AnalyzeBrainScene>(session, AnalyzeBrainScene::Mode::Cortex, dispatcher);
    m_multimodal = std::make_unique<AnalyzeBrainScene>(session, AnalyzeBrainScene::Mode::Multimodal, dispatcher);
    m_mriFigure = std::make_unique<AnalyzeMriFigure>(session);
    m_mriView = std::make_unique<FigureView>(*m_mriFigure, m_theme);
    m_evokedFigure = std::make_unique<AnalyzeEvokedFigure>(session);
    m_evokedView = std::make_unique<FigureView>(*m_evokedFigure, m_theme);
    m_labelFigure = std::make_unique<AnalyzeLabelFigure>(session);
    m_labelView = std::make_unique<FigureView>(*m_labelFigure, m_theme);
    m_dipoleFigure = std::make_unique<AnalyzeDipoleFigure>(session);
    m_dipoleView = std::make_unique<FigureView>(*m_dipoleFigure, m_theme);
    m_cookbook = std::make_unique<AnalyzeCookbookFigure>(session);
    m_cookbookView = std::make_unique<FigureView>(*m_cookbook, m_theme);
    m_cookbookStepView = std::make_unique<FigureView>(*m_cookbook, m_theme);
    m_brainEmpty = std::make_unique<AnalyzeEmptyFigure>();
    m_brainEmptyView = std::make_unique<FigureView>(*m_brainEmpty, m_theme);
    m_multimodalEmpty = std::make_unique<AnalyzeEmptyFigure>();
    m_multimodalEmptyView = std::make_unique<FigureView>(*m_multimodalEmpty, m_theme);
    m_timeline = std::make_unique<AnalyzeTimelineFigure>(session);
    m_timelineView = std::make_unique<FigureView>(*m_timeline, inspector_theme(m_theme));
    m_structure = std::make_shared<AnalyzeStructurePanel>();
    m_structureView = std::make_unique<PanelView>(m_structure, inspector_theme(m_theme));
    for (RenderSurfaceClient* client : std::initializer_list<RenderSurfaceClient*>{m_mriView.get(), m_evokedView.get(), m_labelView.get(), m_dipoleView.get(), m_structureView.get(), m_cookbookView.get(), m_timelineView.get(), m_brainEmptyView.get(), m_multimodalEmptyView.get()}) {
        client->set_text_metrics(&frame.text_metrics());
    }

    // The tools of the palette in the brain, the multimodal scene and the MRI
    const AnalyzeTools::Runner runner = [this](const std::string& id, const JSONObject& params) {
        run(id, params);
    };
    m_brainTools = std::make_unique<AnalyzeTools>(session, AnalyzeTools::View::Brain, runner);
    m_multimodalTools = std::make_unique<AnalyzeTools>(session, AnalyzeTools::View::Brain, runner);
    m_mriTools = std::make_unique<AnalyzeTools>(session, AnalyzeTools::View::Mri, runner);
    const auto show_tool = [](BrainSceneView& view, const AnalyzeTools& tools) {
        view.setLiveMarkers(tools.markers());
        if (const auto ray = tools.ray()) {
            view.setLiveRay(ray->first, ray->second, Color{33, 118, 255}, 0.0005f);
        } else {
            view.clearLiveRay();
        }
    };
    m_brainTools->set_changed_handler([this, show_tool]() { show_tool(m_brain->view(), *m_brainTools); });
    m_multimodalTools->set_changed_handler([this, show_tool]() { show_tool(m_multimodal->view(), *m_multimodalTools); });
    const auto locator = [](const AnalyzeBrainScene& scene) {
        return [&scene](int hemisphere, int vertex) -> std::optional<Eigen::Vector3d> {
            const auto& surfaces = scene.view().surfaces();
            const auto drawn = surfaces.find(std::string(hemisphere == 0 ? "lh_" : "rh_") + scene.active_surface());
            if (drawn == surfaces.end() || !drawn->second || vertex < 0 || static_cast<std::size_t>(vertex) >= drawn->second->vertexDataRef().size()) {
                return std::nullopt;
            }
            return drawn->second->vertexDataRef()[static_cast<std::size_t>(vertex)].pos.cast<double>();
        };
    };
    m_brainTools->set_vertex_locator(locator(*m_brain));
    m_multimodalTools->set_vertex_locator(locator(*m_multimodal));
    m_brain->set_surface_handler([this]() { m_brainTools->refresh(); });
    m_multimodal->set_surface_handler([this]() { m_multimodalTools->refresh(); });
    set_up_tools();

    // A pick on the cortex or in the MRI is a command, as an agent would run it; the active tool takes it first
    const auto picked = [this](AnalyzeTools& tools, const PickResult& pick) {
        if (pick.kind != PickKind::None) {
            const bool vertex = pick.kind == PickKind::CorticalVertex && pick.objectId >= 0 && pick.hemisphere >= 0;
            if (tools.take_point(pick.world.cast<double>(), vertex ? pick.hemisphere : -1, vertex ? static_cast<int>(pick.objectId) : -1)) {
                return;
            }
        }
        // While the Alignment panel picks a fiducial, a click on the scalp (or anything in the scene) sets it there
        if (pick.kind != PickKind::None && pick_fiducial(pick.world.cast<double>())) {
            return;
        }
        if (pick.kind == PickKind::CorticalVertex && pick.objectId >= 0 && pick.hemisphere >= 0) {
            run("analyze.pick", JSONObject{{"hemisphere", std::string(pick.hemisphere == 0 ? "lh" : "rh")}, {"vertex", pick.objectId}});
        } else if (pick.kind == PickKind::MriVoxel || pick.kind == PickKind::ElectrodeContact) {
            run("analyze.view.crosshair", JSONObject{{"x", pick.world.x() * 1000.0}, {"y", pick.world.y() * 1000.0}, {"z", pick.world.z() * 1000.0}});
        }
    };
    m_brain->view().callbacks().picked = [this, picked](const PickResult& pick) {
        picked(*m_brainTools, pick);
    };
    m_multimodal->view().callbacks().picked = [this, picked](const PickResult& pick) {
        picked(*m_multimodalTools, pick);
    };
    m_cookbook->set_click_handler([this](const std::string& step) { run("analyze.step", JSONObject{{"step", step}}); });
    m_timeline->set_command_handler([this](const std::string& id, const JSONObject& params) { run(id, params); });
    // Dragging the timeline moves the time live; its end is one undoable analyze.view.time from where it started
    m_timeline->set_scrub_handler([this](double time, bool done) {
        AnalyzeViewState view = m_session.view();
        if (!m_scrubFrom) {
            m_scrubFrom = view.time;
        }
        if (done) {
            view.time = *std::exchange(m_scrubFrom, std::nullopt);
            m_session.set_view(view);
            run("analyze.view.time", JSONObject{{"time", time}});
            return;
        }
        view.time = time;
        m_session.set_view(view);
    });
    m_dipoleFigure->set_click_handler([this](int index) { run("analyze.dipoles.select", JSONObject{{"index", index}}); });
    m_mriFigure->set_click_handler([this](const Eigen::Vector3d& point) {
        if (m_mriTools->take_point(point) || pick_fiducial(point)) {
            return;
        }
        run("analyze.view.crosshair", JSONObject{{"x", point.x() * 1000.0}, {"y", point.y() * 1000.0}, {"z", point.z() * 1000.0}});
    });
    // The File contents tile's tree selects nothing; a double click on nothing. The evoked tile switches channel types.
    // The menus in the order of the cookbook's steps; MNE Inspect's library and hand-overs in File
    frame.set_menu_order({"File", "Edit", "View", "Preprocessing", "Anatomy", "Alignment", "Forward", "Covariance", "Inverse", "Results", "Labels", "Morph", "Movie",
                          "Dipoles", "*", "Window", "Help"});
    frame.set_menu_layout("File", {"analyze.file.open", "analyze.subject.open", "analyze.sample.open", "inspect.library.open", "inspect.library.close", "-", "inspect.handover.browse", "inspect.handover.analyze", "-", "analyze.project.write"});
    frame.set_menu_layout("View", {"analyze.view.surface", "analyze.view.hemisphere", "analyze.view.shading", "analyze.view.colormap", "-", "analyze.view.views", "analyze.view.preset", "-", "analyze.view.playback", "-", "inspect.library.list"});
    frame.set_menu_layout("Preprocessing", {"analyze.preprocess.filter", "analyze.preprocess.resample", "-", "analyze.preprocess.interpolate_bads", "analyze.preprocess.maxwell", "-", "analyze.preprocess.ssp", "analyze.preprocess.ica"});
    frame.set_menu_layout("Anatomy", {"analyze.anatomy.recon_all", "analyze.anatomy.watershed", "analyze.anatomy.head", "-", "analyze.anatomy.bem_model", "analyze.anatomy.bem_solution", "-", "analyze.anatomy.source_space"});
    frame.set_menu_layout("Alignment", {"analyze.coreg.digitization", "-", "analyze.coreg.fit_fiducials", "analyze.coreg.fit_icp", "analyze.coreg.omit", "-", "analyze.coreg.save"});
    frame.set_menu_layout("Covariance", {"analyze.evoked.average", "analyze.covariance.compute"});
    frame.set_menu_layout("Inverse", {"analyze.evoked.eeg_reference", "analyze.inverse.make"});
    frame.set_menu_layout("Labels", {"analyze.labels.time_courses", "analyze.connectivity.compute"});
    frame.set_menu_layout("Dipoles", {"analyze.dipoles.load", "-", "analyze.dipoles.fit", "analyze.dipoles.music", "analyze.dipoles.refit", "-", "analyze.dipoles.save"});
    TileWorkspace::Callbacks callbacks = frame.workspace().callbacks();
    callbacks.view_kind_changed = [this](const std::string& tile, int kind) {
        if (tile == "evoked") {
            m_evokedFigure->set_channel_type(kind);
            if (const WorkbenchTile* current = m_frame.workspace().tile("evoked")) {
                WorkbenchTile updated = *current;
                updated.view_kind = kind;
                m_frame.workspace().update_tile(updated);
            }
        }
    };
    frame.workspace().set_callbacks(callbacks);

    frame.set_chrome_handler([this](const std::string& command) { return chrome_command(command); });
    frame.set_inspect_handler([this]() { return inspect(); });
    // An estimate loads on its own thread; a screenshot waits for it rather than drawing the cortex without it
    frame.set_settle_handler([this]() {
        m_brain->settle();
        m_multimodal->settle();
    });
    frame.set_theme_listener([this](const Theme& theme) { apply_theme(theme); });
    // Playback runs with the host's clock, in the window and headless alike
    frame.set_frame_handler([this](std::int64_t now_ms) {
        const std::int64_t last = std::exchange(m_lastFrame, now_ms);
        if (last >= 0 && now_ms > last) {
            m_session.advance_playback(static_cast<double>(now_ms - last) / 1000.0);
        }
    });
    m_listener = session.add_listener([this](AnalyzeSession::Change change) { on_change(change); });
    m_jobListener = application.add_job_listener([this](const JobStatus& job) { on_job(job); });
    if (m_profile.cookbook) {
        register_movie_command();
        register_comparison_command();
    }
    // Files dropped on the window open as those of the command line
    frame.set_drop_handler([this](const std::vector<std::filesystem::path>& files) { open_paths(files); });
    // The brain is shown in every step: the tile the examples of ui.inspect, ui.screenshot and ui.tiles.* name
    frame.set_example_tile("brain");
    // The inspector's view section (layers, surfaces) is MNE Analyze's own; its measure tool takes two points in MRI
    // surface RAS (mm), 10 mm apart
    frame.set_command_examples("ui.controls.list", {JSONObject{}, JSONObject{{"surface", "inspector:view"}}});
    frame.set_command_examples("ui.tool.apply", {JSONObject{{"tool", "measure"}, {"params", JSONObject{{"a", JSONArray{0.0, 0.0, 0.0}}, {"b", JSONArray{10.0, 0.0, 0.0}}}}}});

    frame.shell().set_rail(rail_entries(), {});
    if (application.registry().withheld("analyze.subject.open")) {
        frame.workspace().set_empty_text("Nothing open", "Open a file or library (File menu or Ctrl+K).");
    } else {
        frame.workspace().set_empty_text("Nothing open", m_profile.cookbook ? "Open a subject, a file or the MNE sample data (File menu or Ctrl+K)." : "Open files (File menu or Ctrl+O) or drop them on the window.");
    }
    std::vector<std::string> extensionTiles;
    if (m_profile.extension != nullptr) {
        m_profile.extension->attach(*this);
        for (const WorkbenchTile& tile : m_profile.extension->tiles()) {
            extensionTiles.push_back(tile.id);
        }
    }
    frame.window_layout().set_steps(m_profile.cookbook ? step_layouts() : viewer_layouts(extensionTiles, !m_profile.layout.empty()));
    if (std::optional<TileLayout> layout = TileLayout::from_json(m_profile.layout.empty() ? std::string(kLayout) : m_profile.layout)) {
        frame.window_layout().set_base(std::move(*layout));
    }
    build_view_form();
    apply_theme(m_theme);
    show_tiles(has_content());
    update_identity();
    update_steps();
    update_welcome();
    update_status();
    update_health();
    update_inspector();
}

//=============================================================================================================

void AnalyzeWindow::set_up_tools()
{
    ToolRegistry& tools = m_frame.shell().tools();
    std::vector<ToolDescription> descriptions = analyze_tool_descriptions();
    if (!m_profile.cookbook) {
        // A viewer reads: no label to save, no fiducial for a coregistration it does not make
        std::erase_if(descriptions, [](const ToolDescription& tool) { return tool.id == "label" || tool.id == "fiducial"; });
    }
    tools.set_tools(std::move(descriptions));
    add_analyze_tool_options(tools);
    // Save and Clear of the label drawn
    SettingsForm* label = tools.options("label");
    if (label == nullptr) {
        return;
    }
    label->add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (value) {
            return;
        }
        m_application.post([this, key]() {
            AnalyzeTools& drawn = m_multimodalTools->label() && !m_brainTools->label() ? *m_multimodalTools : *m_brainTools;
            if (key == "clear") {
                drawn.clear();
                return;
            }
            if (key != "save" || !drawn.label()) {
                return;
            }
            FileDialogRequest request;
            request.kind = FileDialogRequest::Kind::Save;
            request.title = "Save the label";
            request.filters = {FileDialogFilter{"MNE labels", "label"}};
            RenderSurface* host = m_frame.root().surface();
            const bool shown = host != nullptr && host->show_file_dialog(request, [this, &drawn](const std::vector<std::string>& paths) {
                if (paths.empty()) {
                    return;
                }
                const Expected<std::filesystem::path> written = drawn.save_label(path_from_utf8(paths.front()));
                m_frame.notify(written ? "Label saved" : "The label was not saved", written ? utf8_from_path(*written) : std::string(written.error().what()),
                               written ? StatusSeverity::Positive : StatusSeverity::Warning);
            });
            if (!shown) {
                m_frame.notify("Save the label", "Use ui.tool.apply with the label tool and a file", StatusSeverity::Info);
            }
        });
    });
}

//=============================================================================================================

AnalyzeWindow::~AnalyzeWindow()
{
    m_alive.reset();
    m_application.remove_job_listener(m_jobListener);
    m_session.remove_listener(m_listener);
}

//=============================================================================================================

void AnalyzeWindow::run(const std::string& id, const JSONObject& params)
{
    // Started as a person's action: a command that computes long computes in the background while the window draws
    // (its job shows in the step's panel), the others end at once
    static_cast<void>(m_application.start(id, params, [this, alive = std::weak_ptr<bool>(m_alive), id](const CommandOutcome& done) {
        if (!alive.expired() && !done) {
            report_failure(id, done.error());
        }
    }));
}

//=============================================================================================================

void AnalyzeWindow::report_failure(const std::string& id, const CommandError& error)
{
    // EEG without the average reference projector: one click adds it, as MNE-Python's set_eeg_reference(projection=True)
    if (error.code == "eeg_reference_missing") {
        ToastMessage toast;
        toast.id = "analyze.evoked.eeg_reference";
        toast.title = "EEG average reference missing";
        toast.message = error.hint.empty() ? error.message : error.message + ". " + error.hint;
        toast.severity = StatusSeverity::Negative;
        toast.action_label = "Add EEG average reference";
        toast.duration_ms = 0;
        offer(toast, "analyze.evoked.eeg_reference", JSONObject{});
        return;
    }
    // The command's name as the person sees it on its button or in the menu
    const RegistryCommand* command = m_frame.commands().find(id);
    const std::string label = command != nullptr && !command->label.empty() ? command->label : id;
    m_frame.notify(std::format("{} failed", label), error.hint.empty() ? error.message : error.message + ". " + error.hint, StatusSeverity::Negative);
}

//=============================================================================================================

void AnalyzeWindow::open_sample_data()
{
    // Where the sample data is not installed (in the browser always) the person shows its folder
    static_cast<void>(m_application.start("analyze.sample.open", {}, [this, alive = std::weak_ptr<bool>(m_alive)](const CommandOutcome& done) {
        if (alive.expired() || done) {
            return;
        }
        const CommandError error = done.error();
        FileDialogRequest request;
        request.kind = FileDialogRequest::Kind::Folder;
        request.title = "The folder of the MNE sample data (MNE-sample-data)";
        RenderSurface* host = m_frame.root().surface();
        const bool asked = error.code == "not_found" && host != nullptr && host->show_file_dialog(request, [this, alive](const std::vector<std::string>& paths) {
            if (!alive.expired() && !paths.empty()) {
                run("analyze.sample.open", JSONObject{{"folder", paths.front()}});
            }
        });
        if (!asked) {
            m_frame.notify("analyze.sample.open failed", error.hint.empty() ? error.message : error.message + ". " + error.hint, StatusSeverity::Negative);
        }
    }));
}

//=============================================================================================================

bool AnalyzeWindow::run_ok(const std::string& id, const JSONObject& params)
{
    const CommandOutcome done = m_application.run(id, params);
    if (!done) {
        report_failure(id, done.error());
    }
    return done.has_value();
}

//=============================================================================================================

void AnalyzeWindow::offer(const ToastMessage& toast, const std::string& command, const JSONObject& params)
{
    m_toastActions.insert_or_assign(toast.id, std::make_pair(command, params));
    m_frame.shell().show_toast(toast);
}

//=============================================================================================================

void AnalyzeWindow::tell_subject_notes()
{
    if (m_session.subject_notes_serial() == m_notesTold || m_session.subject_notes().empty()) {
        return;
    }
    m_notesTold = m_session.subject_notes_serial();
    std::string text;
    for (const std::string& note : m_session.subject_notes()) {
        text += (text.empty() ? "" : "; ") + note;
    }
    // An estimate whose subject is unknown is asked for: one click names the subject open
    const auto& files = m_session.files();
    const auto unnamed = std::find_if(files.rbegin(), files.rend(), [](const AnalyzeSession::File& f) { return f.content->kind == AnalyzeFileKind::SourceEstimate && f.subject.empty(); });
    if (unnamed != files.rend() && !m_session.subject().empty() && m_session.estimate() == nullptr) {
        ToastMessage toast;
        toast.id = "analyze.file.subject";
        toast.title = std::format("Which subject is {}?", utf8_from_path(unnamed->content->path.filename()));
        toast.message = std::format("It names no subject. Is it an estimate of {}?", m_session.subject().name);
        toast.severity = StatusSeverity::Warning;
        toast.action_label = std::format("Draw on {}", m_session.subject().name);
        toast.duration_ms = 0;
        offer(toast, "analyze.file.subject", JSONObject{{"id", unnamed->id}, {"subject", m_session.subject().name}});
        return;
    }
    m_frame.notify(m_session.subject().empty() ? std::string("Not drawn") : std::format("Not drawn on {}", m_session.subject().name), text, StatusSeverity::Warning);
}

//=============================================================================================================

std::size_t AnalyzeWindow::open_paths(const std::vector<std::filesystem::path>& paths)
{
    std::size_t opened = 0;
    for (const std::filesystem::path& path : paths) {
        if (const std::optional<AnalyzeSubjectFolder> subject = analyze_subject_folder(path)) {
            opened += run_ok("analyze.subject.open", JSONObject{{"subjects_dir", utf8_from_path(subject->subjects_dir)}, {"subject", subject->subject}}) ? 1 : 0;
            continue;
        }
        // The cortex, the head and the MRI of the subject a file lies beside, when no subject is open yet
        if (m_profile.find_subject && m_session.subject().empty()) {
            const char* subjects = std::getenv("SUBJECTS_DIR"); // NOLINT(concurrency-mt-unsafe): read-only
            if (const std::optional<AnalyzeSubjectFolder> subject = analyze_subject_beside(path, subjects != nullptr ? path_from_utf8(subjects) : std::filesystem::path())) {
                if (run_ok("analyze.subject.open", JSONObject{{"subjects_dir", utf8_from_path(subject->subjects_dir)}, {"subject", subject->subject}})) {
                    m_frame.notify(std::format("Subject {}", subject->subject), std::format("Found beside {} in {}", utf8_from_path(path.filename()), utf8_from_path(subject->subjects_dir)),
                                   StatusSeverity::Info);
                }
            }
        }
        // An estimate belongs to the subject it lies beside (an .stc names none), else its subject is asked for
        JSONObject params{{"file", utf8_from_path(path)}};
        if (const std::string name = utf8_from_path(path.filename()); name.ends_with(".stc") || name.ends_with("-stc.h5")) {
            const char* subjects = std::getenv("SUBJECTS_DIR"); // NOLINT(concurrency-mt-unsafe): read-only
            if (const std::optional<AnalyzeSubjectFolder> subject = analyze_estimate_subject(path, subjects != nullptr ? path_from_utf8(subjects) : std::filesystem::path())) {
                params.insert("subject", subject->subject);
            }
        }
        opened += run_ok("analyze.file.open", params) ? 1 : 0;
    }
    return opened;
}

//=============================================================================================================

bool AnalyzeWindow::chrome_command(const std::string& command)
{
    if (m_profile.extension != nullptr && m_profile.extension->chrome_command(command)) {
        return true;
    }
    if (command.starts_with("toast.action.")) {
        const auto action = m_toastActions.find(command.substr(13));
        if (action == m_toastActions.end()) {
            return false;
        }
        const auto [id, params] = action->second;
        m_toastActions.erase(action);
        run(id, params);
        return true;
    }
    if (command.starts_with("step.")) {
        run("analyze.step", JSONObject{{"step", command.substr(5)}});
        return true;
    }
    if (command == "welcome.preset.sample") {
        open_sample_data();
        return true;
    }
    if (command == "welcome.preset.subject") {
        m_frame.trigger("analyze.subject.open");
        return true;
    }
    if (command == "welcome.preset.file") {
        m_frame.trigger("analyze.file.open");
        return true;
    }
    if (command == "welcome.preset.session") {
        m_frame.trigger("app.open");
        return true;
    }
    if (command.starts_with("welcome.recent.")) {
        const std::size_t index = static_cast<std::size_t>(std::atoi(command.substr(15).c_str()));
        if (index < m_recent.size()) {
            run("app.open", JSONObject{{"file", m_recent[index]}});
        }
        return true;
    }
    if (command.starts_with("rail.")) {
        // Its panel in front in the dock
        show_side_panel(command.substr(5));
        m_frame.shell().show_panel(command.substr(5));
        return true;
    }
    if (command.starts_with("view.select.")) {
        // The list of a select box of the inspector's View section, e.g. "view.select.analyze.view.colormap"
        return m_viewFormView && m_viewFormView->show_select_list(command.substr(12));
    }
    if (command == "status.theme") {
        run("view.theme");
        return true;
    }
    if (command.starts_with("file.")) {
        run("analyze.file.select", JSONObject{{"id", command.substr(5)}});
        return true;
    }
    return false;
}

//=============================================================================================================

void AnalyzeWindow::on_change(AnalyzeSession::Change change)
{
    m_brain->update(change);
    m_multimodal->update(change);
    switch (change) {
        case AnalyzeSession::Change::Subject:
        case AnalyzeSession::Change::Files:
            tell_subject_notes();
            show_tiles(has_content(), true);
            m_mriFigure->refresh();
            m_evokedFigure->refresh();
            m_dipoleFigure->refresh();
            open_raw();
            m_timeline->refresh();
            m_structure->set_file(m_session.file(m_session.selected_file()) ? m_session.file(m_session.selected_file())->content.get() : nullptr);
            build_view_form();
            update_rail();
            focus_view_of_selection();
            break;
        case AnalyzeSession::Change::Estimate:
        case AnalyzeSession::Change::View:
        case AnalyzeSession::Change::Pick:
            if (change == AnalyzeSession::Change::Pick) {
                // The probe marks the vertex picked
                m_brainTools->refresh();
                m_multimodalTools->refresh();
            }
            m_mriFigure->refresh();
            m_evokedFigure->refresh();
            m_labelFigure->refresh();
            m_dipoleFigure->refresh();
            m_timeline->refresh();
            read_view_form();
            // While the time plays or is dragged and nothing else of the view changed, only what shows the time follows it
            if (change == AnalyzeSession::Change::View) {
                AnalyzeViewState untimed = m_session.view();
                untimed.time = m_shownView.time;
                if (untimed.to_json() == m_shownView.to_json()) {
                    m_shownView.time = m_session.view().time;
                    update_health();
                    return;
                }
            }
            break;
        case AnalyzeSession::Change::Labels:
            m_labelFigure->refresh();
            if (m_session.label_courses() != nullptr && m_tilesShown) {
                m_frame.workspace().focus_tile("labels");
            }
            break;
        case AnalyzeSession::Change::Dipoles:
            m_dipoleFigure->refresh();
            m_mriFigure->refresh();
            if (m_sidePanel == "cookbook.dipoles") {
                build_cookbook_form("dipoles");
            }
            break;
        case AnalyzeSession::Change::Selection:
            open_raw();
            m_evokedFigure->refresh();
            m_timeline->refresh();
            build_view_form();
            m_structure->set_file(m_session.file(m_session.selected_file()) ? m_session.file(m_session.selected_file())->content.get() : nullptr);
            focus_view_of_selection();
            update_rail();
            break;
        case AnalyzeSession::Change::Coregistration:
            m_mriFigure->refresh();
            if (m_sidePanel == "alignment") {
                // A coregistration that started or ended changes what the panel can do
                if (m_alignmentForm && m_alignmentForm->is_enabled("analyze.coreg.fit_fiducials|run") != m_session.coregistration().active()) {
                    build_alignment_form();
                }
                update_alignment_form();
            }
            break;
        case AnalyzeSession::Change::Step:
            // The tiles the step needs, as the person left them in it
            m_frame.window_layout().enter(m_session.step());
            build_step_form();
            break;
    }
    // Which layers have something to show follows the files, the step and the view
    read_view_form();
    m_shownView = m_session.view();
    update_scene_tiles();
    update_identity();
    update_steps();
    update_welcome();
    update_status();
    update_health();
    update_inspector();
}

//=============================================================================================================

void AnalyzeWindow::apply_theme(const Theme& theme)
{
    m_theme = theme;
    if (m_profile.extension != nullptr) {
        m_profile.extension->apply_theme(theme);
    }
    m_mriView->set_theme(theme);
    m_mriFigure->set_theme(theme);
    m_evokedView->set_theme(theme);
    m_evokedFigure->set_theme(theme);
    m_labelView->set_theme(theme);
    m_labelFigure->set_theme(theme);
    m_dipoleView->set_theme(theme);
    m_dipoleFigure->set_theme(theme);
    for (AnalyzeEmptyFigure* empty : {m_brainEmpty.get(), m_multimodalEmpty.get()}) {
        empty->set_theme(theme);
    }
    for (FigureView* view : {m_brainEmptyView.get(), m_multimodalEmptyView.get()}) {
        view->set_theme(theme);
        view->set_background(theme.surface);
    }
    m_timelineView->set_theme(inspector_theme(theme));
    m_timelineView->set_background(theme.surface);
    m_timeline->set_theme(inspector_theme(theme));
    m_structureView->set_theme(inspector_theme(theme));
    if (m_viewFormView) {
        m_viewFormView->set_theme(inspector_theme(theme));
    }
    m_cookbookView->set_theme(theme);
    m_cookbookStepView->set_theme(theme);
    m_cookbook->set_theme(theme);
    for (FigureView* view : {m_mriView.get(), m_evokedView.get(), m_labelView.get(), m_dipoleView.get(), m_cookbookView.get(), m_cookbookStepView.get()}) {
        view->set_background(theme.surface);
    }
    if (m_filesFormView) {
        m_filesFormView->set_theme(inspector_theme(theme));
    }
    if (m_historyView) {
        m_historyView->set_theme(inspector_theme(theme));
    }
    if (m_workspaceView) {
        m_workspaceView->set_theme(inspector_theme(theme));
    }
    if (m_helpView) {
        m_helpView->set_theme(inspector_theme(theme));
    }
    if (m_anatomyFormView) {
        m_anatomyFormView->set_theme(inspector_theme(theme));
    }
    if (m_alignmentFormView) {
        m_alignmentFormView->set_theme(inspector_theme(theme));
    }
    if (m_stepFormView) {
        m_stepFormView->set_theme(inspector_theme(theme));
    }
    if (m_rawBrowser) {
        m_rawBrowser->set_background_color(theme.surface);
    }
    update_status();
}

//=============================================================================================================

bool AnalyzeWindow::has_content() const
{
    return !m_session.files().empty() || !m_session.subject().empty() || (m_profile.extension != nullptr && m_profile.extension->has_content());
}

//=============================================================================================================

void AnalyzeWindow::refresh()
{
    show_tiles(has_content());
    update_welcome();
    m_frame.shell().set_rail(rail_entries(), rail_active());
    update_status();
    update_inspector();
}

//=============================================================================================================

void AnalyzeWindow::update_viewer_layout()
{
    if (m_profile.cookbook || !m_profile.layout.empty()) {
        return;
    }
    std::vector<std::string> extension;
    if (m_profile.extension != nullptr) {
        for (const WorkbenchTile& tile : m_profile.extension->tiles()) {
            extension.push_back(tile.id);
        }
    }
    std::string primary;
    if (!m_session.subject().empty()) {
        primary = "brain";
    } else if (m_session.files().empty() && !extension.empty()) {
        primary = extension.front();
    }
    for (const AnalyzeSession::File& file : m_session.files()) {
        const std::string_view view = analyze_view_of(file.content->kind);
        if (view == "raw" || view == "brain" || view == "inspect") {
            primary = view;
        }
    }
    const bool dipoles = m_session.dipoles() != nullptr || m_session.latest(AnalyzeFileKind::Dipoles) != nullptr;
    TileLayout next = viewer_layout(extension, primary, m_session.mri() != nullptr, m_session.latest(AnalyzeFileKind::Evoked) != nullptr, dipoles);
    if (const AnalyzeSession::File* selected = m_session.file(m_session.selected_file())) {
        next.activate(std::string(analyze_view_of(selected->content->kind)));
    }
    WindowLayout& window = m_frame.window_layout();
    // Focus follows file selection and comparison. A different arrangement (including view.layout) is the person's.
    bool follow = false;
    if (m_tilesShown && window.base()) {
        const TileLayout& current = m_frame.workspace().layout();
        TileLayout previous = *window.base();
        previous.activate(current.focused_tile());
        follow = previous.to_json() == current.to_json();
    }
    window.set_base(std::move(next));
    if (follow) {
        window.apply();
    }
}

//=============================================================================================================

void AnalyzeWindow::show_tiles(bool shown, bool filesChanged)
{
    if (shown && (!m_tilesShown || filesChanged)) {
        update_viewer_layout();
    }
    if (shown == m_tilesShown) {
        return;
    }
    m_tilesShown = shown;
    TileWorkspace& workspace = m_frame.workspace();
    if (!shown) {
        for (const char* id : {"files", "brain", "inspect", "raw", "mri", "evoked", "labels", "dipoles"}) {
            workspace.remove_tile(id);
        }
        m_rawBrowser.reset();
        m_rawBuffer.reset();
        m_rawFile.reset();
        if (m_profile.extension != nullptr) {
            for (const WorkbenchTile& tile : m_profile.extension->tiles()) {
                workspace.remove_tile(tile.id);
            }
        }
        return;
    }
    m_frame.add_view(tile_of("files", "File contents", Icon::Layers, m_structureView.get()));
    // The tools of the palette work on the brain, the multimodal scene, the MRI and the traces
    WorkbenchTile brain = tile_of("brain", "Brain", Icon::Brain, &m_brain->view());
    brain.tools = m_brainTools.get();
    m_frame.add_view(std::move(brain), "files", DockSide::Right);
    WorkbenchTile multimodal = tile_of("inspect", "Multimodal", Icon::Cube, &m_multimodal->view());
    multimodal.tools = m_multimodalTools.get();
    m_frame.add_view(std::move(multimodal), "brain", DockSide::Center);
    m_frame.add_view(tile_of("raw", "Raw data", Icon::Wave, nullptr), "brain", DockSide::Center);
    WorkbenchTile mri = tile_of("mri", "MRI", Icon::Image, m_mriView.get());
    mri.tools = m_mriTools.get();
    m_frame.add_view(std::move(mri), "brain", DockSide::Right);
    WorkbenchTile evoked = tile_of("evoked", "Evoked responses", Icon::Activity, m_evokedView.get());
    evoked.view_kinds = {"Gradiometers", "Magnetometers", "EEG"};
    m_frame.add_view(evoked, "mri", DockSide::Bottom);
    m_frame.add_view(tile_of("labels", "Label time courses", Icon::Topomap, m_labelView.get()), "evoked", DockSide::Center);
    m_frame.add_view(tile_of("dipoles", "Dipole time courses", Icon::Target, m_dipoleView.get()), "labels", DockSide::Center);
    if (m_profile.extension != nullptr) {
        for (const WorkbenchTile& tile : m_profile.extension->tiles()) {
            m_frame.add_view(tile, "brain", DockSide::Center);
        }
    }
    m_frame.window_layout().enter(m_session.step());
    update_scene_tiles();
}

//=============================================================================================================

void AnalyzeWindow::update_scene_tiles()
{
    // A scene with nothing placed shows what it shows and how to fill it, not an empty black view
    if (!m_tilesShown) {
        return;
    }
    const auto hint_of = [](const AnalyzeBrainScene& scene, std::string fallback) {
        return scene.notes().empty() ? std::move(fallback) : scene.notes().front();
    };
    // What is placed shows when its layer does: the sensors with the sensors or digitizer layer, the scalp of the
    // coregistration always
    const AnalyzeViewState& view = m_session.view();
    const auto layer_on = [&view](const std::string& layer) {
        const auto found = view.layers.find(layer);
        return found != view.layers.end() && found->second;
    };
    bool brainShows = false;
    std::string hidden;
    for (const std::string& object : m_brain->placed_objects()) {
        if (object == "scalp" || layer_on(object) || (object == "sensors" && layer_on("digitizer"))) {
            brainShows = true;
        } else if (hidden.empty()) {
            hidden = layer_label(object);
        }
    }
    if (!hidden.empty() && !brainShows) {
        m_brainEmpty->set_text(Icon::EyeOff, std::format("{} hidden", hidden), std::format("Show them with View \xE2\x80\xBA Layers \xE2\x80\xBA {} in the inspector", hidden));
    } else if (m_session.subject().empty()) {
        m_brainEmpty->set_text(Icon::Brain, "No subject", "Open a subject (File \xE2\x80\xBA Open Subject) or the MNE sample data to see the cortex");
    } else {
        m_brainEmpty->set_text(Icon::Brain, "Nothing placed yet", hint_of(*m_brain, "The subject has no surface to show"));
    }
    m_multimodalEmpty->set_text(Icon::Cube, "Nothing in the MRI yet",
                                hint_of(*m_multimodal, "Open a subject with its T1, intracranial electrodes (_electrodes.tsv) or a camera frame (.png)"));
    const auto set_client = [this](const std::string& id, RenderSurfaceClient* client) {
        if (const WorkbenchTile* current = m_frame.workspace().tile(id); current != nullptr && current->client != client) {
            WorkbenchTile updated = *current;
            updated.client = client;
            m_frame.workspace().update_tile(updated);
        }
    };
    set_client("brain", brainShows ? static_cast<RenderSurfaceClient*>(&m_brain->view()) : m_brainEmptyView.get());
    set_client("inspect", m_multimodal->placed() > 0 || m_session.latest(AnalyzeFileKind::MriVolume) != nullptr ? static_cast<RenderSurfaceClient*>(&m_multimodal->view()) : m_multimodalEmptyView.get());
}

//=============================================================================================================

void AnalyzeWindow::open_raw()
{
    const auto* file = m_session.file(m_session.selected_file());
    if (!file || file->content->kind != AnalyzeFileKind::Raw) {
        file = m_session.latest(AnalyzeFileKind::Raw);
    }
    const auto content = file ? file->content : nullptr;
    if (content == m_rawFile) {
        return;
    }
    const WorkbenchTile* tile = m_frame.workspace().tile("raw");
    if (tile == nullptr) {
        return;
    }
    WorkbenchTile updated = *tile;
    updated.client = nullptr;
    updated.tools = nullptr;
    updated.badge.clear();
    m_frame.workspace().update_tile(updated);
    m_rawBrowser.reset();
    m_rawBuffer.reset();
    m_rawFile = content;
    if (!content || !content->info || !content->raw_samples) {
        return;
    }
    // Use the metadata already read by the session. Only the displayed raw has a browser, with at most a minute
    // and about 48 MB of float traces, even when several preprocessing results are open.
    const Info& info = *content->info;
    const auto channels = static_cast<std::int64_t>(info.chs.size());
    const auto [first, last] = *content->raw_samples;
    const std::int64_t available = static_cast<std::int64_t>(last) - first + 1;
    const std::int64_t samples = std::min<std::int64_t>({available, static_cast<std::int64_t>(60.0 * info.sfreq), std::max<std::int64_t>(1000, 12'000'000 / std::max<std::int64_t>(1, channels))});
    if (samples <= 0) {
        return;
    }
    const int end = static_cast<int>(first + samples - 1);
    m_rawBuffer = std::make_unique<TraceBuffer>();
    // The amplitudes MNE Browse shows, in the colours of the window's theme
    std::vector<TraceBuffer::ChannelSpec> specs = RawTraceBuffer::channel_specs(info);
    for (std::size_t i = 0; i < specs.size() && i < info.chs.size(); ++i) {
        const ChannelInfo& ch = info.chs[i];
        const std::string type = analyze_channel_type(ch.kind, ch.unit);
        const Theme::TraceType trace = type == "grad" ? Theme::TraceType::MEGGradiometer
                                                      : (type == "mag" ? Theme::TraceType::MEGMagnetometer
                                                                       : (type == "eeg" ? Theme::TraceType::EEG : (type == "stim" ? Theme::TraceType::Stimulus : Theme::TraceType::Misc)));
        specs[i].color = m_theme.trace_color(trace);
    }
    m_rawBuffer->set_scale_map(RawTraceBuffer::default_scale_map());
    m_rawBuffer->set_channels(std::move(specs));
    m_rawBuffer->set_sample_rate(info.sfreq);
    m_rawBrowser = std::make_unique<RawPreview>([this, content, modified = file->modified, first, end]() {
        std::error_code error;
        if (std::filesystem::last_write_time(content->path, error) != modified || error) {
            m_frame.notify("Raw data changed", "Reopen " + utf8_from_path(content->path.filename()) + " to see its traces", StatusSeverity::Warning);
            return;
        }
        Expected<Raw> raw = read_raw(content->path);
        Eigen::MatrixXd data;
        Eigen::MatrixXd times;
        if (!raw || !raw->read_raw_segment(data, times, first, end) || data.rows() != std::ssize(content->info->chs)) {
            m_frame.notify("Cannot read raw data", utf8_from_path(content->path.filename()), StatusSeverity::Negative);
            return;
        }
        // Remove DC before converting to float, as raw.plot(remove_dc=True); keep stimulus codes intact.
        for (Eigen::Index i = 0; i < data.rows(); ++i) {
            const ChannelInfo& channel = content->info->chs[static_cast<std::size_t>(i)];
            if (analyze_channel_type(channel.kind, channel.unit) != "stim") {
                data.row(i).array() -= data.row(i).mean();
            }
        }
        m_rawBuffer->set_data(data, first);
    });
    m_rawBrowser->set_source(m_rawBuffer.get());
    m_rawBrowser->set_sfreq(info.sfreq);
    m_rawBrowser->set_window_seconds(10.0);
    m_rawBrowser->set_file_bounds(first, end);
    m_rawBrowser->scroll_to_sample(first, false);
    m_rawBrowser->set_text_metrics(&m_frame.text_metrics());
    m_rawBrowser->set_background_color(m_theme.surface);
    updated.client = m_rawBrowser.get();
    updated.tools = m_rawBrowser.get();
    updated.badge = std::format("{} \xC2\xB7 {:.0f} s", utf8_from_path(content->path.filename()), static_cast<double>(available) / info.sfreq);
    m_frame.workspace().update_tile(updated);
}

//=============================================================================================================

void AnalyzeWindow::focus_view_of_selection()
{
    const AnalyzeSession::File* file = m_session.file(m_session.selected_file());
    if (file == nullptr || !m_tilesShown) {
        return;
    }
    m_frame.workspace().focus_tile(std::string(analyze_view_of(file->content->kind)));
}

//=============================================================================================================

void AnalyzeWindow::update_identity()
{
    const AnalyzeSubject& subject = m_session.subject();
    std::string who = subject.empty() ? std::string() : std::format("Subject {}", subject.name);
    std::string what;
    if (const AnalyzeEstimate* estimate = m_session.estimate()) {
        what = estimate->method == "file" ? std::string("Source estimate from file") : std::format("{} \xC2\xB7 {}", estimate->method, estimate->condition);
    } else if (!m_session.files().empty()) {
        what = std::format("{} file{} open", m_session.files().size(), m_session.files().size() == 1 ? "" : "s");
    }
    m_frame.shell().set_identity(m_profile.title, who, what);
}

//=============================================================================================================

void AnalyzeWindow::update_steps()
{
    // A viewer has no cookbook to step through
    if (!m_profile.cookbook) {
        m_frame.shell().set_steps({});
        return;
    }
    std::vector<WorkflowStep> steps;
    const std::vector<AnalyzeStep>& all = analyze_steps();
    const auto current = std::ranges::find(all, m_session.step(), &AnalyzeStep::id);
    for (auto it = all.begin(); it != all.end(); ++it) {
        WorkflowStep step;
        step.id = it->id;
        step.label = it->label;
        if (it == current) {
            step.state = WorkflowStep::State::Current;
        } else if (m_session.step_done(it->id) || (it->id == "movie" && m_lastMovie)) {
            step.state = WorkflowStep::State::Done;
        } else {
            step.state = WorkflowStep::State::Upcoming;
        }
        steps.push_back(std::move(step));
    }
    m_frame.shell().set_steps(std::move(steps));
}

//=============================================================================================================

void AnalyzeWindow::update_welcome()
{
    if (m_tilesShown) {
        m_frame.shell().set_welcome(std::nullopt);
        return;
    }
    WelcomeContent welcome;
    welcome.title = "Welcome to " + m_profile.title;
    welcome.subtitle = m_profile.summary;
    const auto card = [](std::string id, std::string title, std::string description, Icon icon, bool primary, std::string action) {
        PresetCard c;
        c.id = std::move(id);
        c.title = std::move(title);
        c.description = std::move(description);
        c.icon = icon;
        c.primary = primary;
        c.action_label = std::move(action);
        return c;
    };
    if (m_profile.extension != nullptr) {
        welcome.presets = m_profile.extension->welcome_cards();
    }
    if (m_profile.cookbook) {
        welcome.presets = {card("sample", "Open the MNE sample data", "The subject 'sample', its evoked responses and the dSPM of the left auditory response.",
                                Icon::Sparkle, true, "Open sample data"),
                           card("subject", "Open a subject", "A FreeSurfer subject of SUBJECTS_DIR: its surfaces, the aparc parcellation and the T1.", Icon::Brain, false, "Choose subject"),
                           card("file", "Open a measurement or result", "FIFF of every kind, MNA projects, FreeSurfer files, estimates, dipoles, electrodes - each one inspected.",
                                Icon::Folder, false, "Open file"),
                           card("session", "Open a session", "A session of MNE Analyze: its subject, files, estimate and views.", Icon::Bookmark, false, "Open session")};
    } else {
        welcome.presets.push_back(card("file", "Open a file", "FIFF of every kind, MNA projects, FreeSurfer files, estimates, dipoles, MRI, electrodes - shown at once in the view that suits it.",
                                       Icon::Folder, welcome.presets.empty(), "Open file"));
        if (!m_application.registry().withheld("analyze.subject.open")) {
            welcome.presets.push_back(card("subject", "Open a subject", "A FreeSurfer subject of SUBJECTS_DIR: its surfaces, the aparc parcellation and the T1.", Icon::Brain, false, "Choose subject"));
        }
    }
    m_recent.clear();
    const bool sessions = !m_application.registry().withheld("app.open");
    for (const std::filesystem::path& file : m_application.session().recent_files()) {
        if (!sessions || m_recent.size() >= 4) {
            break;
        }
        RecentSetup recent;
        recent.id = std::to_string(m_recent.size());
        recent.title = utf8_from_path(file.stem());
        recent.subtitle = utf8_from_path(file.parent_path());
        recent.tags = {"Session"};
        recent.icon = Icon::Bookmark;
        m_recent.push_back(utf8_from_path(file));
        welcome.recent.push_back(std::move(recent));
    }
    welcome.footer = m_profile.cookbook ? "Every action is also a command: press Ctrl+K for the palette"
                                        : "Drop files on the window, or press Ctrl+K for the palette; nothing here writes a file";
    if (sessions) {
        welcome.recent_title = "Recent sessions";
        welcome.recent_empty = "No recent sessions yet";
    } else {
        welcome.footer = "Choose Open File or Open Library from the File menu, or press Ctrl+K for the palette.";
    }
    m_frame.shell().set_welcome(std::move(welcome));
}

//=============================================================================================================

void AnalyzeWindow::update_status()
{
    std::vector<StatusItem> items;
    const AnalyzeSubject& subject = m_session.subject();
    items.push_back(status_of("subject", subject.empty() ? std::string("No subject") : std::format("{} \xC2\xB7 {} surfaces", subject.name, subject.surfaces.size()), Icon::Brain,
                              subject.empty() ? StatusSeverity::Neutral : StatusSeverity::Positive, false, utf8_from_path(subject.subjects_dir)));
    items.push_back(status_of("files", std::format("{} file{}", m_session.files().size(), m_session.files().size() == 1 ? "" : "s"), Icon::Folder));
    const std::string trans = m_session.head_to_mri_source();
    items.push_back(status_of("trans", trans.empty() ? std::string("No head \xE2\x86\x92 MRI transform") : std::format("Head \xE2\x86\x92 MRI: {}", trans), Icon::Head,
                              trans.empty() ? StatusSeverity::Neutral : StatusSeverity::Positive, false, "Objects in head coordinates are placed on the MRI only with this transform"));
    if (m_job && m_job->state == JobState::Running) {
        items.push_back(status_of("job", std::format("{} \xC2\xB7 {:.0f} %", m_job->label, m_job->fraction * 100.0), Icon::Refresh, StatusSeverity::Info, false,
                                  m_job->message.empty() ? std::string("Running") : m_job->message));
    }
    items.push_back(status_of("theme", m_theme.name, m_theme.is_dark ? Icon::Moon : Icon::Sun, StatusSeverity::Neutral, true, "Switch theme"));
    items.push_back(status_of("version", m_profile.title + " " + m_application.description().version, std::nullopt, StatusSeverity::Neutral, true));
    m_frame.shell().set_status(std::move(items));
}

//=============================================================================================================

void AnalyzeWindow::update_health()
{
    std::vector<HealthIndicator> health;
    if (const AnalyzeEstimate* estimate = m_session.estimate()) {
        health.push_back(HealthIndicator{"estimate", estimate->method == "file" ? "STC" : estimate->method, estimate->method == "file" ? std::string("file") : std::format("SNR {:g}", estimate->snr),
                                         StatusSeverity::Info, estimate->condition});
    }
    if (const std::optional<AnalyzePeak> peak = m_session.peak()) {
        health.push_back(HealthIndicator{"peak", "Peak", std::format("{:.0f} ms \xC2\xB7 {}", peak->time * 1000.0, peak->label), StatusSeverity::Positive,
                                         std::format("{} vertex {}, value {:.1f}", peak->hemisphere == 0 ? "lh" : "rh", peak->vertex, peak->value)});
    }
    health.push_back(HealthIndicator{"time", "Time", std::format("{:.0f} ms", m_session.view().time * 1000.0), StatusSeverity::Neutral, "The time the views show"});
    m_frame.shell().set_health(std::move(health));
}

//=============================================================================================================

void AnalyzeWindow::build_view_form()
{
    // The view's controls, generated from the schemas of the analyze.view.* commands
    // The old view unregisters from its form when it goes, so it must go first: locals end in reverse order
    const auto previousForm = std::move(m_viewForm);
    const auto previous = std::move(m_viewFormView);
    m_viewForm = std::make_unique<SettingsForm>();
    std::vector<ControlDescription> controls;
    for (const char* id : kViewCommands) {
        const RegistryCommand* command = m_frame.commands().find(id);
        if (command == nullptr) {
            continue;
        }
        std::vector<ControlDescription> arguments = CommandModel::argument_controls(*command);
        if (arguments.empty()) {
            continue;
        }
        ControlDescription control = arguments.front();
        control.id = id;
        control.label = command->label;
        control.description = command->description;
        if (std::string(id) == "analyze.view.time") {
            control.minimum = -0.2;
            control.maximum = 0.5;
            control.step = 0.001;
            control.decimals = 3;
            if (const AnalyzeEstimate* estimate = m_session.estimate(); estimate != nullptr && estimate->stc.times.size() > 1) {
                control.minimum = estimate->stc.times(0);
                control.maximum = estimate->stc.times(estimate->stc.times.size() - 1);
            }
        }
        if (std::string(id) == "analyze.view.condition") {
            control.kind = ControlDescription::Kind::Choice;
            control.choices.clear();
            if (const AnalyzeSession::File* evoked = m_session.displayed_evoked()) {
                for (std::size_t i = 0; i < evoked->content->evoked->evoked.size(); ++i) {
                    control.choices.push_back(SettingChoice{std::to_string(i), evoked->content->evoked->evoked[i].comment});
                }
            }
            if (control.choices.empty()) {
                continue;
            }
        }
        controls.push_back(std::move(control));
    }
    // Several estimates opened from files: the one shown is chosen here (analyze.results.show_estimate)
    if (const RegistryCommand* show = m_frame.commands().find("analyze.results.show_estimate")) {
        ControlDescription control;
        control.id = show->id;
        control.kind = ControlDescription::Kind::Choice;
        control.label = "Source estimate";
        control.description = show->description;
        for (const AnalyzeSession::File& file : m_session.files()) {
            // One entry per pair of hemispheres: the left file, or the right one without it
            if (file.content->kind != AnalyzeFileKind::SourceEstimate ||
                (file.content->hemisphere == 1 && std::ranges::any_of(m_session.files(), [&file](const AnalyzeSession::File& other) { return other.content->path == analyze_stc_partner(file.content->path); }))) {
                continue;
            }
            std::string name = utf8_from_path(file.content->path.filename());
            for (const char* suffix : {"-lh.stc", "-rh.stc"}) {
                if (name.ends_with(suffix)) {
                    name.resize(name.size() - std::string_view(suffix).size());
                }
            }
            control.choices.push_back(SettingChoice{file.id, name});
        }
        if (control.choices.size() > 1) {
            controls.push_back(std::move(control));
        }
    }
    // How the surfaces are shaded and the BEM coloured
    const auto choice = [](std::string id, std::string label, std::string group, std::vector<std::pair<std::string, std::string>> options) {
        ControlDescription control;
        control.id = std::move(id);
        control.kind = ControlDescription::Kind::Choice;
        control.label = std::move(label);
        control.group = std::move(group);
        for (auto& [value, text] : options) {
            control.choices.push_back(SettingChoice{std::move(value), std::move(text)});
        }
        return control;
    };
    const std::vector<std::pair<std::string, std::string>> shadings{{"standard", "Standard"}, {"holographic", "Glass"}, {"anatomical", "Anatomical"}, {"xray", "X-ray"}};
    controls.push_back(choice("views", "Views", "Surfaces", {{"1", "1"}, {"2", "2"}, {"3", "3"}, {"4", "4"}}));
    controls.push_back(choice("shading:cortex", "Cortex shading", "Surfaces", shadings));
    controls.push_back(choice("shading:bem", "BEM shading", "Surfaces", shadings));
    controls.push_back(choice("bem_color", "BEM colour", "Surfaces", {{"layers", "By layer"}, {"fixed", "Fixed"}}));
    for (const char* layer : kFormLayers) {
        ControlDescription control;
        control.id = std::string(kLayerPrefix) + layer;
        control.kind = ControlDescription::Kind::Bool;
        control.label = layer_label(layer);
        control.group = "Layers";
        controls.push_back(std::move(control));
    }
    for (const ViewFlag& flag : kViewFlags) {
        ControlDescription control;
        control.id = flag.key;
        control.kind = ControlDescription::Kind::Bool;
        control.label = flag.label;
        control.group = flag.group;
        controls.push_back(std::move(control));
    }
    // The field: which, where and with contour lines
    for (const auto& [id, label] : {std::pair<const char*, const char*>{"field:meg", "MEG field"}, std::pair<const char*, const char*>{"field:eeg", "EEG field (on the scalp)"},
                                    std::pair<const char*, const char*>{"field:contours", "Contour lines"}}) {
        ControlDescription control;
        control.id = id;
        control.kind = ControlDescription::Kind::Bool;
        control.label = label;
        control.group = "Sensor field";
        controls.push_back(std::move(control));
    }
    controls.push_back(choice("field:meg_surface", "MEG field on", "Sensor field", {{"helmet", "Helmet"}, {"scalp", "Scalp"}}));
    add_controls(*m_viewForm, controls);
    m_viewForm->add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (m_applyingForm || !value) {
            return;
        }
        if (key.starts_with(kLayerPrefix)) {
            if (const bool* visible = std::get_if<bool>(&*value)) {
                run("analyze.view.layer", JSONObject{{"layer", key.substr(std::string_view(kLayerPrefix).size())}, {"visible", *visible}});
            }
            return;
        }
        if (const auto flag = std::ranges::find(kViewFlags, key, &ViewFlag::key); flag != kViewFlags.end()) {
            if (const bool* visible = std::get_if<bool>(&*value)) {
                run(flag->command, JSONObject{{flag->parameter, std::string(flag->name)}, {"visible", *visible}});
            }
            return;
        }
        if (key == "views") {
            if (const std::string* count = std::get_if<std::string>(&*value)) {
                run("analyze.view.views", JSONObject{{"count", std::atoi(count->c_str())}});
            }
            return;
        }
        if (key.starts_with("shading:") || key == "bem_color" || key == "field:meg_surface") {
            if (const std::string* chosen = std::get_if<std::string>(&*value)) {
                if (key == "bem_color") {
                    run("analyze.view.bem_color", JSONObject{{"color", *chosen}});
                } else if (key == "field:meg_surface") {
                    run("analyze.view.field", JSONObject{{"meg_surface", *chosen}});
                } else {
                    run("analyze.view.shading", JSONObject{{"target", key.substr(8)}, {"shading", *chosen}});
                }
            }
            return;
        }
        if (key.starts_with("field:")) {
            if (const bool* on = std::get_if<bool>(&*value)) {
                run("analyze.view.field", JSONObject{{key.substr(6), *on}});
            }
            return;
        }
        if (key == "analyze.results.show_estimate") {
            if (const std::string* id = std::get_if<std::string>(&*value)) {
                run(key, JSONObject{{"id", *id}});
            }
            return;
        }
        const RegistryCommand* command = m_frame.commands().find(key);
        if (command == nullptr) {
            return;
        }
        const JSONObject properties = command->params["properties"].to_object(JSONObject());
        if (properties.empty()) {
            return;
        }
        const auto& [name, schema] = *properties.begin();
        JSONValue json;
        if (const std::string* text = std::get_if<std::string>(&*value)) {
            json = key == "analyze.view.condition" ? JSONValue(std::atoi(text->c_str())) : JSONValue(*text);
        } else if (const double* number = std::get_if<double>(&*value)) {
            json = JSONValue(*number);
        } else if (const int* whole = std::get_if<int>(&*value)) {
            json = JSONValue(*whole);
        }
        run(key, JSONObject{{name, json}});
    });
    m_viewFormView = std::make_unique<FormView>(*m_viewForm, inspector_theme(m_theme));
    m_viewFormView->set_text_metrics(&m_frame.text_metrics());
    read_view_form();
    // The inspector may still show the previous view; it is replaced in update_inspector()
    update_inspector();
}

//=============================================================================================================

void AnalyzeWindow::read_view_form()
{
    if (!m_viewForm) {
        return;
    }
    const AnalyzeViewState& view = m_session.view();
    m_applyingForm = true;
    m_viewForm->set_value("analyze.view.surface", view.surface);
    m_viewForm->set_value("analyze.view.hemisphere", view.hemisphere);
    m_viewForm->set_value("analyze.view.preset", view.preset);
    // "auto" names the map it stands for now, so picking that map by name visibly changes nothing for a reason
    if (const SettingField* colormaps = m_viewForm->field("analyze.view.colormap"); colormaps != nullptr) {
        std::vector<SettingChoice> choices = colormaps->choices;
        const AnalyzeEstimate* estimate = m_session.estimate();
        const bool negative = estimate != nullptr && estimate->stc.data.size() > 0 && estimate->stc.data.minCoeff() < 0.0;
        for (SettingChoice& choice : choices) {
            if (choice.value == "auto") {
                choice.label = estimate == nullptr ? std::string("auto") : std::format("auto ({})", viz::auto_source_colormap(negative));
            }
        }
        if (choices != colormaps->choices) {
            m_viewForm->set_choices("analyze.view.colormap", std::move(choices));
        }
    }
    m_viewForm->set_value("analyze.view.colormap", view.colormap);
    m_viewForm->set_value("analyze.view.time", view.time);
    m_viewForm->set_value("analyze.view.condition", std::to_string(view.condition));
    if (const AnalyzeEstimate* estimate = m_session.estimate(); estimate != nullptr && m_viewForm->field("analyze.results.show_estimate") != nullptr) {
        for (const AnalyzeSession::File& file : m_session.files()) {
            if (file.content->kind == AnalyzeFileKind::SourceEstimate && (file.content->path == estimate->files[0] || file.content->path == estimate->files[1])) {
                m_viewForm->set_value("analyze.results.show_estimate", file.id);
                break;
            }
        }
    }
    for (const char* layer : kFormLayers) {
        const auto found = view.layers.find(layer);
        m_viewForm->set_value(std::string(kLayerPrefix) + layer, found != view.layers.end() && found->second);
    }
    for (const ViewFlag& flag : kViewFlags) {
        m_viewForm->set_value(flag.key, view_flag(view, flag));
    }
    m_viewForm->set_value("views", std::to_string(view.views));
    m_viewForm->set_value("shading:cortex", view.cortex_shading);
    m_viewForm->set_value("shading:bem", view.bem_shading);
    m_viewForm->set_value("bem_color", view.bem_color);
    m_viewForm->set_value("field:meg", view.field_meg);
    m_viewForm->set_value("field:eeg", view.field_eeg);
    m_viewForm->set_value("field:contours", view.field_contours);
    m_viewForm->set_value("field:meg_surface", view.field_meg_surface);
    // What a layer holds is chosen while the layer is shown
    const auto layer_on = [&view](const char* layer) {
        const auto found = view.layers.find(layer);
        return found != view.layers.end() && found->second;
    };
    // A layer that changes nothing the brain or the multimodal view shows says why and what shows it
    const auto tile_shown = [this](const char* tile) {
        const std::vector<std::string>& tiles = m_frame.workspace().layout().tiles();
        return std::ranges::find(tiles, tile) != tiles.end() && !m_frame.workspace().is_hidden(tile);
    };
    const bool brainShown = tile_shown("brain");
    const bool multimodalShown = tile_shown("inspect");
    std::map<std::string, std::string> unavailable;
    for (const char* layer : kFormLayers) {
        const std::string brain = m_brain->layer_unavailable(layer);
        const std::string multimodal = m_multimodal->layer_unavailable(layer);
        std::string reason;
        if (brainShown && multimodalShown) {
            reason = brain.empty() || multimodal.empty() ? std::string() : brain;
        } else if (brainShown || multimodalShown) {
            reason = brainShown ? brain : multimodal;
        } else {
            reason = "No view of the brain in this step";
        }
        m_viewForm->set_enabled(std::string(kLayerPrefix) + layer, reason.empty(), reason);
        unavailable[layer] = reason;
    }
    // What a layer holds is chosen while the layer is shown and has something to show
    for (const ViewFlag& flag : kViewFlags) {
        const std::string_view command = flag.command;
        const char* layer = command == "analyze.view.bem_layer" ? "bem" : command == "analyze.view.sensors" ? "sensors"
                                                                                                            : "digitizer";
        const std::string& reason = unavailable[layer];
        m_viewForm->set_enabled(flag.key, layer_on(layer) && reason.empty(),
                                !reason.empty() ? layer_label(layer) + ": " + lowercase_first(reason) : std::format("Switch {} on to choose", layer_label(layer)));
    }
    // The colour map is the estimate's
    m_viewForm->set_enabled("analyze.view.colormap", m_session.estimate() != nullptr, "No source estimate: compute one in the Inverse step or open an -lh.stc");
    // How the BEM is shaded and coloured matters while it is shown
    for (const char* key : {"shading:bem", "bem_color"}) {
        const std::string& reason = unavailable["bem"];
        m_viewForm->set_enabled(key, layer_on("bem") && reason.empty(), !reason.empty() ? "BEM surfaces: " + lowercase_first(reason) : std::string("Switch BEM surfaces on to choose"));
    }
    for (const char* key : {"field:meg", "field:eeg", "field:contours", "field:meg_surface"}) {
        // The field's own choices stay open while they are why it shows nothing
        const std::string& reason = unavailable["field"];
        const bool choosing = reason.starts_with("Choose") || reason.starts_with("Lies on");
        m_viewForm->set_enabled(key, layer_on("field") && (reason.empty() || choosing),
                                !reason.empty() && !choosing ? "Sensor field: " + lowercase_first(reason) : std::string("Switch Sensor field on to choose"));
    }
    m_applyingForm = false;
}

//=============================================================================================================

void AnalyzeWindow::build_step_form()
{
    const auto found = std::ranges::find(analyze_steps(), m_session.step(), &AnalyzeStep::id);
    if (found != analyze_steps().end() && found->id == "anatomy") {
        build_anatomy_form();
        return;
    }
    if (found != analyze_steps().end() && found->id == "alignment") {
        build_alignment_form();
        return;
    }
    if (found != analyze_steps().end() &&
        (found->id == "forward" || found->id == "covariance" || found->id == "inverse" || found->id == "labels" || found->id == "morph" || found->id == "movie" || found->id == "dipoles")) {
        build_cookbook_form(found->id);
        return;
    }
    if (found == analyze_steps().end() || found->available) {
        if (is_step_panel(m_sidePanel)) {
            m_sidePanel.clear();
            m_frame.shell().set_side_panel({}, nullptr);
        }
        m_frame.shell().set_rail(rail_entries(), rail_active());
        return;
    }
    // A step of a later package says what it will do, and does nothing yet
    m_cookbook->set_step(found->id);
    m_sidePanel = "step";
    m_frame.shell().set_rail(rail_entries(), rail_active());
    m_frame.shell().set_side_panel("The MNE cookbook", m_cookbookStepView.get());
}

//=============================================================================================================

void AnalyzeWindow::build_anatomy_form()
{
    // The Anatomy step: what the subject has, the controls of every analyze.anatomy.* command generated from its schema
    // with a button that runs it, and the job running
    // The old view unregisters from its form when it goes, so it must go first: locals end in reverse order
    const auto previousForm = std::move(m_anatomyForm);
    const auto previousView = std::move(m_anatomyFormView);
    // What was entered stays when the panel is made again
    std::map<std::string, SettingValue> entered;
    if (previousForm) {
        for (const auto& [key, value] : previousForm->values()) {
            if (key.contains('|') && !key.ends_with("|run") && !key.ends_with("|result")) {
                entered[key] = value;
            }
        }
    }
    m_anatomyForm = std::make_unique<SettingsForm>();
    SettingsForm& form = *m_anatomyForm;
    const CommandOutcome status = m_application.run("analyze.anatomy.status");
    const JSONObject state = status ? status->to_object(JSONObject()) : JSONObject();
    const JSONObject inputs = state["inputs"].to_object(JSONObject());
    const auto has = [&inputs](const char* file) {
        return inputs[file].to_bool(false);
    };

    const std::string subjectGroup = "Subject";
    if (m_session.subject().empty()) {
        form.add_info("anatomy.subject", "Subject", "No subject is open: open one (File \xE2\x80\xBA Open Subject) or the MNE sample data", subjectGroup);
        form.set_tone("anatomy.subject", SettingField::Tone::Warning);
    } else {
        form.add_info("anatomy.subject", "Subject", std::format("{} \xC2\xB7 {}", m_session.subject().name, utf8_from_path(m_session.subject().subjects_dir)),
                      subjectGroup);
        const bool cortex = has("surf/lh.white") && has("surf/rh.white") && has("surf/lh.sphere") && has("surf/rh.sphere");
        form.add_info("anatomy.cortex", "Cortex", cortex ? "?h.white and ?h.sphere of recon-all" : "No ?h.white or ?h.sphere: run recon-all", subjectGroup);
        form.set_tone("anatomy.cortex", cortex ? SettingField::Tone::Positive : SettingField::Tone::Warning);
        const bool bem = has("bem/inner_skull.surf") && has("bem/outer_skull.surf") && has("bem/outer_skin.surf");
        form.add_info("anatomy.bem", "BEM surfaces",
                      bem ? "inner skull, outer skull and outer skin in bem/" : (has("bem/inner_skull.surf") ? "inner skull only: one layer" : "None: run the watershed"),
                      subjectGroup);
        form.set_tone("anatomy.bem", bem ? SettingField::Tone::Positive : SettingField::Tone::Warning);
        form.add_info("anatomy.scalp", "Scalp", has("surf/lh.seghead") ? "surf/lh.seghead of mkheadsurf" : "No lh.seghead: mkheadsurf makes it", subjectGroup);
        form.set_tone("anatomy.scalp", has("surf/lh.seghead") ? SettingField::Tone::Positive : SettingField::Tone::Normal);
    }
    form.add_info("anatomy.job", "Job", "Idle", "Running");
    form.add_action("anatomy.cancel", "Cancel", "Running");

    const auto add_command = [&](const std::string& id, const std::string& group, const std::string& result) {
        add_command_controls(form, id, group, result,
                             !m_session.subject().empty() || id == "analyze.anatomy.recon_all" || id == "analyze.anatomy.bem_solution" ? std::string() : std::string(kNoSubject));
    };
    const auto opened = [&state](const char* key) {
        const JSONObject file = state[key].to_object(JSONObject());
        return file.empty() ? std::string() : std::format("{} ({})", utf8_from_path(path_from_utf8(file["file"].to_std_string()).filename()), file["id"].to_std_string());
    };
    add_command("analyze.anatomy.source_space", "1 \xC2\xB7 Source space", opened("source_space"));
    add_command("analyze.anatomy.bem_model", "2 \xC2\xB7 BEM model", opened("bem_model"));
    add_command("analyze.anatomy.bem_solution", "3 \xC2\xB7 BEM solution", opened("bem_solution"));
    add_command("analyze.anatomy.head", "4 \xC2\xB7 Head surface", opened("head"));

    const AnalyzeFreeSurfer freesurfer = analyze_freesurfer();
    const std::string fsGroup = "FreeSurfer";
    form.add_info("anatomy.freesurfer", "FreeSurfer", freesurfer.explanation().empty() ? utf8_from_path(freesurfer.home) : freesurfer.explanation(), fsGroup);
    form.set_tone("anatomy.freesurfer", freesurfer.explanation().empty() ? SettingField::Tone::Positive : SettingField::Tone::Normal);
    add_command("analyze.anatomy.watershed", fsGroup, {});
    add_command("analyze.anatomy.recon_all", fsGroup, {});
    form.set_enabled("analyze.anatomy.watershed|run", freesurfer.has("mri_watershed") && !m_session.subject().empty(),
                     !freesurfer.has("mri_watershed") ? "Needs FreeSurfer's mri_watershed: " + lowercase_first(freesurfer.explanation()) : std::string(kNoSubject));
    form.set_enabled("analyze.anatomy.recon_all|run", freesurfer.has("recon-all"), "Needs FreeSurfer's recon-all: " + lowercase_first(freesurfer.explanation()));

    for (const auto& [key, value] : entered) {
        if (form.field(key) != nullptr) {
            form.set_value(key, value);
        }
    }
    form.add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        if (key == "anatomy.cancel") {
            m_application.post([this]() { run("app.cancel"); });
            return;
        }
        if (m_anatomyForm != nullptr) {
            run_form_command(*m_anatomyForm, key);
        }
    });
    m_anatomyFormView = std::make_unique<FormView>(form, inspector_theme(m_theme));
    m_anatomyFormView->set_text_metrics(&m_frame.text_metrics());
    m_sidePanel = "anatomy";
    m_frame.shell().set_rail(rail_entries(), rail_active());
    m_frame.shell().set_side_panel("Anatomy", m_anatomyFormView.get());
    update_anatomy_form();
}

//=============================================================================================================

void AnalyzeWindow::update_anatomy_form()
{
    if (!m_anatomyForm || m_sidePanel != "anatomy") {
        return;
    }
    show_job(*m_anatomyForm, "anatomy.job", "anatomy.cancel", "anatomy");
}

//=============================================================================================================

void AnalyzeWindow::build_alignment_form()
{
    // The Alignment step: the points, MRI fiducials, fits and adjustments of the coregistration, each generated from
    // the schema of its analyze.coreg.* command with a button that runs it; the distances; the job running
    // The old view unregisters from its form when it goes, so it must go first: locals end in reverse order
    const auto previousForm = std::move(m_alignmentForm);
    const auto previousView = std::move(m_alignmentFormView);
    std::map<std::string, SettingValue> entered;
    if (previousForm) {
        for (const auto& [key, value] : previousForm->values()) {
            if (key.contains('|') && !key.ends_with("|run") && !key.ends_with("|result")) {
                entered[key] = value;
            }
        }
    }
    m_alignmentForm = std::make_unique<SettingsForm>();
    SettingsForm& form = *m_alignmentForm;
    const AnalyzeCoregistration& coreg = m_session.coregistration();
    const bool subject = !m_session.subject().empty();

    const std::string pointsGroup = "Digitized points";
    if (!subject) {
        form.add_info("coreg.subject", "Subject", "No subject is open: open one (File \xE2\x80\xBA Open Subject) or the MNE sample data", pointsGroup);
        form.set_tone("coreg.subject", SettingField::Tone::Warning);
    }
    form.add_info("coreg.points", "Points", "None loaded", pointsGroup);
    form.add_info("coreg.scalp", "Scalp", "", pointsGroup);
    add_command_controls(form, "analyze.coreg.digitization", pointsGroup, {}, subject ? std::string() : std::string(kNoSubject));

    const std::string fiducialsGroup = "MRI fiducials";
    form.add_info("coreg.fiducials", "Fiducials", "", fiducialsGroup);
    form.add_info("coreg.fid", "To digitized", "", fiducialsGroup);
    form.add_info("coreg.fid_scalp", "Off the scalp", "", fiducialsGroup);
    add_command_controls(form, "analyze.coreg.fiducials", fiducialsGroup, {}, subject ? std::string() : std::string(kNoSubject));
    form.add_choice("coreg.pick", "Click sets",
                    {SettingChoice{"", "Nothing"}, SettingChoice{"lpa", "LPA"}, SettingChoice{"nasion", "Nasion"}, SettingChoice{"rpa", "RPA"}}, m_pickFiducial, fiducialsGroup);
    add_command_controls(form, "analyze.coreg.fiducials.save", fiducialsGroup, {}, coreg.mri_fiducials ? std::string() : std::string(kNoFiducials));

    add_command_controls(form, "analyze.coreg.fit_fiducials", "1 \xC2\xB7 Fit to the fiducials", {}, coreg.active() ? std::string() : std::string(kNoPoints));
    add_command_controls(form, "analyze.coreg.fit_icp", "2 \xC2\xB7 Fit to the head shape", {}, coreg.active() ? std::string() : std::string(kNoPoints));
    add_command_controls(form, "analyze.coreg.omit", "3 \xC2\xB7 Omit distant points", {}, coreg.active() ? std::string() : std::string(kNoPoints));
    form.add_info("coreg.job", "Job", "Idle", "2 \xC2\xB7 Fit to the head shape");
    form.add_action("coreg.cancel", "Cancel", "2 \xC2\xB7 Fit to the head shape");

    const std::string distancesGroup = "Distances to the scalp";
    for (const auto& [key, label] : std::vector<std::pair<std::string, std::string>>{{"coreg.distances", "All points"},
                                                                                     {"coreg.hsp", "Head shape"},
                                                                                     {"coreg.eeg", "EEG"},
                                                                                     {"coreg.hpi", "HPI"},
                                                                                     {"coreg.fid_digitized", "Fiducials"}}) {
        form.add_info(key, label, "", distancesGroup);
    }

    const std::string adjustGroup = "Adjust";
    add_command_controls(form, "analyze.coreg.nudge", adjustGroup, {}, coreg.active() ? std::string() : std::string(kNoPoints));
    add_command_controls(form, "analyze.coreg.trans", adjustGroup, {}, coreg.active() ? std::string() : std::string(kNoPoints));
    add_command_controls(form, "analyze.coreg.reset", adjustGroup, {}, coreg.active() ? std::string() : std::string(kNoPoints));
    add_command_controls(form, "analyze.coreg.save", "Save", {}, coreg.active() ? std::string() : std::string(kNoPoints));

    for (const auto& [key, value] : entered) {
        if (form.field(key) != nullptr) {
            form.set_value(key, value);
        }
    }
    form.add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (key == "coreg.cancel") {
            m_application.post([this]() { run("app.cancel"); });
            return;
        }
        if (key == "coreg.pick") {
            const std::string* picked = value ? std::get_if<std::string>(&*value) : nullptr;
            m_pickFiducial = picked != nullptr ? *picked : std::string();
            return;
        }
        if (m_alignmentForm != nullptr) {
            run_form_command(*m_alignmentForm, key);
        }
    });
    m_alignmentFormView = std::make_unique<FormView>(form, inspector_theme(m_theme));
    m_alignmentFormView->set_text_metrics(&m_frame.text_metrics());
    m_sidePanel = "alignment";
    m_frame.shell().set_rail(rail_entries(), rail_active());
    m_frame.shell().set_side_panel("Alignment", m_alignmentFormView.get());
    update_alignment_form();
}

//=============================================================================================================

void AnalyzeWindow::update_alignment_form()
{
    if (!m_alignmentForm || m_sidePanel != "alignment") {
        return;
    }
    SettingsForm& form = *m_alignmentForm;
    show_job(form, "coreg.job", "coreg.cancel", "alignment");
    const AnalyzeCoregistration& coreg = m_session.coregistration();
    const JSONObject status = coreg.status();
    const JSONObject points = status["points"].to_object(JSONObject());
    if (coreg.active()) {
        form.set_value("coreg.points", std::format("{} \xC2\xB7 {} head shape ({} left out), {} EEG, {} HPI", utf8_from_path(coreg.digitization.filename()), points["hsp"].to_integer(), points["omitted"].to_integer(), points["eeg"].to_integer(), points["hpi"].to_integer()));
        form.set_tone("coreg.points", SettingField::Tone::Positive);
        form.set_value("coreg.scalp", std::format("{} ({} vertices) \xC2\xB7 shown: {}", utf8_from_path(coreg.scalp.filename()), coreg.fit->scalp().rows(), utf8_from_path(coreg.head_file.filename())));
    }
    if (coreg.mri_fiducials) {
        const std::string source = coreg.fiducials_source == "estimated" ? std::string("estimated through fsaverage")
            : coreg.fiducials_source == "picked"                         ? std::string("picked")
                                                                         : utf8_from_path(coreg.fiducials_file.filename());
        form.set_value("coreg.fiducials", source);
        form.set_tone("coreg.fiducials", coreg.fiducials_source == "estimated" ? SettingField::Tone::Warning : SettingField::Tone::Positive);
    }
    // LPA, nasion and RPA in a line that fits the panel: whole millimetres from 10 mm on
    const auto fiducial_mm = [](double lpa, double nasion, double rpa) {
        const auto mm = [](double v) {
            return v >= 10.0 ? std::format("{:.0f}", v) : std::format("{:.1f}", v);
        };
        return std::format("LPA {}, nasion {}, RPA {} mm", mm(lpa), mm(nasion), mm(rpa));
    };
    const auto stats = [](const JSONObject& json) {
        return json["n"].to_integer() == 0 ? std::string("\xE2\x80\x94")
                                           : std::format("{:.1f} / {:.1f} / {:.1f} mm (n = {})", json["mean"].to_double(), json["median"].to_double(), json["max"].to_double(),
                                                         json["n"].to_integer());
    };
    if (coreg.active()) {
        const JSONObject all = status["distances_mm"].to_object(JSONObject());
        const JSONObject kinds = status["distances_by_kind_mm"].to_object(JSONObject());
        form.set_value("coreg.distances", "mean / median / max: " + stats(all));
        const double mean = all["mean"].to_double();
        form.set_tone("coreg.distances", mean <= 2.5 ? SettingField::Tone::Positive : (mean <= 5.0 ? SettingField::Tone::Normal : SettingField::Tone::Warning));
        form.set_value("coreg.hsp", stats(kinds["hsp"].to_object(JSONObject())));
        form.set_value("coreg.eeg", stats(kinds["eeg"].to_object(JSONObject())));
        form.set_value("coreg.hpi", stats(kinds["hpi"].to_object(JSONObject())));
        // The digitized fiducials: how far each lies from the scalp, and from its MRI fiducial through the transform
        form.set_value("coreg.fid_digitized", fiducial_mm(kinds["lpa"]["mean"].to_double(), kinds["nasion"]["mean"].to_double(), kinds["rpa"]["mean"].to_double()));
        const JSONObject fid = status["fiducial_distances_mm"].to_object(JSONObject());
        form.set_value("coreg.fid", fiducial_mm(fid["lpa"].to_double(), fid["nasion"].to_double(), fid["rpa"].to_double()));
    }
    if (const JSONObject off = status["mri_fiducials_off_scalp_mm"].to_object(JSONObject()); !off.empty()) {
        form.set_value("coreg.fid_scalp", fiducial_mm(off["lpa"].to_double(), off["nasion"].to_double(), off["rpa"].to_double()));
    }
    const bool running = m_job && m_job->state == JobState::Running;
    for (const char* id : {"analyze.coreg.fit_fiducials", "analyze.coreg.fit_icp", "analyze.coreg.omit", "analyze.coreg.nudge", "analyze.coreg.trans", "analyze.coreg.reset",
                           "analyze.coreg.save"}) {
        form.set_enabled(std::string(id) + "|run", coreg.active() && !running, !coreg.active() ? std::string(kNoPoints) : std::string("A job runs: wait for it or cancel it"));
    }
    form.set_enabled("analyze.coreg.fiducials.save|run", coreg.mri_fiducials.has_value(), kNoFiducials);
}

//=============================================================================================================

bool AnalyzeWindow::pick_fiducial(const Eigen::Vector3d& point)
{
    if (m_pickFiducial.empty() || m_session.step() != "alignment") {
        return false;
    }
    run("analyze.coreg.fiducial", JSONObject{{"fiducial", m_pickFiducial}, {"x", point.x() * 1000.0}, {"y", point.y() * 1000.0}, {"z", point.z() * 1000.0}});
    return true;
}

//=============================================================================================================

void AnalyzeWindow::build_cookbook_form(const std::string& step)
{
    // A step of A4: what it would use or has made, the controls of its commands generated from their schemas with a
    // button that runs each, and the job running. The old view goes before its form (locals end in reverse order).
    const auto previousForm = std::move(m_stepForm);
    const auto previousView = std::move(m_stepFormView);
    std::map<std::string, SettingValue> entered;
    if (previousForm && m_sidePanel == "cookbook." + step) {
        for (const auto& [key, value] : previousForm->values()) {
            if (key.contains('|') && !key.ends_with("|run") && !key.ends_with("|result")) {
                entered[key] = value;
            }
        }
    }
    m_stepForm = std::make_unique<SettingsForm>();
    SettingsForm& form = *m_stepForm;
    const auto file_text = [](const JSONValue& file) {
        const JSONObject object = file.to_object(JSONObject());
        return object.empty() ? std::string() : std::format("{} ({})", utf8_from_path(path_from_utf8(object["file"].to_std_string()).filename()), object["id"].to_std_string());
    };
    const auto info = [&form](const std::string& key, const std::string& label, const std::string& value, const std::string& missing, const std::string& group) {
        form.add_info(key, label, value.empty() ? missing : value, group);
        form.set_tone(key, value.empty() ? SettingField::Tone::Warning : SettingField::Tone::Positive);
    };
    const AnalyzeEstimate* estimate = m_session.estimate();
    const std::string estimateText =
        estimate ? std::format("{} \xC2\xB7 {} \xC2\xB7 {}{}", estimate->method, estimate->condition, estimate->subject.empty() ? std::string("from files") : estimate->subject,
                               estimate->normal ? " \xC2\xB7 normal" : "")
                 : std::string();
    std::string title;
    if (step == "forward") {
        title = "Forward solution";
        const CommandOutcome status = m_application.run("analyze.forward.status");
        const JSONValue state = status ? *status : JSONValue();
        const std::string inputs = "Inputs";
        info("forward.src", "Source space", file_text(state["source_space"]), "None: set one up in the Anatomy step", inputs);
        info("forward.bem", "BEM solution", file_text(state["bem_solution"]), "None: compute one in the Anatomy step", inputs);
        info("forward.meas", "Measurement", file_text(state["measurement"]), "None: open the raw data or the evoked responses", inputs);
        info("forward.trans", "Head \xE2\x86\x92 MRI", state["transform"].to_std_string(), "None: align in the Alignment step or open a -trans.fif", inputs);
        add_command_controls(form, "analyze.forward.compute", "Compute", file_text(state["forward"]), {});
    } else if (step == "covariance") {
        title = "Noise covariance";
        const AnalyzeSession::File* raw = m_session.latest(AnalyzeFileKind::Raw);
        info("covariance.raw", "Raw data", raw ? utf8_from_path(raw->content->path.filename()) : std::string(), "None: open the raw data or an empty-room recording", "Inputs");
        const AnalyzeSession::File* cov = m_session.latest(AnalyzeFileKind::Covariance);
        // The estimator the last computation kept and the log-likelihood of each method tried
        const auto* last = cov && !cov->processing.empty() ? &cov->processing[cov->processing.size() - 1] : nullptr;
        const auto estimator = last && (*last)["op_type"].to_string() == "analyze.covariance.compute" ? analyze_covariance_summary((*last)["result"]) : std::string();
        info("covariance.estimator", "Estimator", estimator, "None computed here yet", "Compute");
        const std::string noRaw = raw != nullptr ? std::string() : std::string("Needs raw data: open a raw recording or an empty-room recording");
        add_command_controls(form, "analyze.covariance.compute", "Compute", cov ? std::format("{} ({})", utf8_from_path(cov->content->path.filename()), cov->id) : std::string(),
                             noRaw);
        const AnalyzeSession::File* evoked = m_session.latest(AnalyzeFileKind::Evoked);
        add_command_controls(form, "analyze.evoked.average", "Evoked response", evoked ? std::format("{} ({})", utf8_from_path(evoked->content->path.filename()), evoked->id) : std::string(),
                             noRaw);
    } else if (step == "inverse") {
        title = "Inverse operator";
        const AnalyzeSession::File* fwd = m_session.latest(AnalyzeFileKind::Forward);
        const AnalyzeSession::File* cov = m_session.latest(AnalyzeFileKind::Covariance);
        const AnalyzeSession::File* inv = m_session.latest(AnalyzeFileKind::Inverse);
        info("inverse.fwd", "Forward solution", fwd ? utf8_from_path(fwd->content->path.filename()) : std::string(), "None: compute one in the Forward step", "Inputs");
        info("inverse.cov", "Noise covariance", cov ? utf8_from_path(cov->content->path.filename()) : std::string(), "None: compute one in the Covariance step", "Inputs");
        const std::string missing = fwd == nullptr && cov == nullptr ? "Needs a forward solution (Forward step) and a noise covariance (Covariance step)"
            : fwd == nullptr                                         ? "Needs a forward solution: compute one in the Forward step or open a -fwd.fif"
            : cov == nullptr                                         ? "Needs a noise covariance: compute one in the Covariance step or open a -cov.fif"
                                                                     : "";
        add_command_controls(form, "analyze.inverse.make", "Make", inv ? std::format("{} ({})", utf8_from_path(inv->content->path.filename()), inv->id) : std::string(), missing);
        add_command_controls(form, "analyze.results.apply_inverse", "Apply", estimateText,
                             inv != nullptr ? std::string() : std::string("Needs an inverse operator: make one above or open an -inv.fif"));
    } else if (step == "labels") {
        title = "Labels";
        info("labels.estimate", "Estimate", estimateText, "None: compute one (pick_ori normal for the flips)", "Inputs");
        const AnalyzeLabelCourses* courses = m_session.label_courses();
        add_command_controls(form, "analyze.labels.time_courses", "Time courses",
                             courses ? std::format("{} label(s) \xC2\xB7 {}", courses->labels.size(), courses->modes.size()) : std::string(),
                             estimate != nullptr ? std::string() : std::string(kNoEstimate));
    } else if (step == "morph") {
        title = "Morph";
        info("morph.estimate", "Estimate", estimateText, "None: compute one in the Inverse or Results step", "Inputs");
        add_command_controls(form, "analyze.morph.compute", "Morph", m_session.morph_other_subject().empty() ? std::string() : std::format("shown on {}", m_session.subject().name),
                             estimate == nullptr            ? std::string(kNoEstimate)
                                 : estimate->src == nullptr ? std::string("The estimate has no source space to morph from: compute it with an inverse operator")
                                 : m_session.morph_shown()  ? std::string("The morphed estimate is shown: show the subject's own to morph again")
                                                            : std::string());
        add_command_controls(form, "analyze.morph.show", "Show", {},
                             m_session.morph_other_subject().empty() ? std::string("Nothing morphed yet: morph the estimate above") : std::string());
    } else if (step == "dipoles") {
        title = "Dipoles";
        const AnalyzeSession::File* evoked = m_session.latest(AnalyzeFileKind::Evoked);
        const AnalyzeSession::File* cov = m_session.latest(AnalyzeFileKind::Covariance);
        const std::string inputs = "Inputs";
        info("dipoles.evoked", "Evoked responses", evoked ? utf8_from_path(evoked->content->path.filename()) : std::string(), "None: open an -ave.fif or the sample data", inputs);
        if (cov != nullptr) {
            info("dipoles.cov", "Noise covariance", utf8_from_path(cov->content->path.filename()), {}, inputs);
        } else {
            form.add_info("dipoles.cov", "Noise covariance", "The one opened last, else <stem>-cov.fif next to the responses", inputs);
        }
        info("dipoles.trans", "Head \xE2\x86\x92 MRI", m_session.head_to_mri_source(), "None: align in the Alignment step or open a -trans.fif (needed for the BEM)", inputs);
        const AnalyzeSession::File* fwd = m_session.latest(AnalyzeFileKind::Forward);
        if (fwd != nullptr) {
            info("dipoles.fwd", "Forward solution", utf8_from_path(fwd->content->path.filename()), {}, inputs);
        } else {
            form.add_info("dipoles.fwd", "Forward solution", "For MUSIC: the one opened last, else <stem>-meg-eeg-oct-6-fwd.fif next to the responses", inputs);
        }
        const AnalyzeDipoles* dipoles = m_session.dipoles();
        const bool scanned = dipoles != nullptr && !dipoles->courses.empty() && dipoles->method != "refit";
        const std::string fitted = dipoles ? m_dipoleFigure->title() : std::string();
        const std::string noEvoked = evoked != nullptr ? std::string() : std::string("Needs evoked responses: open an -ave.fif or the sample data");
        add_command_controls(form, "analyze.dipoles.fit", "Fit", scanned || (dipoles && dipoles->method == "refit") ? std::string() : fitted, noEvoked);
        add_command_controls(form, "analyze.dipoles.music", "MUSIC", scanned ? fitted : std::string(), noEvoked);
        add_command_controls(form, "analyze.dipoles.select", "Select", {}, dipoles != nullptr ? std::string() : std::string("No dipoles yet: fit them above"));
        // The kept dipoles, compared and refitted together
        const std::size_t keptCount = dipoles != nullptr ? dipoles->kept.size() : 0;
        add_command_controls(form, "analyze.dipoles.keep", "Kept dipoles", {}, dipoles != nullptr ? std::string() : std::string("No dipoles yet: fit them above"));
        for (std::size_t k = 0; k < keptCount; ++k) {
            const AnalyzeKeptDipole& kept = dipoles->kept[k];
            const AnalyzeDipolePlace place = m_session.place_of(kept.dipole);
            const std::string where = place.vertex >= 0 ? std::format(" \xC2\xB7 {} {}", place.hemisphere == 0 ? "lh" : "rh", place.label) : std::string();
            form.add_info(std::format("dipoles.kept.{}", k), std::format("{}", k + 1), std::format("{} \xC2\xB7 {:.1f} %{}", kept.name, kept.dipole.good * 100.0f, where), "Kept dipoles");
        }
        add_command_controls(form, "analyze.dipoles.refit", "Refit", dipoles != nullptr && dipoles->method == "refit" ? fitted : std::string(),
                             keptCount > 0 ? std::string() : std::string("No dipoles kept: keep the selected one above"));
        add_command_controls(form, "analyze.dipoles.forget", "Forget", {}, keptCount > 0 ? std::string() : std::string("No dipoles kept"));
        add_command_controls(form, "analyze.dipoles.save", "Save", dipoles && !dipoles->file.empty() ? utf8_from_path(dipoles->file.filename()) : std::string(),
                             dipoles != nullptr ? std::string() : std::string("No dipoles yet: fit them above"));
        add_command_controls(form, "analyze.dipoles.load", "Load", {}, {});
    } else if (step == "movie") {
        title = "Movie";
        info("movie.estimate", "Estimate", estimateText, "None: compute one in the Inverse or Results step", "Inputs");
        add_command_controls(form, "analyze.movie.export", "Export", m_lastMovie ? (*m_lastMovie)["animation"].to_std_string() : std::string(),
                             estimate != nullptr ? std::string() : std::string(kNoEstimate));
    }
    form.add_info("cookbook.job", "Job", "Idle", "Running");
    form.add_action("cookbook.cancel", "Cancel", "Running");
    for (const auto& [key, value] : entered) {
        if (form.field(key) != nullptr) {
            form.set_value(key, value);
        }
    }
    form.add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        if (key == "cookbook.cancel") {
            m_application.post([this]() { run("app.cancel"); });
            return;
        }
        if (m_stepForm != nullptr) {
            run_form_command(*m_stepForm, key);
        }
    });
    m_stepFormView = std::make_unique<FormView>(form, inspector_theme(m_theme));
    m_stepFormView->set_text_metrics(&m_frame.text_metrics());
    m_sidePanel = "cookbook." + step;
    m_frame.shell().set_rail(rail_entries(), rail_active());
    m_frame.shell().set_side_panel(title, m_stepFormView.get());
    update_cookbook_form();
}

//=============================================================================================================

void AnalyzeWindow::update_cookbook_form()
{
    if (!m_stepForm || !m_sidePanel.starts_with("cookbook.")) {
        return;
    }
    show_job(*m_stepForm, "cookbook.job", "cookbook.cancel", m_sidePanel.substr(9));
}

//=============================================================================================================

void AnalyzeWindow::register_comparison_command()
{
    CommandEntry entry;
    entry.id = "analyze.history.compare";
    entry.label = "Compare evoked branches";
    entry.group = "History";
    entry.description = "Overlay one good EEG or MEG channel from the selected average and another branch of the same recording and events. Each uses its own sample times and a through-zero baseline. Pass three empty strings to clear.";
    entry.params = analyze_object_schema(JSONObject{{"result", analyze_file_property("Selected average", "Selected average ID.").without({"default"})},
                                                    {"reference", analyze_file_property("Compare with", "Other open average ID.").without({"default"})},
                                                    {"channel", JSONObject{{"type", "string"}, {"title", "Channel"}, {"description", "Exact good channel name shared by the two averages."}}}},
                                         {"result", "reference", "channel"});
    entry.result = analyze_result_schema("Branch IDs, channel, SI unit, sampling rates and nearest native samples at the cursor. Empty when cleared.");
    entry.effects = EffectConfigure;
    entry.examples = {JSONObject{{"result", "f4"}, {"reference", "f7"}, {"channel", "MEG 0113"}}};
    entry.handler = [this](const JSONObject& params) -> CommandOutcome {
        if (auto compared = m_evokedFigure->compare(params["result"].to_std_string(), params["reference"].to_std_string(), params["channel"].to_std_string()); !compared) {
            return std::unexpected(analyze_error_of(compared.error(), "Select one average in Files and choose its reference and channel in History."));
        }
        const auto status = m_evokedFigure->comparison();
        if (!status.empty()) {
            m_frame.workspace().show_tile("evoked");
            m_frame.workspace().focus_tile("evoked");
        }
        return status;
    };
    if (auto added = m_application.add_command(std::move(entry)); !added) {
        m_frame.notify("analyze.history.compare", added.error().message, StatusSeverity::Negative);
    }
}

//=============================================================================================================

void AnalyzeWindow::register_movie_command()
{
    // The estimate over time on the brain: every frame drawn by the window on its own thread, written by the job
    CommandEntry movie;
    movie.id = "analyze.movie.export";
    movie.label = "Export a movie";
    movie.group = "Movie";
    movie.menu_path = "Movie/Export Movie\xE2\x80\xA6";
    movie.description = "Draws the estimate on the brain tile over time, as mne.viz.Brain.save_movie does: one frame every step from tmin to tmax (the "
                        "sample nearest each time), written as numbered PNG frames and an animated PNG that plays them in a loop, into a folder next to the "
                        "evoked responses (<stem>-<method>-<condition>-<subject>-movie). The view keeps its time.";
    movie.params = JSONObject{
        {"type", "object"},
        {"properties",
         JSONObject{{"tmin", JSONObject{{"type", "number"}, {"title", "Start"}, {"default", 0.0}, {"minimum", -5.0}, {"maximum", 60.0}, {"x-unit", "s"}, {"description", "Time of the first frame, s."}}},
                    {"tmax", JSONObject{{"type", "number"}, {"title", "End"}, {"default", 0.2}, {"minimum", -5.0}, {"maximum", 60.0}, {"x-unit", "s"}, {"description", "Time of the last frame, s."}}},
                    {"step", JSONObject{{"type", "number"}, {"title", "Step"}, {"default", 0.01}, {"minimum", 0.001}, {"maximum", 10.0}, {"x-unit", "s"}, {"description", "Time between frames, s."}}},
                    {"width", JSONObject{{"type", "integer"}, {"title", "Width"}, {"default", 800}, {"minimum", 64}, {"maximum", 3840}, {"description", "Width of a frame in pixels."}}},
                    {"height", JSONObject{{"type", "integer"}, {"title", "Height"}, {"default", 600}, {"minimum", 64}, {"maximum", 2160}, {"description", "Height of a frame in pixels."}}},
                    {"delay_ms",
                     JSONObject{{"type", "integer"}, {"title", "Frame time"}, {"default", 100}, {"minimum", 10}, {"maximum", 5000}, {"x-unit", "ms"}, {"description", "How long the animation shows each frame."}}},
                    {"folder", JSONObject{{"type", "string"}, {"title", "Folder"}, {"default", ""}, {"description", "Where to write it; empty for a folder next to the evoked responses."}}},
                    {"overwrite", JSONObject{{"type", "boolean"}, {"title", "Overwrite"}, {"default", false}, {"description", "Replace a movie that exists."}}}}},
        {"additionalProperties", false}};
    movie.result = JSONObject{{"type", "object"}, {"description", "{\"job\", \"label\"}; the job's result: {\"folder\", \"frames\", \"times_ms\", \"files\", \"animation\"}"}};
    movie.effects = EffectWriteFile;
    movie.examples = {JSONObject{}, JSONObject{{"tmin", 0.05}, {"tmax", 0.15}, {"step", 0.005}, {"width", 640}, {"height", 480}, {"overwrite", true}}};
    const auto plan = [this](const JSONObject& params) -> std::expected<JobPlan, CommandError> {
        const AnalyzeEstimate* estimate = m_session.estimate();
        if (estimate == nullptr || !m_tilesShown) {
            return std::unexpected(CommandError{"not_found", "no source estimate is shown", "compute one (analyze.results.apply_inverse)"});
        }
        const std::vector<Eigen::Index> samples = analyze_movie_samples(estimate->stc.times, params["tmin"].to_double(0.0), params["tmax"].to_double(0.2), params["step"].to_double(0.01));
        if (samples.empty() || samples.size() > 600) {
            return std::unexpected(CommandError{"invalid_params", std::format("the window gives {} frames", samples.size()), "1 to 600 frames: choose tmin, tmax and step within the estimate"});
        }
        const AnalyzeSession::File* evoked = m_session.file(estimate->evoked_id);
        const std::filesystem::path near = evoked ? evoked->content->path : (estimate->files[0].empty() ? std::filesystem::current_path() : estimate->files[0]);
        const std::string given = params["folder"].to_std_string();
        const std::filesystem::path folder =
            given.empty() ? path_from_utf8(utf8_from_path(analyze_morph_file(near, estimate->method, estimate->condition.empty() ? "estimate" : estimate->condition,
                                                                             estimate->subject.empty() ? "files" : estimate->subject)) +
                                           "-movie")
                          : path_from_utf8(given);
        std::error_code error;
        if (std::filesystem::exists(folder / "movie.png", error) && !params["overwrite"].to_bool(false)) {
            return std::unexpected(CommandError{"exists", std::format("{} holds a movie", utf8_from_path(folder)), "Allow overwrite, or give another folder."});
        }
        std::filesystem::create_directories(folder, error);
        if (!std::filesystem::is_directory(folder, error)) {
            return std::unexpected(CommandError{"io_error", std::format("cannot make {}", utf8_from_path(folder)), {}});
        }
        std::vector<double> times;
        for (const Eigen::Index sample : samples) {
            times.push_back(estimate->stc.times(sample));
        }
        const int width = static_cast<int>(params["width"].to_integer(800));
        const int height = static_cast<int>(params["height"].to_integer(600));
        const int delay = static_cast<int>(params["delay_ms"].to_integer(100));
        const std::string caption = std::format("{} {} on {}", estimate->method, estimate->condition, estimate->subject.empty() ? std::string("the cortex") : estimate->subject);
        const double shownTime = m_session.view().time;
        JobPlan job;
        job.label = std::format("Exporting a movie of {} frames", times.size());
        // A frame: the view goes to its time on the window's thread and the brain tile is drawn there
        job.work = [this, application = &m_application, alive = std::weak_ptr<bool>(m_alive), times, width, height, delay, folder, caption](
                       const JobContext& context) -> std::expected<JSONValue, CommandError> {
            std::vector<RasterImage> frames;
            JSONArray files;
            JSONArray times_ms;
            for (std::size_t f = 0; f < times.size(); ++f) {
                auto promise = std::make_shared<std::promise<std::optional<Image>>>();
                std::future<std::optional<Image>> drawn = promise->get_future();
                // The window is only touched on its thread while it is there
                application->post([this, alive, promise, time = times[f], width, height]() {
                    if (alive.expired()) {
                        promise->set_value(std::nullopt);
                        return;
                    }
                    AnalyzeViewState view = m_session.view();
                    view.time = time;
                    m_session.set_view(std::move(view));
                    promise->set_value(m_frame.screenshot("brain", width, height));
                });
                // The window draws at its next update; the job waits for it unless it is cancelled
                while (drawn.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
                    if (context.cancelled() || alive.expired()) {
                        return std::unexpected(CommandError{"cancelled", "cancelled", {}});
                    }
                }
                const std::optional<Image> image = drawn.get();
                if (!image || image->width <= 0) {
                    return std::unexpected(CommandError{"failed", "the brain tile could not be drawn", "show the tiles (open a subject or a file)"});
                }
                RasterImage frame(image->width, image->height);
                for (int y = 0; y < image->height; ++y) {
                    for (int x = 0; x < image->width; ++x) {
                        const Color c = image->pixel(x, y);
                        frame.set_pixel(x, y, {c.r, c.g, c.b});
                    }
                }
                // The time of the frame in its corner, as Brain.save_movie labels it
                const std::string stamp = std::format("{:.1f} ms", times[f] * 1000.0);
                frame.draw_text(13, 31, stamp, {0, 0, 0}, 3);
                frame.draw_text(12, 30, stamp, {255, 255, 255}, 3);
                const std::filesystem::path file = folder / path_from_utf8(std::format("frame-{:03d}.png", f));
                if (Expected<void> saved = frame.save_png(file, {{"Description", std::format("{} at {:.1f} ms", caption, times[f] * 1000.0)}, {"Software", "MNE Analyze"}}); !saved) {
                    return std::unexpected(CommandError{"io_error", saved.error().what(), "give a folder you may write in (folder)"});
                }
                files.append(utf8_from_path(file));
                times_ms.append(times[f] * 1000.0);
                frames.push_back(std::move(frame));
                context.progress(0.95 * static_cast<double>(f + 1) / static_cast<double>(times.size()), std::format("Frame {} of {} at {:.0f} ms", f + 1, times.size(), times[f] * 1000.0));
            }
            context.progress(0.97, "Writing the animated PNG");
            const Expected<std::vector<std::uint8_t>> animated = RasterImage::encode_apng(frames, delay, {{"Description", caption}, {"Software", "MNE Analyze"}});
            if (!animated) {
                return std::unexpected(CommandError{"failed", animated.error().what(), "export fewer or smaller frames (tmin, tmax, step, width, height)"});
            }
            const std::filesystem::path animation = folder / "movie.png";
            if (Expected<void> written = write_file_bytes(animation, std::as_bytes(std::span(*animated))); !written) {
                return std::unexpected(CommandError{"io_error", written.error().what(), "give a folder you may write in (folder)"});
            }
            return JSONValue(JSONObject{{"folder", utf8_from_path(folder)},
                                        {"frames", static_cast<std::int64_t>(frames.size())},
                                        {"times_ms", times_ms},
                                        {"files", files},
                                        {"animation", utf8_from_path(animation)},
                                        {"width", frames.front().width()},
                                        {"height", frames.front().height()}});
        };
        job.finish = [this, shownTime](const JSONValue& result) -> std::expected<JSONValue, CommandError> {
            AnalyzeViewState view = m_session.view();
            view.time = shownTime;
            m_session.set_view(std::move(view));
            m_lastMovie = result.to_object(JSONObject());
            m_session.set_step("movie");
            return result;
        };
        return job;
    };
    if (EngineExpected<void> added = m_application.add_job_command(std::move(movie), plan); !added) {
        m_frame.notify("analyze.movie.export", added.error().message, StatusSeverity::Negative);
    }
}

//=============================================================================================================

void AnalyzeWindow::show_job(SettingsForm& form, const std::string& key, const std::string& cancel, const std::string& step)
{
    // The last job of this step: a step does not show what another one ran
    const auto found = m_stepJobs.find(step);
    const JobStatus* job = found == m_stepJobs.end() ? nullptr : &found->second;
    const bool running = job != nullptr && job->state == JobState::Running;
    if (job == nullptr) {
        form.set_value(key, std::string("Idle"));
        form.set_tone(key, SettingField::Tone::Normal);
    } else if (running) {
        constexpr int kBar = 12;
        const int filled = static_cast<int>(std::lround(job->fraction * kBar));
        std::string bar;
        for (int i = 0; i < kBar; ++i) {
            bar += i < filled ? "\xE2\x96\xB0" : "\xE2\x96\xB1";
        }
        form.set_value(key, std::format("{}\n{} {:.0f} % \xC2\xB7 {:.0f} s\n{}", job->label, bar, job->fraction * 100.0, job->seconds, job->message));
        form.set_tone(key, SettingField::Tone::Normal);
    } else {
        const bool done = job->state == JobState::Done;
        const std::string state = done ? "Done" : (job->state == JobState::Cancelled ? "Cancelled" : "Failed");
        form.set_value(key, std::format("{} in {:.1f} s \xC2\xB7 {}{}", state, job->seconds, job->label, done ? std::string() : "\n" + job->error_message));
        form.set_tone(key, done ? SettingField::Tone::Positive : (job->state == JobState::Cancelled ? SettingField::Tone::Warning : SettingField::Tone::Negative));
    }
    form.set_enabled(cancel, running, "Nothing runs now");
    // The button of the command that runs is busy until it ended; the panel is made again then
    if (running) {
        form.set_label(job->command + "|run", "Running\xE2\x80\xA6");
        form.set_enabled(job->command + "|run", false, "It runs now: wait for it or cancel it");
    }
}

//=============================================================================================================

void AnalyzeWindow::add_command_controls(SettingsForm& form, const std::string& id, const std::string& group, const std::string& result, const std::string& unavailable)
{
    // The controls of a command generated from its schema, what it made, and a button that runs it, or says why not now
    const RegistryCommand* command = m_frame.commands().find(id);
    if (command == nullptr) {
        return;
    }
    std::vector<ControlDescription> controls = CommandModel::argument_controls(*command);
    for (ControlDescription& control : controls) {
        if (id == "analyze.decode.speech_envelope" && control.id == "ridge") {
            // Sensor variances in SI units can be much smaller than a six-decimal spin box can show.
            control.kind = ControlDescription::Kind::Text;
            control.value = std::string();
            control.description = "Positive penalty in squared sensor units. Scientific notation is accepted, e.g. 2e-12.";
        }
        control.id = id + "|" + control.id;
        control.group = group;
    }
    if (!result.empty()) {
        ControlDescription done;
        done.id = id + "|result";
        done.kind = ControlDescription::Kind::Status;
        done.label = "Open";
        done.group = group;
        done.value = result;
        done.severity = SettingField::Tone::Positive;
        controls.insert(controls.begin(), done);
    }
    ControlDescription runButton;
    runButton.id = id + "|run";
    runButton.kind = ControlDescription::Kind::Command;
    runButton.label = command->label;
    runButton.group = group;
    runButton.description = command->description;
    runButton.enabled = unavailable.empty();
    runButton.reason = unavailable;
    if (id == "analyze.batch.run") {
        const auto filters = std::stable_partition(controls.begin(), controls.end(), [&](const auto& field) {
            return field.id == id + "|recipe" || field.id == id + "|bids_root" || field.id == id + "|directory" || field.id == id + "|jobs" || field.id == id + "|derivatives";
        });
        for (auto field = filters; field != controls.end(); ++field) {
            field->group = "Selection · blank matches all";
        }
        runButton.label = "Run on matching recordings";
        controls.insert(filters, runButton);
    } else if (id == "analyze.recipe.apply") {
        const std::vector<std::string> order{id + "|recipe", id + "|measurement", id + "|file", id + "|forward", id + "|directory", id + "|covariance"};
        std::ranges::sort(controls, {}, [&](const auto& field) { return std::ranges::find(order, field.id); });
        const auto source = std::ranges::find(controls, id + "|forward", &ControlDescription::id);
        for (auto field = source; field != controls.end(); ++field) {
            field->group = "dSPM · use folder instead of file";
        }
        controls.insert(source, runButton);
    } else {
        controls.push_back(runButton);
    }
    add_controls(form, controls);
}

//=============================================================================================================

void AnalyzeWindow::run_form_command(const SettingsForm& form, const std::string& key)
{
    // A button "<command>|run" runs the command with the values of its controls "<command>|<argument>"
    if (!key.ends_with("|run")) {
        return;
    }
    const std::string id = key.substr(0, key.size() - 4);
    std::map<std::string, SettingValue> values;
    for (const auto& [name, value] : form.values()) {
        if (name.starts_with(id + "|")) {
            values[name.substr(id.size() + 1)] = value;
        }
    }
    if (id == "analyze.decode.speech_envelope") {
        const auto ridge = mne::to_double(form.get<std::string>(id + "|ridge"));
        if (!ridge || !std::isfinite(*ridge) || *ridge <= 0) {
            report_failure(id, CommandError{"invalid_params", "Enter a positive ridge penalty in squared sensor units.", "Use scientific notation for small values, e.g. 2e-12."});
            return;
        }
        values["ridge"] = *ridge;
    }
    if (const RegistryCommand* command = m_frame.commands().find(id)) {
        const JSONObject params = CommandModel::arguments_of(*command, values);
        if (id.starts_with("analyze.decode.")) {
            // Only this form's job may publish a score. Changing inputs invalidates pending results too.
            m_application.post([this, id, params, revision = m_decodingRevision]() {
                if (revision != m_decodingRevision) {
                    return;
                }
                const auto started = m_application.run(id, params);
                if (!started) {
                    m_workspaceForm->set_value("workspace.score", started.error().message);
                    report_failure(id, started.error());
                    return;
                }
                m_decodingJob = (*started)["job"].to_std_string();
                m_workspaceForm->set_value("workspace.score", std::string("Computing…"));
                m_workspaceForm->set_enabled(id + "|run", false, "Wait for the current analysis to finish.");
            });
            return;
        }
        // The command runs after the form's listener returned
        m_application.post([this, id, params]() { run(id, params); });
    }
}

//=============================================================================================================

void AnalyzeWindow::on_job(const JobStatus& job)
{
    const bool ended = job.state != JobState::Running && (!m_job || m_job->id != job.id || m_job->state == JobState::Running);
    m_job = job;
    for (const std::string& step : job_steps(job.command)) {
        m_stepJobs[step] = job;
    }
    if (job.id == m_decodingJob && m_workspaceForm && m_workspaceForm->get<std::string>("workspace.operation") == job.command) {
        const bool running = job.state == JobState::Running;
        const std::string summary = job.state == JobState::Done ? job.result["summary"].to_std_string() : (running ? job.message : job.error_message);
        m_workspaceForm->set_value("workspace.score", summary.empty() ? job.label : summary);
        m_workspaceForm->set_enabled(job.command + "|run", !running, "Wait for the current analysis to finish.");
    }
    if (job.command.starts_with("analyze.history.")) {
        m_stepJobs["history"] = job;
        if (m_historyForm && m_historyForm->field("history.job")) {
            show_job(*m_historyForm, "history.job", "history.cancel", "history");
        }
    }
    if (ended) {
        // A command that computed in the background (no job command) reports its error to whoever started it
        const std::optional<CommandEntry> entry = m_application.registry().find(job.command);
        if (job.state == JobState::Done && job.command == "analyze.batch.run") {
            const auto failed = job.result["failed"].to_integer();
            const auto summary = std::format("{} processed · {} reused · {} failed", job.result["processed"].to_integer(), job.result["reused"].to_integer(), failed);
            m_frame.notify(job.label, summary, failed ? StatusSeverity::Warning : StatusSeverity::Positive);
        } else if (job.state == JobState::Done) {
            m_frame.notify(job.label, std::format("Done in {:.1f} s", job.seconds), StatusSeverity::Positive);
        } else if (job.error == "eeg_reference_missing") {
            report_failure(job.command, CommandError{job.error, job.error_message, job.error_hint});
        } else if (!entry || entry->kind == CommandKind::Job) {
            m_frame.notify(job.label, job.error_message, job.state == JobState::Cancelled ? StatusSeverity::Warning : StatusSeverity::Negative);
        }
        // What the step has changed with the job
        if (m_sidePanel == "anatomy") {
            build_anatomy_form();
        }
        if (m_sidePanel.starts_with("cookbook.")) {
            build_cookbook_form(m_sidePanel.substr(9));
        }
    }
    update_anatomy_form();
    update_alignment_form();
    update_cookbook_form();
    update_status();
}

//=============================================================================================================

std::vector<RailEntry> AnalyzeWindow::rail_entries() const
{
    // The rail is the tool palette: the panel of a step opens from the stepper in the dock (a click on the current step
    // hides and shows it; rail.step stays its chrome command); the files and the cookbook are tabs of the dock
    std::vector<RailEntry> entries;
    if (m_profile.extension != nullptr) {
        std::ranges::copy(m_profile.extension->rail_entries(), std::back_inserter(entries));
    }
    entries.push_back(RailEntry{"files", Icon::Folder, "Files", static_cast<int>(std::min<std::size_t>(m_session.files().size(), 99)), false});
    if (m_profile.cookbook) {
        entries.push_back(RailEntry{"cookbook", Icon::Protocol, "Cookbook", 0, false});
        entries.push_back(RailEntry{"workspace", Icon::Layers, "Workspace", 0, false});
        if (std::ranges::any_of(m_session.files(), [](const auto& file) { return !file.processing.empty(); })) {
            entries.push_back(RailEntry{"history", Icon::Clock, "History", 0, false});
        }
    }
    entries.push_back(RailEntry{"help", Icon::Help, "Help", 0, true});
    return entries;
}

//=============================================================================================================

bool AnalyzeWindow::is_step_panel(const std::string& panel)
{
    return panel == "step" || panel == "anatomy" || panel == "alignment" || panel.starts_with("cookbook.");
}

//=============================================================================================================

std::string AnalyzeWindow::rail_active() const
{
    // The panels of the rail are tabs of the dock, which shows the one the person chooses
    return {};
}

//=============================================================================================================

void AnalyzeWindow::update_rail()
{
    m_frame.shell().set_rail(rail_entries(), rail_active());
    if (m_filesFormView) {
        // The list of files follows the session
        show_side_panel("files");
    }
    if (m_historyView) {
        if (std::ranges::any_of(m_session.files(), [](const auto& file) { return !file.processing.empty(); })) {
            build_history_form();
        } else {
            m_historyView.reset();
            m_historyForm.reset();
        }
    }
}

//=============================================================================================================

void AnalyzeWindow::build_workspace_form(const std::string& section, const std::string& operation)
{
    // Keep the catalogue separate from execution: Cookbook, Workspace and automation run the same registry entries.
    std::map<std::string, std::vector<SettingChoice>> catalogue;
    for (const auto& command : m_frame.commands().registry_commands()) {
        if (!command.id.starts_with("analyze.") || command.kind == "status" || command.group == "Workflow" || command.group == "View") {
            continue;
        }
        auto group = command.group;
        if (command.id.starts_with("analyze.evoked.")) {
            group = "Epochs and Evoked";
        } else if (command.id.starts_with("analyze.connectivity.")) {
            group = "Connectivity";
        } else if (command.id.starts_with("analyze.ubm.")) {
            group = "Foundation models";
        } else if (group == "Inverse" || group == "Forward" || group == "Covariance" || group == "Results") {
            group = "Source imaging";
        } else if (group == "File") {
            group = "Data";
        }
        auto label = command.label;
        if (command.id == "analyze.decode.image_retrieval") {
            label = "Image ranks";
        } else if (command.id == "analyze.decode.speech_envelope") {
            label = "Envelope";
        } else if (command.id == "analyze.decode.ssvep") {
            label = "SSVEP";
        }
        catalogue[group].push_back({command.id, label});
    }
    if (catalogue.empty()) {
        return;
    }
    std::vector<SettingChoice> sections;
    for (const auto& [name, commands] : catalogue) {
        sections.push_back({name, name});
    }
    const auto currentSection = catalogue.contains(section) ? section : sections.front().value;
    auto& commands = catalogue.at(currentSection);
    const auto current = std::ranges::find(commands, operation, &SettingChoice::value) != commands.end() ? operation : commands.front().value;
    auto form = std::make_unique<SettingsForm>();
    form->add_choice("workspace.section", "Section", std::move(sections), currentSection);
    form->add_choice("workspace.operation", "Operation", std::move(commands), current);
    const auto entry = m_application.registry().find(current);
    const bool available = entry && (!entry->enabled || entry->enabled());
    ++m_decodingRevision;
    m_decodingJob.clear();
    if (current.starts_with("analyze.decode.")) {
        form->add_info("workspace.score", "Offline result", current == "analyze.decode.image_retrieval" ? "Choose EEG trials or scores and set Top k." : "Choose an aligned JSON file and run the analysis.");
    }
    add_command_controls(*form, current, "Parameters", {}, available ? "" : "This operation is not available in the current document.");
    form->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        if (key == "workspace.section" || key == "workspace.operation") {
            // Replace the view only after the old form has finished notifying its listeners.
            m_application.post([this]() {
                build_workspace_form(m_workspaceForm->get<std::string>("workspace.section"), m_workspaceForm->get<std::string>("workspace.operation"));
            });
        } else if (key.starts_with("analyze.decode.") && !key.ends_with("|run")) {
            ++m_decodingRevision;
            m_decodingJob.clear();
            m_workspaceForm->set_value("workspace.score", std::string("Ready to run"));
            m_workspaceForm->set_enabled(m_workspaceForm->get<std::string>("workspace.operation") + "|run", true);
        } else {
            run_form_command(*m_workspaceForm, key);
        }
    });
    const auto previousForm = std::move(m_workspaceForm);
    const auto previousView = std::move(m_workspaceView);
    m_workspaceForm = std::move(form);
    m_workspaceView = std::make_unique<FormView>(*m_workspaceForm, inspector_theme(m_theme));
    m_workspaceView->set_text_metrics(&m_frame.text_metrics());
    m_frame.shell().set_panel("workspace", "Workspace", m_workspaceView.get());
}

//=============================================================================================================

void AnalyzeWindow::build_history_form()
{
    auto form = std::make_unique<SettingsForm>();
    const auto* selected = m_session.file(m_session.selected_file());
    const JSONArray empty;
    const auto& steps = selected ? selected->processing : empty;
    std::size_t editable = 0;
    while (editable < steps.size() && (steps[editable]["op_type"].to_string() == "analyze.preprocess.filter" || steps[editable]["op_type"].to_string() == "analyze.preprocess.resample")) {
        ++editable;
    }
    bool comparable = false;
    if (selected && selected->content->evoked && !steps.empty() && steps[steps.size() - 1]["op_type"].to_string() == "analyze.evoked.average") {
        std::vector<SettingChoice> references;
        for (const auto& candidate : m_session.files()) {
            const auto& history = candidate.processing;
            if (candidate.id != selected->id && candidate.content->evoked && !history.empty() &&
                history[history.size() - 1]["op_type"].to_string() == "analyze.evoked.average" &&
                history[0]["verification"]["provenance"]["input_hashes"]["measurement"] == steps[0]["verification"]["provenance"]["input_hashes"]["measurement"] &&
                history[history.size() - 1]["result"]["events"] == steps[steps.size() - 1]["result"]["events"]) {
                references.push_back({candidate.id, std::format("{} · {}", candidate.id, utf8_from_path(candidate.content->path.filename()))});
            }
        }
        std::vector<SettingChoice> channels;
        const auto& info = selected->content->evoked->info;
        for (const auto& ch : info.chs) {
            const auto type = analyze_channel_type(ch.kind, ch.unit);
            if ((type == "grad" || type == "mag" || type == "eeg") && std::ranges::find(info.bads, ch.ch_name) == info.bads.end()) {
                channels.push_back({ch.ch_name, ch.ch_name});
            }
        }
        if (!references.empty() && !channels.empty()) {
            comparable = true;
            const auto group = std::format("Compare · {}", selected->id);
            form->add_choice("compare.reference", "Reference", std::move(references), "", group);
            form->add_choice("compare.channel", "Channel", std::move(channels), "", group);
            form->add_action("compare.show", "Overlay responses", group);
            form->add_action("compare.clear", "Show all channels", group);
            form->add_listener([this, result = selected->id](const std::string& key, const std::optional<SettingValue>&) {
                if (key == "compare.show" || key == "compare.clear") {
                    const bool show = key == "compare.show";
                    const JSONObject params{{"result", show ? result : ""}, {"reference", show ? m_historyForm->get<std::string>("compare.reference") : ""}, {"channel", show ? m_historyForm->get<std::string>("compare.channel") : ""}};
                    m_application.post([this, params, result]() {
                        if (m_session.selected_file() == result) {
                            run("analyze.history.compare", params);
                        }
                    });
                }
            });
        }
    }
    const bool sourceGraph = selected && selected->content->kind == AnalyzeFileKind::Inverse && steps.size() >= 3 && steps.size() <= 256 &&
        steps[steps.size() - 1]["op_type"].to_string() == "analyze.results.apply_inverse";
    if (!selected || (!editable && !sourceGraph)) {
        if (!comparable) {
            form->add_info("history.empty", "Select a branch", "In Files, choose a processed result or two averages of the same events.");
        }
    } else {
        const auto kind = selected->content->kind;
        const bool source = kind == AnalyzeFileKind::Inverse;
        const std::string inputs = "New branch";
        form->add_info("history.result", "From", utf8_from_path(selected->content->path.filename()), inputs);
        const auto add_input = [&](const std::string& role, const std::string& label, AnalyzeFileKind inputKind) {
            std::vector<SettingChoice> choices{{"", "Choose an open file"}};
            for (const auto& file : m_session.files()) {
                if (file.content->kind == inputKind) {
                    choices.push_back({file.id, std::format("{} · {}", file.id, utf8_from_path(file.content->path.filename()))});
                }
            }
            form->add_choice(role, label, std::move(choices), "", inputs);
        };
        add_input("measurement", "Original raw", AnalyzeFileKind::Raw);
        if (source) {
            add_input("evoked", "Average", AnalyzeFileKind::Evoked);
            add_input("covariance", "Noise covariance", AnalyzeFileKind::Covariance);
            add_input("forward", "Forward solution", AnalyzeFileKind::Forward);
            form->add_text("directory", "New folder", "", inputs);
        } else {
            const auto suffix = kind == AnalyzeFileKind::Raw ? "_raw.fif" : (kind == AnalyzeFileKind::Evoked ? "-ave.fif" : "-cov.fif");
            form->add_text("file", std::format("New file ({})", suffix), "", inputs);
        }
        for (std::size_t i = 0; i < editable; ++i) {
            const auto& node = steps[i];
            const bool filter = node["op_type"].to_string() == "analyze.preprocess.filter";
            const auto& options = node["attributes"];
            const auto prefix = std::format("step.{}.", i + 1);
            const auto group = std::format("{}. {}", i + 1, filter ? "Filter" : "Resample");
            form->add_bool(prefix + "enabled", "Enabled", node["enabled"].to_bool(true), group);
            if (filter) {
                form->add_double(prefix + "l_freq", "High-pass", options["l_freq"].to_double(0), 0, 1000, 0.1, 2, " Hz", group);
                form->add_double(prefix + "h_freq", "Low-pass", options["h_freq"].to_double(40), 0, 1000, 1, 2, " Hz", group);
            } else {
                form->add_double(prefix + "sfreq", "Sampling rate", options["sfreq"].to_double(100), 1, 100000, 1, 3, " Hz", group);
            }
            if (editable > 1) {
                form->add_int(prefix + "move_to", "Position", static_cast<int>(i + 1), 1, static_cast<int>(editable), 1, {}, group);
            }
            form->add_action(prefix + "run", source ? "Apply this step through dSPM" : "Branch from this edit", group);
        }
        const auto count = sourceGraph ? steps.size() : editable;
        for (std::size_t i = editable; i < count; ++i) {
            const auto& options = steps[i]["attributes"];
            const auto operation = steps[i]["op_type"].to_string();
            const auto prefix = std::format("step.{}.", i + 1);
            const auto title = [i](const char* name) {
                return std::format("{}. {}", i + 1, name);
            };
            std::string group;
            if (operation == "analyze.evoked.average") {
                group = title("Average");
                form->add_double(prefix + "tmin", "Epoch start", options["tmin"].to_double(-0.2), -5, 0, 0.01, 3, " s", group);
                form->add_double(prefix + "tmax", "Epoch end", options["tmax"].to_double(0.5), 0, 5, 0.01, 3, " s", group);
            } else if (operation == "analyze.covariance.compute" && options["source"].to_string() != "raw") {
                group = title("Noise covariance");
                form->add_double(prefix + "tmin", "Window start", options["tmin"].to_double(-0.2), -5, 0, 0.01, 3, " s", group);
                form->add_double(prefix + "tmax", "Window end", options["tmax"].to_double(0), -5, 5, 0.01, 3, " s", group);
            } else if (operation == "analyze.inverse.make") {
                group = title("Inverse");
                form->add_double(prefix + "depth", "Depth weighting", options["depth"].to_double(0.8), 0, 1, 0.05, 2, {}, group);
                if (!options["fixed"].to_bool()) {
                    form->add_double(prefix + "loose", "Loose orientation", options["loose"].to_double(0.2), 0, 1, 0.05, 2, {}, group);
                }
            } else if (operation == "analyze.results.apply_inverse" && options["method"].to_string() == "dSPM") {
                group = title("dSPM");
                form->add_double(prefix + "snr", "Signal-to-noise ratio", options["snr"].to_double(3), 0.1, 100, 0.1, 2, {}, group);
            } else {
                continue;
            }
            form->add_action(prefix + "run", "Apply this step through dSPM", group);
        }
        form->add_info("history.job", "Status", "Idle", "Processing");
        form->add_action("history.cancel", "Cancel", "Processing");
        show_job(*form, "history.job", "history.cancel", "history");
        form->add_listener([this, source, editable, count, result = selected->id](const std::string& key, const std::optional<SettingValue>&) {
            if (key == "history.cancel") {
                const auto running = m_stepJobs.find("history");
                if (running != m_stepJobs.end() && running->second.state == JobState::Running) {
                    m_application.post([this, id = running->second.id]() { run("app.cancel", JSONObject{{"job", id}}); });
                }
                return;
            }
            if (!key.ends_with(".run")) {
                return;
            }
            const auto& fields = *m_historyForm;
            for (std::size_t i = 0; i < count; ++i) {
                const auto prefix = std::format("step.{}.", i + 1);
                if (key != prefix + "run") {
                    continue;
                }
                JSONObject changes;
                for (const auto* name : {"l_freq", "h_freq", "sfreq", "tmin", "tmax", "depth", "loose", "snr"}) {
                    if (fields.field(prefix + name)) {
                        changes.insert(name, fields.get<double>(prefix + name));
                    }
                }
                JSONObject params{{"result", result}, {"step", static_cast<int>(i + 1)}, {"changes", changes}};
                if (i < editable) {
                    params.insert("enabled", fields.get<bool>(prefix + "enabled"));
                }
                if (i < editable && editable > 1) {
                    params.insert("move_to", fields.get<int>(prefix + "move_to"));
                }
                for (const auto* role : {"measurement", "evoked", "covariance", "forward", "directory", "file"}) {
                    if (fields.field(role)) {
                        params.insert(role, fields.get<std::string>(role));
                    }
                }
                m_application.post([this, source, params, result]() {
                    if (m_session.selected_file() == result) {
                        run(source ? "analyze.history.recompute" : "analyze.history.branch", params);
                    }
                });
                break;
            }
        });
    }
    const auto previousForm = std::move(m_historyForm);
    const auto previousView = std::move(m_historyView);
    m_historyForm = std::move(form);
    m_historyView = std::make_unique<FormView>(*m_historyForm, inspector_theme(m_theme));
    m_historyView->set_text_metrics(&m_frame.text_metrics());
    m_frame.shell().set_panel("history", "History", m_historyView.get());
}

//=============================================================================================================

void AnalyzeWindow::show_side_panel(const std::string& id)
{
    // A click on the active rail entry collapses its panel in the shell; this one opens a panel
    if (id == "workspace") {
        if (m_profile.cookbook && !m_workspaceView) {
            build_workspace_form("Preprocessing", "analyze.preprocess.filter");
        }
        return;
    }
    if (id == "history") {
        if (m_profile.cookbook) {
            build_history_form();
        }
        return;
    }
    if (id == "cookbook" && !m_profile.cookbook) {
        return;
    }
    if (m_profile.extension != nullptr) {
        if (const std::optional<std::pair<std::string, RenderSurfaceClient*>> panel = m_profile.extension->side_panel(id)) {
            // A panel of the extension's, a tab of the dock
            m_frame.shell().set_panel(id, panel->first, panel->second);
            return;
        }
    }
    auto form = std::make_unique<SettingsForm>();
    if (id == "files") {
        // One entry as wide as the panel per file, under its kind; the file shown in the inspector marked
        for (const AnalyzeSession::File& file : m_session.files()) {
            SettingField entry;
            entry.key = "file." + file.id;
            entry.kind = SettingField::Kind::Action;
            entry.label = std::format("{}{}", file.id == m_session.selected_file() ? "\xE2\x96\xB8 " : "", utf8_from_path(file.content->path.filename()));
            entry.group = std::string(analyze_file_kind_label(file.content->kind));
            entry.secondary = true;
            form->add(std::move(entry));
            // The file shown is chosen already
            form->set_enabled("file." + file.id, file.id != m_session.selected_file(), "Shown in the File contents tile");
        }
        if (m_session.files().empty()) {
            form->add_info("none", "No files", "Open a file with File \xE2\x80\xBA Open File (Ctrl+O)");
        }
        // What the profile offers to do with the opened files, e.g. hand them over to another application
        for (const std::string& action : m_profile.file_actions) {
            if (const RegistryCommand* command = m_frame.commands().find(action)) {
                SettingField entry;
                entry.key = "action." + action;
                entry.kind = SettingField::Kind::Action;
                entry.label = command->label;
                entry.tooltip = command->description;
                entry.group = "Continue with";
                form->add(std::move(entry));
                // Whether it applies now, not when the commands were last read
                const std::optional<CommandEntry> registered = m_application.registry().find(action);
                form->set_enabled("action." + action, registered && (!registered->enabled || registered->enabled()),
                                  action.ends_with(".browse") ? "Needs raw data: open a raw recording (-raw.fif)" : "Needs an opened file or subject");
            }
        }
        form->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
            if (key.starts_with("file.")) {
                m_application.post([this, key]() { chrome_command(key); });
            } else if (key.starts_with("action.")) {
                m_application.post([this, key]() { run(key.substr(7)); });
            }
        });
    } else if (id == "cookbook") {
        m_cookbook->set_step({});
        m_frame.shell().set_panel("cookbook", "Cookbook", m_cookbookView.get());
        return;
    } else if (id == "help") {
        m_frame.add_about(*form, m_profile.summary + (m_application.registry().withheld("app.agents") ? " Press Ctrl+K for the command palette." : " Every action is a command (Ctrl+K), reachable by agents through mne_mcp."));
    } else if (id == "step") {
        build_step_form();
        return;
    } else {
        return;
    }
    // The old view unregisters from its form when it goes, so it must go before the form: locals end in reverse order
    std::unique_ptr<SettingsForm>& keptForm = id == "help" ? m_helpForm : m_filesForm;
    std::unique_ptr<FormView>& keptView = id == "help" ? m_helpView : m_filesFormView;
    const auto previousForm = std::move(keptForm);
    const auto previousView = std::move(keptView);
    keptForm = std::move(form);
    keptView = std::make_unique<FormView>(*keptForm, inspector_theme(m_theme));
    keptView->set_text_metrics(&m_frame.text_metrics());
    // A tab of the dock: the files above the inspector beside the step's panel, Help where it was opened
    m_frame.shell().set_panel(id, id == "files" ? std::string("Files") : std::string("Help"), keptView.get());
}

//=============================================================================================================

void AnalyzeWindow::update_inspector()
{
    if (!m_tilesShown) {
        m_frame.shell().set_inspector({}, {}, false);
        return;
    }
    std::map<std::string, bool> expanded;
    for (const InspectorSection& section : m_frame.shell().inspector_sections()) {
        expanded[section.id] = section.expanded;
    }
    std::vector<InspectorSection> sections = m_profile.extension != nullptr ? m_profile.extension->inspector_sections() : std::vector<InspectorSection>();
    // A tile of the extension in front (MNE Inspect's library or comparison): the inspector holds what it says alone,
    // not the view settings and files of the views behind it
    if (m_profile.extension != nullptr) {
        const std::string focused = m_frame.workspace().layout().focused_tile();
        const std::vector<WorkbenchTile> own = m_profile.extension->tiles();
        if (std::ranges::any_of(own, [&focused](const WorkbenchTile& tile) { return tile.id == focused; })) {
            for (InspectorSection& section : sections) {
                if (const auto found = expanded.find(section.id); found != expanded.end()) {
                    section.expanded = found->second;
                }
            }
            const bool shown = !sections.empty();
            m_frame.shell().set_inspector(m_profile.extension->inspector_title(), std::move(sections), shown);
            return;
        }
    }
    // The file shown in the File contents tile: its metadata and frames
    if (const AnalyzeSession::File* file = m_session.file(m_session.selected_file())) {
        if (!file->processing.empty()) {
            InspectorSection history;
            history.id = "processing";
            history.title = "Processing history";
            history.chip = std::format("{} step{}", file->processing.size(), file->processing.size() == 1 ? "" : "s");
            for (const auto& node : file->processing) {
                const auto& result = node["result"];
                std::string operation = "Unknown";
                std::string summary = "Unavailable";
                if (!node["enabled"].to_bool(true) && (node["op_type"].to_string() == "analyze.preprocess.filter" || node["op_type"].to_string() == "analyze.preprocess.resample")) {
                    operation = node["op_type"].to_string() == "analyze.preprocess.filter" ? "Filter" : "Resample";
                    summary = "Bypassed";
                } else if (node["op_type"].to_string() == "analyze.evoked.average" && result["nave"].is_integer()) {
                    operation = "Average";
                    summary = std::format("{} epochs", result["nave"].to_integer());
                } else if (node["op_type"].to_string() == "analyze.covariance.compute") {
                    operation = "Covariance";
                    if (result["epochs"].is_integer()) {
                        summary = std::format("{} epochs", result["epochs"].to_integer());
                    } else if (result["segments"].is_integer()) {
                        summary = std::format("{} segments", result["segments"].to_integer());
                    }
                } else if (node["op_type"].to_string() == "analyze.inverse.make" && result["sources"].is_integer()) {
                    operation = "Inverse";
                    summary = std::format("{} sources", result["sources"].to_integer());
                } else if (node["op_type"].to_string() == "analyze.results.apply_inverse" && result["samples"].is_integer()) {
                    operation = node["attributes"]["method"].to_std_string();
                    summary = std::format("{} samples", result["samples"].to_integer());
                } else if (node["op_type"].to_string() == "analyze.preprocess.resample" && result["sfreq"].is_number()) {
                    operation = "Resample";
                    summary = std::format("{:g} Hz", result["sfreq"].to_double());
                } else if (node["op_type"].to_string() == "analyze.preprocess.filter" && result["l_freq"].is_number() && result["h_freq"].is_number()) {
                    const double low = result["l_freq"].to_double();
                    const double high = result["h_freq"].to_double();
                    operation = "Filter";
                    if (low > 0 && high > 0) {
                        operation = low < high ? "Band-pass" : "Band-stop";
                        summary = std::format("{:g}–{:g} Hz", std::min(low, high), std::max(low, high));
                    } else if (low > 0 || high > 0) {
                        operation = low > 0 ? "High-pass" : "Low-pass";
                        summary = std::format("{:g} Hz", std::max(low, high));
                    }
                    if (!result["notch"].to_array().empty()) {
                        summary = low > 0 || high > 0 ? summary + " + notch" : "Notch";
                    }
                }
                history.rows.push_back(InspectorRow{std::format("{}. {}", history.rows.size() + 1, operation), summary, StatusSeverity::Neutral, false, -1.0});
            }
            sections.push_back(std::move(history));
        }
        const AnalyzeFileReport& report = file->content->report;
        InspectorSection section;
        section.id = "file";
        section.title = utf8_from_path(file->content->path.filename());
        section.chip = std::string(analyze_file_kind_label(file->content->kind));
        section.chip_severity = file->content->kind == AnalyzeFileKind::Unknown ? StatusSeverity::Neutral : StatusSeverity::Info;
        for (std::size_t i = 0; i < report.facts.size() && i < 12; ++i) {
            const auto& [label, value] = report.facts[i];
            section.rows.push_back(InspectorRow{label, value.size() > 46 ? value.substr(0, 44) + "\xE2\x80\xA6" : value, StatusSeverity::Neutral, false, -1.0});
        }
        for (const auto& [what, frame] : report.frames) {
            section.rows.push_back(InspectorRow{what, frame, StatusSeverity::Info, false, -1.0});
        }
        sections.push_back(std::move(section));
    }
    // The estimate and its peak
    if (const AnalyzeEstimate* estimate = m_session.estimate()) {
        InspectorSection section;
        section.id = "estimate";
        section.title = "Source estimate";
        section.chip = estimate->method == "file" ? std::string("file") : estimate->method;
        section.chip_severity = StatusSeverity::Positive;
        if (estimate->method != "file") {
            section.rows.push_back(InspectorRow{"Condition", estimate->condition, StatusSeverity::Neutral, false, -1.0});
            section.rows.push_back(InspectorRow{"SNR, \xCE\xBB\xC2\xB2", std::format("{:g}, {:.4f}", estimate->snr, 1.0 / (estimate->snr * estimate->snr)), StatusSeverity::Neutral, true, -1.0});
        }
        section.rows.push_back(InspectorRow{"Sources", std::to_string(estimate->stc.data.rows()), StatusSeverity::Neutral, true, -1.0});
        if (const std::optional<AnalyzePeak> peak = m_session.peak()) {
            section.rows.push_back(InspectorRow{"Peak", std::format("{:.1f} ms \xC2\xB7 {:.2f}", peak->time * 1000.0, peak->value), StatusSeverity::Positive, true, -1.0});
            section.rows.push_back(InspectorRow{"Peak source", std::format("{} vertex {}", peak->hemisphere == 0 ? "lh" : "rh", peak->vertex), StatusSeverity::Neutral, true, -1.0});
            // Where the peak lies needs the subject's surfaces: without them no label and no position, rather than 0, 0, 0
            if (m_session.subject().empty()) {
                section.rows.push_back(InspectorRow{"Peak label", "open the subject", StatusSeverity::Warning, false, -1.0});
            } else {
                section.rows.push_back(InspectorRow{"Peak label", peak->label, StatusSeverity::Neutral, false, -1.0});
                section.rows.push_back(InspectorRow{"Peak (surface RAS)",
                                                    std::format("{:.1f}, {:.1f}, {:.1f} mm", peak->position.x() * 1000.0, peak->position.y() * 1000.0, peak->position.z() * 1000.0),
                                                    StatusSeverity::Neutral, true, -1.0});
            }
        }
        const std::array<double, 3> limits = m_session.effective_thresholds();
        // A two-sided map takes the thresholds on either side of zero (MNE-Python's pos_lims)
        const std::string shownMap = m_session.shown_colormap();
        const char* sign = viz::is_two_sided_colormap(shownMap) ? "\xC2\xB1" : "";
        section.rows.push_back(InspectorRow{"Colour map", m_session.view().colormap == "auto" ? std::format("{} (auto)", shownMap) : shownMap, StatusSeverity::Neutral, false, -1.0});
        section.rows.push_back(InspectorRow{m_session.view().auto_thresholds ? "Thresholds (auto)" : "Thresholds",
                                            std::format("{}{:.2f} / {}{:.2f} / {}{:.2f}", sign, limits[0], sign, limits[1], sign, limits[2]), StatusSeverity::Neutral, true, -1.0});
        sections.push_back(std::move(section));
    }
    // Playback of the estimate's (or the evoked responses') time course, with its timeline
    if (const std::optional<AnalyzeTimeline> timeline = m_session.timeline()) {
        InspectorSection section;
        section.id = "playback";
        section.title = "Playback";
        section.chip = m_session.view().playing ? std::string("Playing") : std::format("{:g}\xC3\x97", m_session.view().speed);
        section.chip_severity = m_session.view().playing ? StatusSeverity::Positive : StatusSeverity::Neutral;
        section.client = m_timelineView.get();
        section.client_height = AnalyzeTimelineFigure::kHeight;
        sections.push_back(std::move(section));
    }
    // The pick, with the frame of each position named
    if (const std::optional<AnalyzePick>& pick = m_session.last_pick()) {
        InspectorSection section;
        section.id = "pick";
        section.title = "Pick";
        section.chip = pick->label;
        section.chip_severity = StatusSeverity::Info;
        section.rows = {InspectorRow{"Vertex", std::format("{} {}", pick->hemisphere == 0 ? "lh" : "rh", pick->vertex), StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"Label", pick->label, StatusSeverity::Neutral, false, -1.0},
                        InspectorRow{"MRI surface RAS", std::format("{:.1f}, {:.1f}, {:.1f} mm", pick->position.x() * 1000.0, pick->position.y() * 1000.0, pick->position.z() * 1000.0),
                                     StatusSeverity::Neutral, true, -1.0}};
        if (pick->scanner) {
            section.rows.push_back(InspectorRow{"Scanner RAS", std::format("{:.1f}, {:.1f}, {:.1f} mm", pick->scanner->x() * 1000.0, pick->scanner->y() * 1000.0, pick->scanner->z() * 1000.0),
                                                StatusSeverity::Neutral, true, -1.0});
        }
        if (pick->voxel) {
            section.rows.push_back(InspectorRow{"T1 voxel", std::format("{}, {}, {}", pick->voxel->x(), pick->voxel->y(), pick->voxel->z()), StatusSeverity::Neutral, true, -1.0});
        }
        if (pick->value) {
            section.rows.push_back(InspectorRow{"Value", std::format("{:.3f}", *pick->value), StatusSeverity::Neutral, true, -1.0});
        }
        sections.push_back(std::move(section));
    }
    // The coregistration: how well the points fit the scalp, and the transform, each position's frame named
    if (const AnalyzeCoregistration& coreg = m_session.coregistration(); coreg.active()) {
        const JSONObject status = coreg.status();
        const JSONObject all = status["distances_mm"].to_object(JSONObject());
        const JSONObject kinds = status["distances_by_kind_mm"].to_object(JSONObject());
        const JSONObject fid = status["fiducial_distances_mm"].to_object(JSONObject());
        const JSONObject parameters = status["parameters"].to_object(JSONObject());
        const auto triple = [](const JSONValue& value, const char* unit) {
            const JSONArray a = value.to_array(JSONArray());
            return a.size() == 3 ? std::format("{:.2f}, {:.2f}, {:.2f} {}", a.at(0).to_double(), a.at(1).to_double(), a.at(2).to_double(), unit) : std::string();
        };
        const auto stats = [](const JSONObject& json) {
            return json["n"].to_integer() == 0 ? std::string("\xE2\x80\x94") : std::format("{:.2f} / {:.2f} / {:.2f} mm", json["mean"].to_double(), json["median"].to_double(), json["max"].to_double());
        };
        const double mean = all["mean"].to_double();
        InspectorSection section;
        section.id = "coreg";
        section.title = "Coregistration";
        section.chip = std::format("{:.1f} mm", mean);
        section.chip_severity = mean <= 2.5 ? StatusSeverity::Positive : (mean <= 5.0 ? StatusSeverity::Info : StatusSeverity::Warning);
        section.rows = {InspectorRow{"Points to scalp (mean / median / max)", stats(all), section.chip_severity, true, -1.0},
                        InspectorRow{"Head shape", stats(kinds["hsp"].to_object(JSONObject())), StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"EEG", stats(kinds["eeg"].to_object(JSONObject())), StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"HPI", stats(kinds["hpi"].to_object(JSONObject())), StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"Left out", std::format("{} of {} head shape points", coreg.fit->omittedCount(), coreg.fit->headShapeCount()), StatusSeverity::Neutral, false, -1.0},
                        InspectorRow{"Fiducials to MRI fiducials",
                                     std::format("{:.1f}, {:.1f}, {:.1f} mm", fid["lpa"].to_double(), fid["nasion"].to_double(), fid["rpa"].to_double()), StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"MRI fiducials", coreg.fiducials_source, coreg.fiducials_source == "estimated" ? StatusSeverity::Warning : StatusSeverity::Neutral, false, -1.0},
                        InspectorRow{"Rotation (MRI \xE2\x86\x92 head)", triple(parameters["rotation_deg"], "\xC2\xB0"), StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"Translation (MRI \xE2\x86\x92 head)", triple(parameters["translation_mm"], "mm"), StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"Last change", coreg.last_fit.empty() ? std::string("none") : coreg.last_fit, StatusSeverity::Neutral, false, -1.0}};
        const JSONObject landing = status["fiducials_in_mri_mm"].to_object(JSONObject());
        for (const auto& [name, label] : std::vector<std::pair<std::string, std::string>>{{"lpa", "LPA in MRI surface RAS"}, {"nasion", "Nasion in MRI surface RAS"}, {"rpa", "RPA in MRI surface RAS"}}) {
            section.rows.push_back(InspectorRow{label, triple(landing[name], "mm"), StatusSeverity::Neutral, true, -1.0});
        }
        sections.push_back(std::move(section));
    }
    // The selected dipole: its fit, where it lies in the head and the MRI, each frame named
    const AnalyzeDipoles* dipoles = m_session.dipoles();
    if (dipoles != nullptr && dipoles->selected >= 0 && dipoles->selected < dipoles->set.size()) {
        const ECD& ecd = dipoles->set[dipoles->selected];
        const std::optional<AnalyzeDipolePlace> place = m_session.dipole_place(dipoles->selected);
        const Eigen::Vector3d moment = ecd.Q.cast<double>();
        const Eigen::Vector3d orientation = moment.norm() > 0.0 ? Eigen::Vector3d(moment.normalized()) : Eigen::Vector3d::Zero();
        InspectorSection section;
        section.id = "dipole";
        section.title = std::format("Dipole at {:.1f} ms", ecd.time * 1000.0f);
        section.chip = place && place->vertex >= 0 ? place->label : std::format("{:.1f} %", ecd.good * 100.0f);
        section.chip_severity = StatusSeverity::Info;
        section.rows = {InspectorRow{"Goodness of fit", std::format("{:.1f} %", ecd.good * 100.0f), ecd.good >= 0.5f ? StatusSeverity::Positive : StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"Amplitude", std::format("{:.1f} nAm", moment.norm() * 1e9), StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"Orientation (head)", std::format("{:.2f}, {:.2f}, {:.2f}", orientation.x(), orientation.y(), orientation.z()), StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"Head", std::format("{:.1f}, {:.1f}, {:.1f} mm", ecd.rd.x() * 1000.0f, ecd.rd.y() * 1000.0f, ecd.rd.z() * 1000.0f), StatusSeverity::Neutral, true, -1.0}};
        if (place && place->mri) {
            section.rows.push_back(InspectorRow{"MRI surface RAS", std::format("{:.1f}, {:.1f}, {:.1f} mm", place->mri->x() * 1000.0, place->mri->y() * 1000.0, place->mri->z() * 1000.0),
                                                StatusSeverity::Neutral, true, -1.0});
        } else {
            section.rows.push_back(InspectorRow{"MRI surface RAS", "no head \xE2\x86\x92 MRI transform", StatusSeverity::Warning, false, -1.0});
        }
        if (place && place->vertex >= 0) {
            section.rows.push_back(InspectorRow{"Nearest white matter", std::format("{} vertex {}, {:.1f} mm", place->hemisphere == 0 ? "lh" : "rh", place->vertex, place->distance * 1000.0),
                                                StatusSeverity::Neutral, true, -1.0});
            section.rows.push_back(InspectorRow{"Label (aparc)", place->label, StatusSeverity::Neutral, false, -1.0});
        }
        // MUSIC and a refit fit amplitudes only: no khi^2 of a free dipole
        if (ecd.nfree > 0) {
            section.rows.push_back(InspectorRow{"khi\xC2\xB2 / dof", std::format("{:.1f} / {}", ecd.khi2, ecd.nfree), StatusSeverity::Neutral, true, -1.0});
        }
        if (dipoles->method == "refit") {
            const std::size_t selected = static_cast<std::size_t>(dipoles->selected);
            section.rows.push_back(InspectorRow{"Kept as", dipoles->parameters["names"][selected].to_std_string(), StatusSeverity::Neutral, false, -1.0});
            if (dipoles->explained) {
                section.rows.push_back(InspectorRow{"Model", std::format("{:.1f} % of {} dipoles", *dipoles->explained, dipoles->set.size()), StatusSeverity::Neutral, true, -1.0});
            }
        }
        section.rows.push_back(InspectorRow{"Confidence volume", ecd.conf_vol > 0.0f ? std::format("{:.1f} mm\xC2\xB3 (95 %)", ecd.conf_vol * 1e9f) : std::string("not computed"), StatusSeverity::Neutral,
                                            ecd.conf_vol > 0.0f, -1.0});
        section.rows.push_back(InspectorRow{"Fit", dipoles->method == "file" ? utf8_from_path(dipoles->file.filename()) : std::format("{} of {} (nave {})", dipoles->method, dipoles->condition, dipoles->nave),
                                            StatusSeverity::Neutral, false, -1.0});
        // First in the Dipoles step, after the file, the estimate and the pick elsewhere
        sections.insert(m_session.step() == "dipoles" ? sections.begin() : sections.end(), std::move(section));
    }
    // The view, generated from the commands
    if (m_viewFormView) {
        InspectorSection section;
        section.id = "view";
        section.title = "View";
        section.chip = m_session.view().surface;
        section.client = m_viewFormView.get();
        // As tall as its laid out rows and group titles at the inspector's width (327 logical pixels inside its edge)
        m_viewFormView->set_view_size(327.0, std::max(m_viewFormView->content_height(), 1.0));
        section.client_height = std::ceil(m_viewFormView->content_height()) + 8.0;
        sections.push_back(std::move(section));
    }
    // Where objects are placed: the frames and what stays out (D45)
    InspectorSection placement;
    placement.id = "placement";
    placement.title = "Coordinate frames";
    const std::string trans = m_session.head_to_mri_source();
    placement.chip = trans.empty() ? "No transform" : "Head \xE2\x86\x92 MRI";
    placement.chip_severity = trans.empty() ? StatusSeverity::Warning : StatusSeverity::Positive;
    placement.rows.push_back(InspectorRow{"Scene", "MRI surface RAS", StatusSeverity::Neutral, false, -1.0});
    placement.rows.push_back(InspectorRow{"Head \xE2\x86\x92 MRI", trans.empty() ? std::string("none") : trans, trans.empty() ? StatusSeverity::Warning : StatusSeverity::Positive, false, -1.0});
    for (const std::string& note : m_brain->notes()) {
        placement.rows.push_back(InspectorRow{"Not shown", note, StatusSeverity::Warning, false, -1.0});
    }
    sections.push_back(std::move(placement));
    for (InspectorSection& section : sections) {
        if (expanded.contains(section.id)) {
            section.expanded = expanded[section.id];
        } else {
            section.expanded = section.id != "placement";
        }
    }
    // Titled by what it shows, never by the step (the side panel is); it opens by itself for a pick and in the steps
    // with details: the files of Data, the fit of Alignment, the estimate of Results
    const std::string& step = m_session.step();
    const std::optional<AnalyzePick>& pick = m_session.last_pick();
    const AnalyzeSession::File* selected = m_session.file(m_session.selected_file());
    std::string title = "Inspector";
    if (selected && ((step == "data" && selected->content->kind == AnalyzeFileKind::Raw) || (step == "covariance" && !selected->processing.empty()))) {
        title = utf8_from_path(selected->content->path.filename());
    } else if (step == "dipoles" && dipoles != nullptr && dipoles->selected >= 0) {
        title = "Dipole";
    } else if (pick) {
        title = pick->label.empty() ? std::format("{} vertex {}", pick->hemisphere == 0 ? "lh" : "rh", pick->vertex) : pick->label;
    } else if (step == "alignment" && m_session.coregistration().active()) {
        title = "Coregistration";
    } else if (step == "results" && m_session.estimate() != nullptr) {
        title = "Source estimate";
    } else if (m_profile.extension != nullptr && !m_profile.extension->inspector_title().empty()) {
        title = m_profile.extension->inspector_title();
    } else if (step == "data" && selected != nullptr) {
        title = utf8_from_path(selected->content->path.filename());
    }
    const bool details = step == "data" || step == "alignment" || step == "results" || (step == "dipoles" && dipoles != nullptr);
    m_frame.shell().set_inspector(title, std::move(sections), details || pick.has_value());
}

//=============================================================================================================

JSONObject AnalyzeWindow::inspect() const
{
    JSONArray sections;
    for (const InspectorSection& section : m_frame.shell().inspector_sections()) {
        sections.append(section.id);
    }
    JSONArray contours;
    for (const AnalyzeMriFigure::Contour& contour : m_mriFigure->contours()) {
        contours.append(contour.name);
    }
    std::int64_t dipoleMarks = 0;
    for (const auto& plane : m_mriFigure->dipoles()) {
        dipoleMarks += static_cast<std::int64_t>(plane.size());
    }
    JSONObject mri{{"loaded", m_mriFigure->planes() != nullptr && m_mriFigure->planes()->valid()},
                   {"dipoles", dipoleMarks},
                   {"contours", contours},
                   {"sources", static_cast<std::int64_t>(m_mriFigure->sources()[0].size() + m_mriFigure->sources()[1].size() + m_mriFigure->sources()[2].size())},
                   {"points", static_cast<std::int64_t>(m_mriFigure->points()[0].size() + m_mriFigure->points()[1].size() + m_mriFigure->points()[2].size())}};
    return JSONObject{{"tiles_shown", m_tilesShown},
                      {"step", m_session.step()},
                      {"brain", m_brain->inspect()},
                      {"multimodal", m_multimodal->inspect()},
                      {"mri", mri},
                      {"evoked", JSONObject{{"title", m_evokedFigure->title()}, {"channels", static_cast<std::int64_t>(m_evokedFigure->channels().size())}, {"comparison", m_evokedFigure->comparison()}}},
                      {"labels", JSONObject{{"lines", JSONArray::from_string_list(m_labelFigure->lines())}}},
                      {"dipoles", JSONObject{{"count", m_dipoleFigure->count()}, {"title", m_dipoleFigure->title()}}},
                      {"movie", m_lastMovie ? JSONValue(*m_lastMovie) : JSONValue(nullptr)},
                      {"raw", m_rawFile != nullptr},
                      {"structure_nodes", m_structure->items().count()},
                      {"inspector", sections},
                      {"side_panel", m_sidePanel},
                      {"job", m_job ? JSONValue(m_job->to_json()) : JSONValue(nullptr)},
                      {"extension", m_profile.extension != nullptr ? JSONValue(m_profile.extension->inspect()) : JSONValue(nullptr)}};
}
