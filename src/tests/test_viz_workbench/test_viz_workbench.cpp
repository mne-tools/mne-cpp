//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_workbench.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the workbench of mne_viz: layout tree and its JSON, dividers, tab dragging, maximise, detach and
 *           re-dock, the command palette, controls generated from descriptions, the theme's contrast, the shell and
 *           golden images of the chrome in both themes; the windows, menus and close request of a WorkbenchHost.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/scene_golden.h"
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/forms/control_description.h>
#include <mne/viz/forms/settings_form.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/panels/form_view.h>
#include <mne/viz/workbench/chrome_painter.h>
#include <mne/viz/workbench/command_palette.h>
#include <mne/viz/workbench/hit_regions.h>
#include <mne/viz/workbench/icons.h>
#include <mne/viz/workbench/popup_menu.h>
#include <mne/viz/workbench/surface_compositor.h>
#include <mne/viz/workbench/tile_layout.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/workbench_host.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

int g_failures = 0;

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

/** A surface that counts requests for frames. */
class CountingSurface : public RenderSurface
{
public:
    void request_update() override
    {
        ++updates;
    }

    std::int64_t now_ms() const override
    {
        return now;
    }

    int updates = 0;
    std::int64_t now = 0;
};

/** A host surface with the services of a window: it records dialogs, clipboard and text input. */
class ServiceSurface : public CountingSurface
{
public:
    bool show_file_dialog(const FileDialogRequest& request, FileDialogCallback done) override
    {
        dialogs.push_back(request);
        done({"/data/sub-01_raw.fif"});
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

    void set_text_input(bool active, const Rect& caret_rect) override
    {
        textInput = active;
        caret = caret_rect;
    }

    std::vector<FileDialogRequest> dialogs;
    std::string clipboard;
    bool textInput = false;
    Rect caret;
};

/** A child view that clears to one colour and records what reaches it. */
class SolidView : public RenderSurfaceClient
{
public:
    explicit SolidView(Color color)
    : m_color(color)
    {
    }

    void resize(const RenderSurfaceSize& size) override
    {
        last_size = size;
        ++resizes;
    }

    bool handle_pointer(const PointerEvent& event) override
    {
        pointers.push_back(event);
        return true;
    }

    bool handle_key(const KeyEvent& event) override
    {
        keys.push_back(event);
        return event.key == Key::Character;
    }

    GPUFrame frame(const GPUFrameTarget& target) override
    {
        GPUFrame frame;
        frame.pixel_width = target.pixel_width;
        frame.pixel_height = target.pixel_height;
        GPUPass pass;
        pass.clear_color = m_color;
        frame.passes.push_back(pass);
        frame.damage = damage;
        ++frames;
        return frame;
    }

    const GPUResources& resources() const override
    {
        return m_resources;
    }

    RenderSurfaceSize last_size;
    int resizes = 0;
    int frames = 0;
    std::vector<PointerEvent> pointers;
    std::vector<KeyEvent> keys;

    void set_color(Color color)
    {
        m_color = color;
    }

    /** The damage the next frames report, none by default. */
    std::optional<std::vector<GPURect>> damage;

private:
    Color m_color;
    GPUResources m_resources;
};

PointerEvent pointer(PointerEvent::Type type, Point p, MouseButtons buttons = MouseButtons::None)
{
    PointerEvent event;
    event.type = type;
    event.x = p.x;
    event.y = p.y;
    event.button = type == PointerEvent::Type::Move ? MouseButton::None : MouseButton::Left;
    event.buttons = buttons;
    return event;
}

void click(RenderSurfaceClient& client, Point p)
{
    client.handle_pointer(pointer(PointerEvent::Type::Move, p));
    client.handle_pointer(pointer(PointerEvent::Type::Press, p, MouseButtons::Left));
    client.handle_pointer(pointer(PointerEvent::Type::Release, p));
}

void drag(RenderSurfaceClient& client, Point from, Point to)
{
    client.handle_pointer(pointer(PointerEvent::Type::Move, from));
    client.handle_pointer(pointer(PointerEvent::Type::Press, from, MouseButtons::Left));
    for (int step = 1; step <= 4; ++step) {
        const double f = step / 4.0;
        client.handle_pointer(pointer(PointerEvent::Type::Move, {from.x + (to.x - from.x) * f, from.y + (to.y - from.y) * f}, MouseButtons::Left));
    }
    client.handle_pointer(pointer(PointerEvent::Type::Release, to));
}

KeyEvent key(Key k, Modifier modifiers = Modifier::None)
{
    KeyEvent event;
    event.key = k;
    event.modifiers = modifiers;
    return event;
}

KeyEvent character(char32_t c, Modifier modifiers = Modifier::None)
{
    KeyEvent event;
    event.key = Key::Character;
    event.character = c;
    event.modifiers = modifiers;
    return event;
}

WorkbenchTile tile(const std::string& id, RenderSurfaceClient& client)
{
    WorkbenchTile t;
    t.id = id;
    t.title = "Tile " + id;
    t.badge = "MEG 306 \xC2\xB7 1 kHz";
    t.client = &client;
    return t;
}

GPUFrameTarget target_of(int width, int height, double ratio = 1.0)
{
    GPUFrameTarget target;
    target.pixel_width = static_cast<int>(width * ratio);
    target.pixel_height = static_cast<int>(height * ratio);
    target.device_pixel_ratio = ratio;
    return target;
}

PaletteEntry entry(std::string id, std::string label, std::string group, std::string shortcut = {}, bool enabled = true)
{
    PaletteEntry e;
    e.id = std::move(id);
    e.label = std::move(label);
    e.group = std::move(group);
    e.shortcut = std::move(shortcut);
    e.enabled = enabled;
    return e;
}

//=============================================================================================================

void test_layout_operations()
{
    TileLayout layout;
    CHECK(layout.empty());
    CHECK(layout.add_tile("a"));
    CHECK(!layout.add_tile("a"));
    CHECK(layout.add_tile("b", "a", DockSide::Right));
    CHECK(layout.add_tile("c", "b", DockSide::Bottom));
    CHECK(layout.add_tile("d", "a", DockSide::Center));
    CHECK(!layout.add_tile("e", "unknown", DockSide::Left));
    CHECK((layout.tiles() == std::vector<std::string>{"a", "d", "b", "c"}));
    CHECK(layout.focused_tile() == "d");

    const TileArrangement arranged = layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0);
    CHECK(arranged.stacks.size() == 3);
    CHECK(arranged.dividers.size() == 2);
    // The stack of a and d shows d, its newest tab, on the left half
    CHECK(arranged.stacks[0].tiles.size() == 2 && arranged.stacks[0].active == 1);
    CHECK(std::abs(arranged.stacks[0].rect.width - 496.0) < 1.0);

    // Removing c collapses the vertical split into the root split
    CHECK(layout.remove_tile("c"));
    CHECK(layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0).stacks.size() == 2);
    // Moving b onto a's stack leaves one stack; moving it out again splits it
    CHECK(layout.move_tile("b", "a", DockSide::Center));
    CHECK(layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0).stacks.size() == 1);
    CHECK(layout.move_tile("b", "b", DockSide::Top));
    const TileArrangement split = layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0);
    CHECK(split.stacks.size() == 2 && split.stacks[0].tiles == std::vector<std::string>{"b"});
    CHECK(split.dividers.size() == 1 && split.dividers[0].orientation == SplitOrientation::Vertical);
    // Reordering tabs
    layout.add_tile("e", "a", DockSide::Center);
    CHECK(layout.move_tile("e", "a", DockSide::Center, 0));
    CHECK(layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0).stacks[1].tiles.front() == "e");

    // Maximise shows one stack over the whole area
    CHECK(layout.maximise("b"));
    const TileArrangement maximised = layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0);
    CHECK(maximised.stacks.size() == 1 && maximised.dividers.empty() && maximised.stacks[0].rect.width == 1000.0);
    layout.restore();
    CHECK(layout.maximised().empty());

    // Detach remembers the neighbour; redock puts the tile back there
    CHECK(layout.detach("b"));
    CHECK(!layout.contains("b") && layout.detached().size() == 1);
    CHECK(layout.redock("b"));
    CHECK(layout.contains("b") && layout.detached().empty());
    CHECK(layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0).dividers[0].orientation == SplitOrientation::Vertical);
}

//=============================================================================================================

void test_layout_json()
{
    TileLayout layout;
    layout.add_tile("raw");
    layout.add_tile("evoked", "raw", DockSide::Right);
    layout.add_tile("topo", "evoked", DockSide::Bottom);
    layout.add_tile("deviant", "evoked", DockSide::Center);
    layout.add_tile("hpi", "topo", DockSide::Right);
    layout.detach("hpi");
    layout.maximise("raw");
    const std::string json = layout.to_json();
    const std::optional<TileLayout> read = TileLayout::from_json(json);
    CHECK(read.has_value());
    CHECK(read && read->to_json() == json);
    CHECK(read && read->tiles() == layout.tiles());
    CHECK(read && read->maximised() == "raw" && read->detached().size() == 1 && read->detached().front().tile == "hpi");

    CHECK(!TileLayout::from_json("not json"));
    CHECK(!TileLayout::from_json(R"({"version": 2, "root": null})"));
    // A tile in two stacks is rejected
    CHECK(!TileLayout::from_json(R"({"version": 1, "root": {"split": "horizontal", "weights": [1, 1], "children": [{"tabs": ["a"]}, {"tabs": ["a"]}]}})"));
    const std::optional<TileLayout> empty = TileLayout::from_json(R"({"version": 1, "root": null})");
    CHECK(empty && empty->empty());
}

//=============================================================================================================

void test_divider_drag()
{
    SolidView left(Color{255, 0, 0});
    SolidView right(Color{0, 0, 255});
    TileWorkspace workspace;
    CountingSurface surface;
    workspace.attach(&surface);
    workspace.set_view_size(1000.0, 600.0);
    workspace.add_tile(tile("left", left));
    workspace.add_tile(tile("right", right), "left", DockSide::Right);
    const std::optional<Rect> divider = workspace.region_rect("divider:0");
    CHECK(divider.has_value());
    if (!divider) {
        return;
    }
    const double before = workspace.layout().weights({})[0];
    drag(workspace, divider->center(), {divider->center().x + 100.0, divider->center().y});
    const std::vector<double> weights = workspace.layout().weights({});
    CHECK(weights.size() == 2 && weights[0] > before + 0.08);
    // The children get their new sizes with the next frame, in pixels of a 2x target
    static_cast<void>(workspace.frame(target_of(1000, 600, 2.0)));
    CHECK(left.last_size.width > right.last_size.width && left.last_size.pixel_width == 2 * left.last_size.width);
    // Dividers stop at the smallest size
    drag(workspace, workspace.region_rect("divider:0")->center(), {990.0, 300.0});
    CHECK(workspace.arrangement().stacks[1].rect.width >= 95.0);
    workspace.attach(nullptr);
}

//=============================================================================================================

void test_tab_drag_and_chrome()
{
    SolidView a(Color{200, 0, 0});
    SolidView b(Color{0, 200, 0});
    SolidView c(Color{0, 0, 200});
    TileWorkspace workspace;
    workspace.set_view_size(1200.0, 700.0);
    int closed = 0;
    std::vector<std::string> kinds;
    TileWorkspace::Callbacks callbacks;
    callbacks.tile_closed = [&](const std::string&) {
        ++closed;
    };
    callbacks.view_kind_changed = [&](const std::string& id, int kind) {
        kinds.push_back(id + ":" + std::to_string(kind));
    };
    workspace.set_callbacks(callbacks);
    WorkbenchTile first = tile("a", a);
    first.view_kinds = {"Traces", "Spectrum"};
    workspace.add_tile(first);
    workspace.add_tile(tile("b", b), "a", DockSide::Right);
    workspace.add_tile(tile("c", c), "b", DockSide::Bottom);

    // Dragging b's header onto the middle of a's content stacks it as a tab of a
    const Rect aContent = *workspace.content_rect("a");
    drag(workspace, workspace.region_rect("tab:b")->center(), aContent.center());
    CHECK(workspace.arrangement().stacks.size() == 2);
    CHECK(workspace.arrangement().stacks[0].tiles.size() == 2);
    // Dragging it to the left edge of c splits beside c
    const Rect cContent = *workspace.content_rect("c");
    drag(workspace, workspace.region_rect("tab:b")->center(), {cContent.x + 10.0, cContent.center().y});
    CHECK(workspace.arrangement().stacks.size() == 3);
    // A short press activates the tab without moving it
    click(workspace, workspace.region_rect("tab:a")->center());
    CHECK(workspace.layout().focused_tile() == "a");

    // View kinds
    click(workspace, workspace.region_rect("tile:a:kind:1")->center());
    CHECK(workspace.tile("a")->view_kind == 1 && kinds == std::vector<std::string>{"a:1"});

    // Maximise and restore by button and Escape
    click(workspace, workspace.region_rect("tile:c:maximise")->center());
    CHECK(workspace.layout().maximised() == "c");
    CHECK(!workspace.content_rect("a").has_value());
    CHECK(workspace.handle_key(key(Key::Escape)));
    CHECK(workspace.layout().maximised().empty());

    // The overflow menu closes the tile: End selects its last entry, "Close view"
    click(workspace, workspace.region_rect("tile:c:menu")->center());
    workspace.handle_key(key(Key::End));
    workspace.handle_key(key(Key::Return));
    CHECK(closed == 1 && !workspace.tile("c"));

    // Pointer events inside a tile reach its view in the view's coordinates
    const Rect content = *workspace.content_rect("a");
    click(workspace, {content.x + 30.0, content.y + 40.0});
    CHECK(!a.pointers.empty() && std::abs(a.pointers.back().x - 30.0) < 1e-9 && std::abs(a.pointers.back().y - 40.0) < 1e-9);
    // Keys go to the focused tile
    workspace.handle_key(character(U'x'));
    CHECK(!a.keys.empty());
    // Ctrl+Tab moves the focus to the next tile
    workspace.handle_key(key(Key::Tab, Modifier::Ctrl));
    CHECK(workspace.layout().focused_tile() == "b");

    // The frame composes the children in their rectangles
    SoftwareRenderer renderer;
    renderer.set_fonts(FontLibrary::shared());
    const Image image = renderer.render(workspace.frame(target_of(1200, 700)), workspace.resources());
    const Rect bContent = *workspace.content_rect("b");
    CHECK(image.pixel(static_cast<int>(bContent.center().x), static_cast<int>(bContent.center().y)) == (Color{0, 200, 0, 255}));
    CHECK(image.pixel(2, 2) == workspace.theme().background);

    // A title without room in a narrow tile degrades; its tooltip names the tile
    TileWorkspace narrow;
    narrow.set_view_size(150.0, 300.0);
    WorkbenchTile topography = tile("t", c);
    topography.title = "Topography of the evoked response";
    narrow.add_tile(topography);
    CHECK(renderer.render(narrow.frame(target_of(150, 300)), narrow.resources()).width == 150);
    const Rect header = *narrow.region_rect("tab:t");
    CHECK(narrow.tooltip(header.x + 4.0, header.center().y).starts_with("Topography of the evoked response"));
}

//=============================================================================================================

void test_quick_controls()
{
    SolidView view(Color{255, 255, 255});
    TileWorkspace workspace;
    workspace.set_view_size(900.0, 600.0);
    std::vector<std::string> reports;
    TileWorkspace::Callbacks callbacks;
    callbacks.quick_control = [&](const std::string& t, const std::string& control, QuickControlAction action, int value) {
        reports.push_back(t + ":" + control + ":" + std::to_string(static_cast<int>(action)) + ":" + std::to_string(value));
    };
    workspace.set_callbacks(callbacks);
    WorkbenchTile t = tile("raw", view);
    QuickControl filter;
    filter.id = "filter";
    filter.kind = QuickControl::Kind::Toggle;
    filter.label = "Filter";
    QuickControl scale;
    scale.id = "scale";
    scale.kind = QuickControl::Kind::Stepper;
    scale.label = "Scale";
    scale.value = "50 fT";
    QuickControl sensors;
    sensors.id = "sensors";
    sensors.kind = QuickControl::Kind::Choice;
    sensors.options = {"Grad", "Mag"};
    t.quick_controls = {filter, scale, sensors};
    workspace.add_tile(t);
    click(workspace, workspace.region_rect("qc:raw:filter")->center());
    click(workspace, workspace.region_rect("qc:raw:scale:inc")->center());
    click(workspace, workspace.region_rect("qc:raw:sensors:opt:1")->center());
    CHECK((reports == std::vector<std::string>{"raw:filter:0:1", "raw:scale:2:0", "raw:sensors:3:1"}));
    CHECK(workspace.tile("raw")->quick_controls[0].on);
    // A click between the controls does not reach the view
    const std::optional<Rect> group = workspace.region_rect("qcgroup:raw");
    CHECK(group.has_value());
    if (group) {
        click(workspace, {group->right() - 2.0, group->y + 2.0});
    }
    CHECK(view.pointers.empty());
}

//=============================================================================================================

void test_detach_and_redock()
{
    SolidView a(Color{10, 20, 30});
    SolidView b(Color{40, 50, 60});
    TileWorkspace workspace;
    CountingSurface surface;
    workspace.attach(&surface);
    workspace.set_view_size(1000.0, 600.0);
    std::vector<std::string> detachRequests;
    std::vector<std::string> redockRequests;
    TileWorkspace::Callbacks callbacks;
    callbacks.detach_requested = [&](const std::string& id) {
        detachRequests.push_back(id);
    };
    callbacks.redock_requested = [&](const std::string& id) {
        redockRequests.push_back(id);
    };
    workspace.set_callbacks(callbacks);
    workspace.add_tile(tile("a", a));
    workspace.add_tile(tile("b", b), "a", DockSide::Bottom);

    CHECK(workspace.detach("b"));
    CHECK(detachRequests == std::vector<std::string>{"b"});
    CHECK(!workspace.layout().contains("b"));
    auto* view = static_cast<DetachedTileView*>(workspace.detached_view("b"));
    CHECK(view != nullptr);
    if (!view) {
        return;
    }
    // The host shows the view in a window of its own: the tile's client moves along
    CountingSurface window;
    view->attach(&window);
    CHECK(b.surface() != nullptr && b.surface() != &surface);
    SoftwareRenderer renderer;
    renderer.set_fonts(FontLibrary::shared());
    view->resize(RenderSurfaceSize{600, 400, 600, 400, 1.0});
    const Image image = renderer.render(view->frame(target_of(600, 400)), view->resources());
    CHECK(image.pixel(300, 300) == (Color{40, 50, 60, 255}));
    // The Dock button asks the host to close the window
    click(*view, view->dock_button().center());
    CHECK(redockRequests == std::vector<std::string>{"b"});
    view->attach(nullptr);
    CHECK(workspace.redock("b"));
    CHECK(workspace.layout().contains("b") && workspace.detached_view("b") == nullptr);
    CHECK(b.surface() != nullptr);
    CHECK(workspace.arrangement().dividers.size() == 1 && workspace.arrangement().dividers[0].orientation == SplitOrientation::Vertical);
    workspace.attach(nullptr);
}

//=============================================================================================================

/** A WorkbenchHost without a toolkit: its windows are surfaces, its event loop a few ticks. */
class FakeWorkbenchHost : public WorkbenchHost
{
public:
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
        return "fake";
    }

    bool native_menus() const override
    {
        return true;
    }

    void set_menus(const std::vector<MenuItemDescription>& items) override
    {
        menus = items;
    }

    int run(RenderSurfaceClient& root, const std::function<void(std::int64_t)>& tick) override
    {
        root.attach(&main);
        int drawn = 0;
        // The user asks to close after the third frame; the close handler decides
        for (std::int64_t now = 0; !m_closed && drawn < 100; now += 16) {
            run_posted();
            tick(now);
            ++drawn;
            ++frames;
            if (drawn >= 3 && may_close()) {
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

    int open_window(RenderSurfaceClient& client, const std::string& title, int /*width*/, int /*height*/) override
    {
        const int id = m_next++;
        client.attach(&main);
        windows[id] = {&client, title};
        return id;
    }

    void close_window(int id) override
    {
        if (const auto it = windows.find(id); it != windows.end()) {
            it->second.first->attach(nullptr);
            windows.erase(it);
        }
    }

    void post(std::function<void()> task) override
    {
        posted.push_back(std::move(task));
    }

    double last_frame_ms() const override
    {
        return 1.0;
    }

    std::int64_t frame_count() const override
    {
        return frames;
    }

    /** The user closes a window. */
    void user_closes(int id)
    {
        if (const auto it = windows.find(id); it != windows.end()) {
            it->second.first->attach(nullptr);
            windows.erase(it);
            window_closed(id);
        }
    }

    /** The user chooses a native menu entry. */
    void user_chooses(const std::string& id)
    {
        run_command(id);
    }

    /** Runs the posted tasks. */
    void run_posted()
    {
        std::vector<std::function<void()>> tasks;
        tasks.swap(posted);
        for (const std::function<void()>& task : tasks) {
            task();
        }
    }

    CountingSurface main;
    std::vector<MenuItemDescription> menus;
    std::map<int, std::pair<RenderSurfaceClient*, std::string>> windows;
    std::vector<std::function<void()>> posted;
    std::int64_t frames = 0;

private:
    std::string m_error;
    bool m_closed = false;
    int m_next = 1;
};

//=============================================================================================================

void test_workbench_host()
{
    SolidView a(Color{10, 20, 30});
    SolidView b(Color{40, 50, 60});
    SolidView c(Color{70, 80, 90});
    TileWorkspace workspace;
    CountingSurface surface;
    workspace.attach(&surface);
    workspace.set_view_size(1000.0, 600.0);
    std::vector<std::string> detached;
    std::vector<std::string> docked;
    TileWorkspace::Callbacks callbacks;
    callbacks.detach_requested = [&](const std::string& id) {
        detached.push_back(id);
    };
    callbacks.redock_requested = [&](const std::string& id) {
        docked.push_back(id);
    };
    workspace.set_callbacks(callbacks);
    workspace.add_tile(tile("a", a));
    workspace.add_tile(tile("b", b), "a", DockSide::Bottom);
    workspace.add_tile(tile("c", c), "a", DockSide::Right);

    FakeWorkbenchHost host;
    const FontTextMetrics metrics(FontLibrary::shared());
    host.show_detached_tiles(&workspace, &metrics);

    // A detached tile opens a window with the tile's title; the application's own callback still runs
    CHECK(workspace.detach("b"));
    CHECK(detached == std::vector<std::string>{"b"});
    const int window = host.detached_tile_window("b");
    CHECK(window > 0 && host.windows.size() == 1 && host.windows[window].second == "Tile b");
    CHECK(host.windows[window].first == workspace.detached_view("b"));
    // Its Dock button closes the window at once and docks the tile after the event
    auto* view = static_cast<DetachedTileView*>(workspace.detached_view("b"));
    CHECK(view != nullptr);
    if (view) {
        view->resize(RenderSurfaceSize{600, 400, 600, 400, 1.0});
        static_cast<void>(view->frame(target_of(600, 400)));
        click(*view, view->dock_button().center());
    }
    CHECK(docked == std::vector<std::string>{"b"});
    CHECK(host.windows.empty() && host.detached_tile_window("b") == 0 && !workspace.layout().contains("b"));
    host.run_posted();
    CHECK(workspace.layout().contains("b") && workspace.detached_view("b") == nullptr);

    // Closing the window docks the tile; other windows go to the window closed handler
    CHECK(workspace.detach("c"));
    std::vector<int> closed;
    host.set_window_closed_handler([&](int id) {
        closed.push_back(id);
    });
    SolidView other(Color{1, 2, 3});
    const int extra = host.open_window(other, "Other", 300, 200);
    host.user_closes(host.detached_tile_window("c"));
    CHECK(workspace.layout().contains("c") && closed.empty());
    host.user_closes(extra);
    CHECK(closed == std::vector<int>{extra});

    // Menus go to the command handler; the close handler may keep the window open
    std::vector<std::string> commands;
    host.set_command_handler([&](const std::string& id) {
        commands.push_back(id);
    });
    host.user_chooses("palette.open");
    CHECK(commands == std::vector<std::string>{"palette.open"});
    int asked = 0;
    host.set_close_handler([&]() {
        return ++asked >= 2;
    });
    int ticks = 0;
    const int drawn = host.run(a, [&](std::int64_t) { ++ticks; });
    CHECK(drawn == 4 && asked == 2 && ticks == 4);
    host.set_close_handler({});
    CHECK(host.run(a, [&](std::int64_t) { host.close(); }) == 1);

    // Disconnecting closes the windows, docks their tiles and gives the workspace its callbacks back
    CHECK(workspace.detach("b"));
    CHECK(host.windows.size() == 1);
    host.show_detached_tiles(nullptr);
    CHECK(host.windows.empty() && workspace.layout().contains("b"));
    CHECK(workspace.detach("c") && host.windows.empty() && detached.back() == "c");
    CHECK(workspace.redock("c"));
    workspace.attach(nullptr);
}

//=============================================================================================================

void test_palette()
{
    CHECK(fuzzy_match_score("", "anything") == 0);
    CHECK(fuzzy_match_score("xyz", "Start recording") < 0);
    CHECK(fuzzy_match_score("rec", "Start recording") > fuzzy_match_score("rec", "Reset the colour"));
    CHECK(fuzzy_match_score("sr", "Start recording") > 0);

    CommandPalette palette;
    palette.set_entries({entry("record.start", "Start recording", "Recording", "Ctrl+R"), entry("record.stop", "Stop recording", "Recording"),
                         entry("hpi.fit", "Fit head position", "Head position"), entry("device.impedance", "Measure impedances", "Devices", {}, false)});
    palette.note_used("hpi.fit");
    palette.open();
    CHECK(palette.is_open());
    // Without a query the recent entry comes first
    CHECK(palette.results().size() == 4 && palette.selected_entry() && palette.selected_entry()->id == "hpi.fit");
    for (const char32_t c : std::u32string(U"stop")) {
        palette.handle_key(character(c));
    }
    CHECK(palette.query() == "stop" && palette.selected_entry() && palette.selected_entry()->id == "record.stop");
    palette.handle_key(key(Key::Backspace));
    CHECK(palette.query() == "sto");
    palette.set_query("rec");
    CHECK(palette.results().size() >= 2);
    palette.handle_key(key(Key::Down));
    CHECK(palette.selected() == 1);
    palette.handle_key(key(Key::Up));
    palette.handle_key(key(Key::Up));
    CHECK(palette.selected() == 0);
    // Disabled entries are shown but do not run
    palette.set_query("imped");
    CHECK(palette.results().size() == 1);
    CHECK(palette.handle_key(key(Key::Return)).empty() && palette.is_open());
    palette.set_query("start");
    CHECK(palette.handle_key(key(Key::Return)) == "record.start");
    CHECK(!palette.is_open() && palette.recent().front() == "record.start");
    palette.open();
    palette.handle_key(key(Key::Escape));
    CHECK(!palette.is_open());

    // Drawn as a card in a window; a click on a row runs it
    palette.open();
    const Rect card = palette.layout(Rect{0.0, 0.0, 1200.0, 800.0});
    const FontTextMetrics metrics(FontLibrary::shared());
    const DisplayList list = palette.draw(card.adjusted(-20.0, -20.0, 20.0, 20.0), Theme::light(), metrics);
    CHECK(!list.commands.empty() && card.width > 400.0);
    const Point row{card.center().x, card.y + 54.0 + 6.0 + 28.0 + 20.0};
    palette.handle_pointer(pointer(PointerEvent::Type::Move, row));
    CHECK(!palette.handle_pointer(pointer(PointerEvent::Type::Release, row)).empty());
}

//=============================================================================================================

void test_generated_controls()
{
    std::vector<ControlDescription> controls;
    const auto describe = [&controls](const std::string& id, ControlDescription::Kind kind) -> ControlDescription& {
        ControlDescription c;
        c.id = id;
        c.kind = kind;
        c.label = id;
        c.group = "Device";
        controls.push_back(c);
        return controls.back();
    };
    controls.reserve(8);
    describe("on", ControlDescription::Kind::Bool).value = true;
    ControlDescription& rate = describe("rate", ControlDescription::Kind::Double);
    rate.value = 50.0;
    rate.minimum = 0.0;
    rate.maximum = 100.0;
    rate.step = 1.0;
    rate.decimals = 0;
    rate.unit = "Hz";
    ControlDescription& mode = describe("mode", ControlDescription::Kind::Choice);
    mode.choices = {{"a", "A"}, {"b", "B"}, {"c", "C"}};
    mode.value = std::string("a");
    ControlDescription& filter = describe("filter", ControlDescription::Kind::Choice);
    filter.choices = {{"1", "1"}, {"2", "2"}, {"3", "3"}, {"4", "4"}, {"5", "5"}};
    describe("name", ControlDescription::Kind::Text).value = std::string("amp");
    describe("measure", ControlDescription::Kind::Command);
    ControlDescription& state = describe("state", ControlDescription::Kind::Status);
    state.value = std::string("Ready");
    state.severity = SettingField::Tone::Positive;
    ControlDescription& locked = describe("locked", ControlDescription::Kind::Int);
    locked.value = 3;
    locked.minimum = 0;
    locked.maximum = 10;
    locked.enabled = false;

    SettingsForm form;
    add_controls(form, controls);
    CHECK(form.fields().size() == controls.size());
    CHECK(form.field("on")->style == SettingField::Style::Switch);
    CHECK(form.field("rate")->style == SettingField::Style::Slider && form.field("rate")->unit == " Hz");
    CHECK(form.field("mode")->style == SettingField::Style::Segmented);
    CHECK(form.field("filter")->style == SettingField::Style::Select);
    CHECK(form.field("measure")->kind == SettingField::Kind::Action);
    CHECK(form.field("state")->kind == SettingField::Kind::Info && form.field("state")->tone == SettingField::Tone::Positive);
    CHECK(!form.is_enabled("locked") && form.is_enabled("rate"));
    CHECK(form.get<std::string>("filter") == "1");

    int triggered = 0;
    form.add_listener([&triggered](const std::string& k, const std::optional<SettingValue>& value) {
        if (k == "measure" && !value) {
            ++triggered;
        }
    });
    FormView view(form);
    view.set_view_size(520.0, 900.0);

    // Switch
    click(view, view.editor_rect("on")->center());
    CHECK(!form.get<bool>("on"));
    // Slider: a click on the track sets the value at that position, rounded to the step
    const Rect track = *view.editor_rect("rate", FormView::Part::Track);
    click(view, {track.x + 7.0 + 0.25 * (track.width - 14.0), track.center().y});
    CHECK(std::abs(form.get<double>("rate") - 25.0) < 1e-9);
    // The numeric field takes typed numbers, clamped to the range
    click(view, view.editor_rect("rate", FormView::Part::Field)->center());
    CHECK(view.focused_key() == "rate");
    for (int i = 0; i < 4; ++i) {
        view.handle_key(key(Key::Backspace));
    }
    for (const char32_t c : std::u32string(U"140")) {
        view.handle_key(character(c));
    }
    view.handle_key(key(Key::Return));
    CHECK(std::abs(form.get<double>("rate") - 100.0) < 1e-9);
    // Segmented control: the third segment
    const Rect segments = *view.editor_rect("mode");
    click(view, {segments.x + segments.width * 5.0 / 6.0, segments.center().y});
    CHECK(form.get<std::string>("mode") == "c");
    // Select box: opens a list, the keyboard picks the last option
    click(view, view.editor_rect("filter")->center());
    CHECK(view.open_select() == "filter" && view.select_list().is_open());
    view.handle_key(key(Key::End));
    view.handle_key(key(Key::Return));
    CHECK(form.get<std::string>("filter") == "5" && view.open_select().empty());
    // Command
    click(view, view.editor_rect("measure")->center());
    CHECK(triggered == 1);
    // A disabled control ignores input
    click(view, view.editor_rect("locked")->center());
    CHECK(form.get<int>("locked") == 3);

    // Live updates from outside: value, status and enabled state
    ControlDescription update = state;
    update.value = std::string("Impedance high");
    update.severity = SettingField::Tone::Warning;
    CHECK(update_control(form, update));
    CHECK(form.get<std::string>("state") == "Impedance high" && form.field("state")->tone == SettingField::Tone::Warning);
    locked.enabled = true;
    locked.value = 7;
    CHECK(update_control(form, locked));
    CHECK(form.is_enabled("locked") && form.get<int>("locked") == 7);
    ControlDescription unknown;
    unknown.id = "missing";
    CHECK(!update_control(form, unknown));

    // Keyboard: Tab moves through the enabled controls, Space toggles the switch, arrows step numbers
    view.handle_key(key(Key::Tab));
    CHECK(view.focused_control() == "on");
    view.handle_key(character(U' '));
    CHECK(form.get<bool>("on"));
    view.handle_key(key(Key::Tab));
    CHECK(view.focused_control() == "rate");
    view.handle_key(key(Key::Left));
    CHECK(std::abs(form.get<double>("rate") - 99.0) < 1e-9);
    view.handle_key(key(Key::Tab, Modifier::Shift));
    CHECK(view.focused_control() == "on");
}

//=============================================================================================================

void test_theme_contrast()
{
    const std::vector<Theme::TraceType> traces = {Theme::TraceType::MEGMagnetometer, Theme::TraceType::MEGGradiometer, Theme::TraceType::EEG,
                                                  Theme::TraceType::EOG, Theme::TraceType::ECG, Theme::TraceType::EMG,
                                                  Theme::TraceType::Stimulus, Theme::TraceType::Misc, Theme::TraceType::HbO,
                                                  Theme::TraceType::HbR};
    for (const Theme& t : {Theme::light(), Theme::dark()}) {
        // WCAG AA: 4.5:1 for text, 3:1 for graphics such as traces
        for (const Color surface : {t.background, t.surface, t.surface_raised, t.surface_sunken, t.chrome, t.field}) {
            CHECK(contrast_ratio(t.text, surface) >= 7.0);
            CHECK(contrast_ratio(t.muted_text, surface) >= 4.5);
            CHECK(contrast_ratio(t.accent_foreground, surface) >= 4.5);
            for (const Color semantic : {t.positive, t.warning, t.negative, t.info}) {
                CHECK(contrast_ratio(semantic, surface) >= 4.5);
            }
            for (const Theme::TraceType type : traces) {
                CHECK(contrast_ratio(t.trace_color(type), surface) >= 3.0);
            }
        }
        CHECK(contrast_ratio(t.accent_text, t.accent) >= 4.5);
        CHECK(contrast_ratio(t.accent_text, t.accent_hover) >= 4.5);
        CHECK(contrast_ratio(t.accent_foreground, t.accent_subtle) >= 4.5);
        CHECK(contrast_ratio(t.text, t.selection) >= 4.5);
        CHECK(contrast_ratio(t.alarm_high_text, t.alarm_high) >= 4.5);
        CHECK(contrast_ratio(t.alarm_medium_text, t.alarm_medium) >= 4.5);
        CHECK(contrast_ratio(t.alarm_low_text, t.alarm_low) >= 4.5);
        // The low alarm (teal) is told apart from the brand ice
        CHECK(contrast_ratio(t.alarm_low, t.ice) >= 1.5);
        // No pure white text in the dark theme
        CHECK(!t.is_dark || !(t.text == Color::white()));
        CHECK(t.space(2) == 8.0 && t.shadow(Theme::Elevation::Flat).blur == 0.0 && t.shadow(Theme::Elevation::Modal).blur > 0.0);
    }
    CHECK(std::abs(contrast_ratio(Color::black(), Color::white()) - 21.0) < 1e-9);
    CHECK(blend_over(Color::white(), Color{0, 0, 0, 128}) == (Color{127, 127, 127, 255}));
    CHECK(Theme::light().accent == (Color{1, 76, 163}));
}

//=============================================================================================================

void test_icons_and_painter()
{
    for (int i = 0; i <= static_cast<int>(Icon::Brain); ++i) {
        const auto icon = static_cast<Icon>(i);
        CHECK(!icon_name(icon).empty());
        CHECK(icon_from_name(icon_name(icon)) == icon);
        Canvas canvas(24.0, 24.0);
        draw_icon(canvas, icon, Rect{0.0, 0.0, 24.0, 24.0}, Color::black());
        CHECK(!canvas.display_list().commands.empty());
    }
    CHECK(!icon_from_name("no such icon").has_value());
    CHECK(severity_icon(StatusSeverity::AlarmHigh) != severity_icon(StatusSeverity::AlarmMedium));
    CHECK(severity_icon(StatusSeverity::AlarmMedium) != severity_icon(StatusSeverity::AlarmLow));
    CHECK(severity_name(StatusSeverity::AlarmLow) == "alarm_low");

    HitRegions regions;
    regions.add(HitRegion{Rect{0.0, 0.0, 100.0, 100.0}, "under", {}, true, CursorShape::Default});
    regions.add(HitRegion{Rect{10.0, 10.0, 20.0, 20.0}, "over", {}, true, CursorShape::Default});
    regions.add(HitRegion{Rect{50.0, 50.0, 20.0, 20.0}, "passive", {}, false, CursorShape::Default});
    CHECK(regions.at({15.0, 15.0})->id == "over");
    CHECK(regions.next_focus({}) == "under" && regions.next_focus("under") == "over" && regions.next_focus("over") == "under");
    CHECK(regions.next_focus("under", true) == "over");

    PopupMenu menu;
    MenuItemDescription first;
    first.id = "one";
    first.label = "One";
    MenuItemDescription disabled;
    disabled.id = "two";
    disabled.label = "Two";
    disabled.enabled = false;
    const FontTextMetrics metrics(FontLibrary::shared());
    menu.open({first, disabled}, Rect{10.0, 10.0, 80.0, 24.0}, Rect{0.0, 0.0, 400.0, 300.0}, Theme::light(), metrics);
    CHECK(menu.is_open() && menu.rect().y > 34.0);
    menu.handle_key(key(Key::Down));
    menu.handle_key(key(Key::Down));
    CHECK(menu.highlighted() == 0);
    CHECK(menu.handle_key(key(Key::Return)) == "one" && !menu.is_open());
}

//=============================================================================================================

void test_compositor()
{
    SolidView child(Color{1, 2, 3});
    SurfaceCompositor compositor;
    int draws = 0;
    const auto paint = [&draws]() {
        ++draws;
        Canvas canvas(100.0, 50.0, Color{9, 9, 9});
        return canvas.take();
    };
    for (int frame = 0; frame < 3; ++frame) {
        compositor.begin(target_of(200, 100, 2.0), Color::white());
        compositor.add_layer("chrome", Rect{0.0, 0.0, 100.0, 50.0}, 1, paint);
        compositor.add_client(child, Rect{100.0, 50.0, 100.0, 50.0});
        const GPUFrame composed = compositor.finish();
        CHECK(composed.passes.size() == 1);
        CHECK(composed.passes[0].draws.size() == 2);
        // The child's clear is a fill of its rectangle in device pixels
        CHECK(composed.passes[0].draws[1].viewport == (GPURect{200, 100, 200, 100}));
    }
    // An unchanged layer is drawn once
    CHECK(draws == 1 && compositor.layer_draws() == 1);
    compositor.begin(target_of(200, 100, 2.0), Color::white());
    compositor.add_layer("chrome", Rect{0.0, 0.0, 100.0, 50.0}, 2, paint);
    static_cast<void>(compositor.finish());
    CHECK(draws == 2);
    CHECK((SurfaceCompositor::pixel_rect(Rect{0.5, 0.25, 10.0, 10.0}, 2.0) == GPURect{1, 1, 20, 20}));
}

//=============================================================================================================

void test_compositor_damage()
{
    SolidView child(Color{1, 2, 3});
    SurfaceCompositor compositor;
    std::uint64_t revision = 1;
    Rect layer{0.0, 0.0, 100.0, 50.0};
    bool withLayer = true;
    const auto compose = [&](const GPUFrameTarget& target) {
        compositor.begin(target, Color::white());
        if (withLayer) {
            compositor.add_layer("chrome", layer, revision, []() {
                return Canvas(10.0, 10.0, Color{9, 9, 9}).take();
            });
        }
        compositor.add_client(child, Rect{100.0, 50.0, 100.0, 50.0});
        return compositor.finish();
    };
    const GPUFrameTarget target = target_of(200, 100, 2.0);
    // The first frame is drawn whole, an unchanged one not at all
    CHECK(!compose(target).damage);
    std::optional<std::vector<GPURect>> damage = compose(target).damage;
    CHECK(damage && damage->empty());
    // A layer drawn again damages its pixels
    revision = 2;
    damage = compose(target).damage;
    CHECK(damage && (*damage == std::vector<GPURect>{GPURect{0, 0, 200, 100}}));
    // A moved layer damages where it was and where it is
    layer = Rect{0.0, 60.0, 40.0, 20.0};
    damage = compose(target).damage;
    CHECK(damage && damage->size() == 2 && std::ranges::count(*damage, GPURect{0, 0, 200, 100}) == 1 && std::ranges::count(*damage, GPURect{0, 120, 80, 40}) == 1);
    // A layer that goes damages where it was
    withLayer = false;
    damage = compose(target).damage;
    CHECK(damage && (*damage == std::vector<GPURect>{GPURect{0, 120, 80, 40}}));
    // A child without damage of its own is compared with its last frame
    child.set_color(Color{4, 5, 6});
    damage = compose(target).damage;
    CHECK(damage && (*damage == std::vector<GPURect>{GPURect{200, 100, 200, 100}}));
    damage = compose(target).damage;
    CHECK(damage && damage->empty());
    // A child's own damage is moved into its rectangle and clipped to it
    child.damage = std::vector<GPURect>{GPURect{10, 20, 30, 40}, GPURect{190, 90, 50, 50}};
    damage = compose(target).damage;
    CHECK(damage && damage->size() == 2 && std::ranges::count(*damage, GPURect{210, 120, 30, 40}) == 1 && std::ranges::count(*damage, GPURect{390, 190, 10, 10}) == 1);
    // Another size or clear colour draws everything; so does a rectangle marked by the owner
    CHECK(!compose(target_of(200, 100, 1.0)).damage);
    child.damage = std::vector<GPURect>{};
    static_cast<void>(compose(target_of(200, 100, 1.0)));
    compositor.begin(target_of(200, 100, 1.0), Color::black());
    compositor.add_client(child, Rect{100.0, 50.0, 100.0, 50.0});
    CHECK(!compositor.finish().damage);
    compositor.begin(target_of(200, 100, 1.0), Color::black());
    compositor.add_client(child, Rect{100.0, 50.0, 100.0, 50.0});
    compositor.add_damage_rect(Rect{1.0, 2.0, 3.0, 4.0});
    damage = compositor.finish().damage;
    CHECK(damage && (*damage == std::vector<GPURect>{GPURect{1, 2, 3, 4}}));
}

//=============================================================================================================

void test_embedded_services()
{
    // A child asks its surface for a file dialog, the clipboard or text input; the composing client's host answers,
    // with the caret moved to where the child lies
    SolidView owner(Color{0, 0, 0});
    ServiceSurface host;
    owner.attach(&host);
    SolidView child(Color{1, 2, 3});
    EmbeddedSurface surface(owner);
    child.attach(&surface);
    SurfaceCompositor compositor;
    compositor.begin(target_of(400, 300), Color::white());
    compositor.add_client(child, Rect{100.0, 50.0, 200.0, 100.0});
    static_cast<void>(compositor.finish());

    FileDialogRequest request;
    request.kind = FileDialogRequest::Kind::Open;
    request.filters = {FileDialogFilter{"FIFF files", "fif;fiff"}};
    std::vector<std::string> chosen;
    CHECK(child.surface()->show_file_dialog(request, [&chosen](const std::vector<std::string>& paths) {
        chosen = paths;
    }));
    CHECK(host.dialogs.size() == 1 && host.dialogs.front().filters.front().pattern == "fif;fiff");
    CHECK((chosen == std::vector<std::string>{"/data/sub-01_raw.fif"}));
    child.surface()->set_clipboard_text("MEG 0113");
    CHECK(host.clipboard == "MEG 0113" && child.surface()->clipboard_text() == "MEG 0113");
    child.surface()->set_text_input(true, Rect{10.0, 20.0, 2.0, 16.0});
    CHECK(host.textInput && (host.caret == Rect{110.0, 70.0, 2.0, 16.0}));

    // Without a host the services are absent
    owner.attach(nullptr);
    CHECK(!child.surface()->show_file_dialog(request, [](const std::vector<std::string>&) {}));
    CHECK(child.surface()->clipboard_text().empty());
    child.attach(nullptr);
}

//=============================================================================================================

void build_shell(WorkbenchShell& shell, TileWorkspace& workspace, RenderSurfaceClient& view)
{
    shell.set_identity("MNE Scan", "sub-01", "Oddball");
    std::vector<WorkflowStep> steps;
    for (const auto& [id, state] : {std::pair{"session", WorkflowStep::State::Done}, std::pair{"devices", WorkflowStep::State::Current},
                                    std::pair{"record", WorkflowStep::State::Upcoming}}) {
        WorkflowStep step;
        step.id = id;
        step.label = id;
        step.state = state;
        steps.push_back(step);
    }
    shell.set_steps(steps);
    shell.set_health({HealthIndicator{"hpi", "HPI", "1.2 mm", StatusSeverity::Positive, ""}});
    shell.set_recording(RecordingState::Recording, 65000, {});
    shell.set_rail({RailEntry{"sources", Icon::Plug, "Sources", 2, false}, RailEntry{"help", Icon::Help, "Help", 0, true}});
    StatusItem status;
    status.id = "service";
    status.text = "Connected";
    status.severity = StatusSeverity::Positive;
    shell.set_status({status});
    EventStripContent strip;
    strip.start = 0.0;
    strip.end = 30.0;
    strip.now = 30.0;
    strip.keys = {MarkerKey{"1", "Standard", Color{1, 76, 163}}};
    strip.markers = {TimelineMarker{10.0, "1", Color{1, 76, 163}, false, 0.0}, TimelineMarker{20.0, "Note", Color{141, 198, 63}, true, 0.0}};
    shell.set_event_strip(strip);
    CHECK(shell.event_strip() != nullptr && shell.event_strip()->markers.size() == 2);
    WorkbenchTile t = tile("raw", view);
    QuickControl filter;
    filter.id = "filter";
    filter.label = "Filter";
    filter.icon = Icon::Filter;
    filter.on = true;
    t.quick_controls = {filter};
    t.status = StatusSeverity::Positive;
    t.status_text = "Live";
    workspace.add_tile(t);
    shell.palette().set_entries({entry("record.stop", "Stop recording", "Recording", "Ctrl+Shift+R"), entry("marker.note", "Add note", "Events", "N")});
}

void test_shell()
{
    SolidView view(Color{255, 255, 255});
    TileWorkspace workspace;
    WorkbenchShell shell(workspace);
    CountingSurface surface;
    shell.attach(&surface);
    shell.set_view_size(1280.0, 800.0);
    std::vector<std::string> commands;
    WorkbenchShell::Callbacks callbacks;
    callbacks.command = [&commands](const std::string& command) {
        commands.push_back(command);
    };
    shell.set_callbacks(callbacks);
    build_shell(shell, workspace, view);
    InspectorSection section;
    section.id = "device";
    section.title = "Device";
    section.rows = {InspectorRow{"Rate", "1000 Hz", StatusSeverity::Neutral, true, -1.0}};
    shell.set_inspector("Inspector", {section});

    // Clicks on the chrome are commands
    click(shell, shell.region_rect("record.stop")->center());
    click(shell, shell.region_rect("step.devices")->center());
    click(shell, shell.region_rect("rail.sources")->center());
    click(shell, shell.region_rect("marker.add.1")->center());
    CHECK((commands == std::vector<std::string>{"record.stop", "step.devices", "rail.sources", "marker.add.1"}));
    // The inspector's sections collapse
    click(shell, shell.region_rect("inspector.toggle.device")->center());
    CHECK(!shell.inspector_sections().front().expanded);

    // Ctrl+K opens the palette; it is modal and runs the chosen entry
    commands.clear();
    shell.handle_key(character(U'K', Modifier::Ctrl));
    CHECK(shell.palette().is_open());
    for (const char32_t c : std::u32string(U"note")) {
        shell.handle_key(character(c));
    }
    shell.handle_key(key(Key::Return));
    CHECK(!shell.palette().is_open() && commands == std::vector<std::string>{"marker.note"});
    // Shortcuts of palette entries run without the palette; marker keys add events
    shell.handle_key(character(U'R', Modifier::Ctrl | Modifier::Shift));
    shell.handle_key(character(U'1'));
    CHECK((commands == std::vector<std::string>{"marker.note", "record.stop", "marker.add.1"}));

    // Tab moves the keyboard focus through the chrome; Return runs the focused control
    shell.handle_key(key(Key::Tab));
    CHECK(!shell.focused_control().empty());
    commands.clear();
    shell.handle_key(key(Key::Return));
    CHECK(commands.size() == 1);
    shell.handle_key(key(Key::Escape));
    CHECK(shell.focused_control().empty());

    // A click into the workspace gives the view the keys
    const Rect area = shell.workspace_rect();
    const Rect content = *workspace.content_rect("raw");
    click(shell, {area.x + content.center().x, area.y + content.center().y});
    CHECK(!view.pointers.empty());
    shell.handle_key(character(U'q'));
    CHECK(!view.keys.empty() && view.keys.back().character == U'q');

    // A safety-critical confirmation is modal and needs its acknowledgement
    ConfirmationDialog dialog;
    dialog.id = "stop";
    dialog.title = "Stop the recording?";
    dialog.message = "The file is closed.";
    dialog.destructive = true;
    dialog.acknowledgement = "The stimulation has ended";
    shell.show_dialog(dialog);
    static_cast<void>(shell.frame(target_of(1280, 800)));
    commands.clear();
    CHECK(!shell.region_rect("dialog.confirm.stop").has_value());
    click(shell, shell.region_rect("record.stop").value_or(Rect{}).center());
    CHECK(commands.empty());
    click(shell, shell.region_rect("dialog.acknowledge.stop")->center());
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, shell.region_rect("dialog.confirm.stop")->center());
    CHECK((commands == std::vector<std::string>{"dialog.acknowledge.stop", "dialog.confirm.stop"}) && !shell.dialog());

    // Toasts appear and time out; alerts are acknowledged in the alert centre
    ToastMessage toast;
    toast.id = "saved";
    toast.title = "Saved";
    toast.duration_ms = 1000;
    shell.show_toast(toast);
    CHECK(shell.toasts() == std::vector<std::string>{"saved"});
    for (std::int64_t t = 0; t < 2400; t += 50) {
        shell.tick(t);
    }
    CHECK(shell.toasts().empty());
    shell.set_alerts({AlertEntry{"coil", StatusSeverity::AlarmMedium, "Coil 4", "Fit 0.96", "12:00", false}});
    click(shell, shell.region_rect("alerts.toggle")->center());
    CHECK(shell.alert_centre_open());
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, shell.region_rect("alert.acknowledge.coil")->center());
    CHECK(commands.back() == "alert.acknowledge.coil");
    shell.attach(nullptr);
}

//=============================================================================================================

void test_shell_damage()
{
    // A shell drawn incrementally, frame after frame, equals the same frames drawn whole
    const FontTextMetrics metrics(FontLibrary::shared());
    SettingsForm form;
    ControlDescription on;
    on.id = "on";
    on.label = "Filter";
    on.value = true;
    add_controls(form, std::vector<ControlDescription>{on});
    FormView panel(form, Theme::light());
    SolidView view(Color{250, 250, 250});
    TileWorkspace workspace;
    WorkbenchShell shell(workspace);
    CountingSurface surface;
    shell.attach(&surface);
    shell.set_text_metrics(&metrics);
    build_shell(shell, workspace, view);
    InspectorSection section;
    section.id = "panel";
    section.title = "Panel";
    section.client = &panel;
    section.client_height = 80.0;
    shell.set_inspector("Inspector", {section});
    shell.set_view_size(900.0, 560.0);
    const GPUFrameTarget target = target_of(900, 560, 2.0);
    SoftwareRenderer incremental;
    incremental.set_fonts(FontLibrary::shared());
    SoftwareRenderer whole;
    whole.set_fonts(FontLibrary::shared());
    std::int64_t now = 0;
    const auto step = [&]() {
        now += 40;
        shell.tick(now);
        const GPUFrame frame = shell.frame(target);
        const Image& drawn = incremental.redraw(frame, shell.resources());
        CHECK(drawn == whole.render(frame, shell.resources()));
        return frame.damage;
    };
    static_cast<void>(step());
    static_cast<void>(step());
    // Nothing changed: nothing to draw
    std::optional<std::vector<GPURect>> damage = step();
    CHECK(damage && damage->empty());
    // A hover changes a few pixels of the top bar
    shell.handle_pointer(pointer(PointerEvent::Type::Move, shell.region_rect("palette.open")->center()));
    damage = step();
    CHECK(damage && !damage->empty() && damage->front().height < 120);
    // The recording clock, a toast sliding in and out, the view's content, the palette
    shell.set_recording(RecordingState::Recording, 66000, {});
    static_cast<void>(step());
    ToastMessage toast;
    toast.id = "saved";
    toast.title = "Saved";
    toast.duration_ms = 200;
    shell.show_toast(toast);
    for (int i = 0; i < 12; ++i) {
        static_cast<void>(step());
    }
    view.set_color(Color{240, 250, 255});
    static_cast<void>(step());
    shell.handle_key(character(U'K', Modifier::Ctrl));
    static_cast<void>(step());
    shell.handle_key(character(U'n'));
    static_cast<void>(step());
    shell.handle_key(key(Key::Escape));
    static_cast<void>(step());
    damage = step();
    CHECK(damage && damage->empty());
    shell.attach(nullptr);
}

//=============================================================================================================

void test_goldens()
{
    const FontTextMetrics metrics(FontLibrary::shared());
    for (const Theme& theme : {Theme::light(), Theme::dark()}) {
        SettingsForm form;
        ControlDescription on;
        on.id = "on";
        on.label = "Filter";
        on.value = true;
        ControlDescription rate;
        rate.id = "rate";
        rate.kind = ControlDescription::Kind::Double;
        rate.label = "Cutoff";
        rate.value = 40.0;
        rate.minimum = 1.0;
        rate.maximum = 100.0;
        rate.decimals = 0;
        rate.unit = "Hz";
        ControlDescription mode;
        mode.id = "mode";
        mode.kind = ControlDescription::Kind::Choice;
        mode.label = "Mode";
        mode.choices = {{"a", "Running"}, {"b", "Cumulative"}};
        mode.value = std::string("a");
        const std::vector<ControlDescription> controls = {on, rate, mode};
        add_controls(form, controls);
        FormView panel(form, theme);
        TileWorkspace workspace(theme);
        WorkbenchShell shell(workspace, theme);
        shell.set_text_metrics(&metrics);
        build_shell(shell, workspace, panel);
        shell.set_view_size(640.0, 420.0);
        SoftwareRenderer renderer;
        renderer.set_fonts(FontLibrary::shared());
        const Image image = renderer.render(shell.frame(target_of(640, 420)), shell.resources());
        CHECK(image.width == 640 && image.height == 420);
        CHECK(scene_golden::matches_png(image, std::string(GOLDEN_DIR) + (theme.is_dark ? "/workbench_dark.png" : "/workbench_light.png")));
    }
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

void test_shell_text_input()
{
    // The palette composes with input methods and pastes; compositions reach the view that has the keys
    SolidView view(Color{255, 255, 255});
    TileWorkspace workspace;
    WorkbenchShell shell(workspace);
    ServiceSurface surface;
    shell.attach(&surface);
    shell.set_view_size(1280.0, 800.0);
    build_shell(shell, workspace, view);
    shell.open_palette();
    CHECK(surface.textInput && surface.caret.height > 0.0);
    surface.clipboard = "spec\nignored";
    CHECK(shell.handle_key(character(U'V', Modifier::Meta)) && shell.palette().query() == "spec");
    TextEditingEvent composing;
    composing.text = "tr";
    CHECK(shell.handle_text_editing(composing) && shell.palette().composition() == "tr");
    shell.handle_key(character(U'u', Modifier::None));
    CHECK(shell.palette().query() == "specu" && shell.palette().composition().empty());
    KeyEvent escape;
    escape.key = Key::Escape;
    shell.handle_key(escape);
    CHECK(!shell.palette().is_open() && !surface.textInput);
    // Without the palette and a view that has the keys, nothing composes
    CHECK(!shell.handle_text_editing(composing));
}

void test_narrow_headers()
{
    SolidView view(Color{255, 255, 255});
    const FontTextMetrics metrics(FontLibrary::shared());
    // A stack of four conditions, as MNE Scan shows its evoked responses
    TileWorkspace workspace;
    workspace.set_text_metrics(&metrics);
    for (int i = 0; i < 4; ++i) {
        WorkbenchTile evoked = tile("e" + std::to_string(i), view);
        evoked.title = "Evoked \xC2\xB7 Auditory " + std::string(i % 2 == 0 ? "left" : "right") + (i >= 2 ? " deviant" : "");
        evoked.badge = "11 averages";
        evoked.short_badge = "11 avg";
        evoked.view_kinds = {"Butterfly", "Layout"};
        workspace.add_tile(evoked, i == 0 ? std::string() : "e0");
    }
    workspace.focus_tile("e0");
    // At every width the header keeps the icon, the full title as its tooltip, a way to every tab and, from the
    // width of the narrowest MNE Scan layout on, the number of averages
    for (int pixels = 120; pixels <= 1200; pixels += 10) {
        const auto width = static_cast<double>(pixels);
        workspace.set_view_size(width, 400.0);
        static_cast<void>(workspace.frame(target_of(pixels, 400)));
        const std::optional<Rect> title = workspace.region_rect("tab:e0");
        CHECK(title.has_value());
        if (!title) {
            continue;
        }
        const bool tabs = workspace.region_rect("tab:e1").has_value();
        CHECK(tabs != workspace.region_rect("tile:e0:stack").has_value() || width < 140.0);
        if (!tabs) {
            CHECK(workspace.tooltip(title->x + 14.0, title->center().y).starts_with("Evoked \xC2\xB7 Auditory left"));
        }
        if (width >= 260.0) {
            CHECK(workspace.region_rect("badge:e0").has_value());
            CHECK(workspace.tooltip(workspace.region_rect("badge:e0")->center().x, workspace.region_rect("badge:e0")->center().y) == "11 averages");
        }
    }
    // A narrow stack keeps its view kinds and shows a switcher, which lists the conditions
    workspace.set_view_size(440.0, 400.0);
    static_cast<void>(workspace.frame(target_of(440, 400)));
    CHECK(workspace.region_rect("tile:e0:kind:1").has_value() && workspace.region_rect("badge:e0").has_value());
    CHECK(workspace.region_rect("tile:e0:stack").has_value());
    click(workspace, workspace.region_rect("tile:e0:stack")->center());
    workspace.handle_key(key(Key::End));
    workspace.handle_key(key(Key::Return));
    CHECK(workspace.layout().focused_tile() == "e3");
    // Wide, the stack shows its tabs again
    workspace.set_view_size(1400.0, 400.0);
    static_cast<void>(workspace.frame(target_of(1400, 400)));
    CHECK(workspace.region_rect("tab:e1").has_value() && !workspace.region_rect("tile:e3:stack").has_value());

    // A tile too narrow for its view kinds lists them in its overflow menu
    TileWorkspace narrow;
    narrow.set_text_metrics(&metrics);
    std::vector<int> kinds;
    TileWorkspace::Callbacks callbacks;
    callbacks.view_kind_changed = [&](const std::string&, int kind) {
        kinds.push_back(kind);
    };
    narrow.set_callbacks(callbacks);
    WorkbenchTile raw = tile("raw", view);
    raw.title = "Raw data";
    raw.badge = "MEG 306 \xC2\xB7 1 kHz";
    raw.view_kinds = {"Traces", "Spectrum"};
    narrow.add_tile(raw);
    narrow.set_view_size(260.0, 300.0);
    static_cast<void>(narrow.frame(target_of(260, 300)));
    CHECK(!narrow.region_rect("tile:raw:kind:0").has_value());
    click(narrow, narrow.region_rect("tile:raw:menu")->center());
    narrow.handle_key(key(Key::Home));
    narrow.handle_key(key(Key::Down));
    narrow.handle_key(key(Key::Return));
    CHECK(kinds == std::vector<int>{1} && narrow.tile("raw")->view_kind == 1);
    // The badge shortened to its first part keeps the full badge as its tooltip
    const std::optional<Rect> badge = narrow.region_rect("badge:raw");
    CHECK(badge.has_value() && badge->width < 90.0 && narrow.tooltip(badge->center().x, badge->center().y) == "MEG 306 \xC2\xB7 1 kHz");
}

//=============================================================================================================

void test_event_strip_ticks()
{
    // Labels of 6 units per character, as a monospaced font would give them
    const auto measure = [](const std::string& label) {
        return 6.0 * static_cast<double>(label.size());
    };
    const auto labels_of = [](const std::vector<EventStripTick>& ticks) {
        std::vector<std::string> labels;
        for (const EventStripTick& tick : ticks) {
            if (!tick.label.empty()) {
                labels.push_back(tick.label);
            }
        }
        return labels;
    };
    // No label runs into its neighbour or out of the axis, at any width
    EventStripContent minute;
    minute.start = 940.0;
    minute.end = 1000.0;
    minute.now = 1000.0;
    for (int pixels = 20; pixels <= 1600; pixels += 7) {
        const auto width = static_cast<double>(pixels);
        const std::vector<EventStripTick> ticks = event_strip_ticks(minute, width, measure);
        double labelEnd = -1e9;
        for (const EventStripTick& tick : ticks) {
            CHECK(tick.x >= 0.0 && tick.x <= width + 1e-9 && tick.offset <= 0.0);
            if (!tick.label.empty()) {
                CHECK(tick.x + 4.0 >= labelEnd + 10.0 - 1e-9);
                labelEnd = tick.x + 4.0 + measure(tick.label);
                CHECK(labelEnd <= width + 1e-9);
            }
        }
    }
    // The narrow strip of the Pipeline rail at 1440 x 900 (about 150 units) labels every half minute, not every 10 s
    CHECK(labels_of(event_strip_ticks(minute, 150.0, measure)) == (std::vector<std::string>{"-60 s", "-30 s"}));
    // A wider strip every 10 s; the current time has a tick but no label
    const std::vector<EventStripTick> wide = event_strip_ticks(minute, 500.0, measure);
    CHECK(labels_of(wide) == (std::vector<std::string>{"-60 s", "-50 s", "-40 s", "-30 s", "-20 s", "-10 s"}));
    CHECK(!wide.empty() && wide.back().offset == 0.0 && wide.back().label.empty() && std::abs(wide.back().x - 500.0) < 1e-9);
    CHECK(labels_of(event_strip_ticks(minute, 900.0, measure)).size() == 12);
    // The ticks stay at whole steps back from the current time while the window moves with it
    EventStripContent later = minute;
    later.start += 0.37;
    later.end += 0.37;
    later.now += 0.37;
    const std::vector<EventStripTick> moved = event_strip_ticks(later, 500.0, measure);
    CHECK(labels_of(moved) == labels_of(wide) && moved.size() == wide.size() && std::abs(moved.front().x - wide.front().x) < 1e-9);
    // An hour is labelled in minutes, in the unit of the step
    EventStripContent hour;
    hour.start = 0.0;
    hour.end = 3600.0;
    hour.now = 3600.0;
    CHECK(labels_of(event_strip_ticks(hour, 400.0, measure)) == (std::vector<std::string>{"-60 min", "-50 min", "-40 min", "-30 min", "-20 min", "-10 min"}));
    // Nothing for an empty window
    EventStripContent empty;
    empty.start = 5.0;
    empty.end = 5.0;
    CHECK(event_strip_ticks(empty, 400.0, measure).empty());
}

//=============================================================================================================

int main()
{
    test_layout_operations();
    test_layout_json();
    test_divider_drag();
    test_tab_drag_and_chrome();
    test_quick_controls();
    test_detach_and_redock();
    test_workbench_host();
    test_palette();
    test_generated_controls();
    test_theme_contrast();
    test_icons_and_painter();
    test_compositor();
    test_compositor_damage();
    test_embedded_services();
    test_shell();
    test_shell_damage();
    test_shell_text_input();
    test_event_strip_ticks();
    test_narrow_headers();
    test_goldens();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All workbench tests passed\n");
    return 0;
}
