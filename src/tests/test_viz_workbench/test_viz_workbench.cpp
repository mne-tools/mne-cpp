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

#include "../common/fake_window_host.h"
#include "../common/scene_golden.h"
#include <mne/base/byte_stream.h>
#include <mne/base/temporary_directory.h>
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
#include <mne/viz/workbench/panel_dock.h>
#include <mne/viz/workbench/popup_menu.h>
#include <mne/viz/workbench/surface_compositor.h>
#include <mne/viz/workbench/tile_layout.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/tool_registry.h>
#include <mne/viz/workbench/window_layout.h>
#include <mne/viz/workbench/workbench_host.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <cstdint>
#include <cstdio>
#include <filesystem>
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

    bool handle_wheel(const WheelEvent& event) override
    {
        wheels.push_back(event);
        return true;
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
    std::vector<WheelEvent> wheels;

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
    // The controls are in the tile's header, beside its title: none covers the view
    const Rect content = *workspace.content_rect("raw");
    for (const std::string id : {"qc:raw:filter", "qc:raw:scale:inc", "qc:raw:scale:dec", "qc:raw:sensors:opt:0"}) {
        const std::optional<Rect> control = workspace.region_rect(id);
        CHECK(control && control->bottom() <= content.y && control->x > workspace.region_rect("tab:raw")->right());
    }
    // A click on a stepper's value steps nothing and does not reach the view
    click(workspace, workspace.region_rect("qc:raw:scale:value")->center());
    CHECK(reports.size() == 3 && view.pointers.empty());

    // A narrow tile keeps the first controls that fit; its menu has the others
    workspace.set_view_size(380.0, 600.0);
    static_cast<void>(workspace.frame(target_of(380, 600)));
    CHECK(workspace.region_rect("qc:raw:filter").has_value() && !workspace.region_rect("qc:raw:sensors:opt:0").has_value());
    CHECK(workspace.use_control("menu:raw:@qc:sensors:opt:0"));
    CHECK(reports.back() == "raw:sensors:3:0" && workspace.tile("raw")->quick_controls[2].selected == 0);
    // Narrower still, the stepper's buttons are in the menu as well, with the value
    workspace.set_view_size(150.0, 600.0);
    static_cast<void>(workspace.frame(target_of(150, 600)));
    CHECK(!workspace.region_rect("qc:raw:scale:inc").has_value());
    CHECK(workspace.use_control("menu:raw:@qc:scale:dec") && reports.back() == "raw:scale:1:0");
    CHECK(workspace.use_control("menu:raw:@qc:filter") && reports.back() == "raw:filter:0:0");
}

//=============================================================================================================

void test_tab_strip()
{
    SolidView view(Color{255, 255, 255});
    const FontTextMetrics metrics(FontLibrary::shared());
    TileWorkspace workspace;
    workspace.set_text_metrics(&metrics);
    std::vector<std::string> closed;
    TileWorkspace::Callbacks callbacks;
    callbacks.tile_closed = [&](const std::string& id) {
        closed.push_back(id);
    };
    workspace.set_callbacks(callbacks);
    const std::vector<std::string> titles{"Raw data", "Spectrum", "Butterfly", "Topography", "Noise covariance"};
    for (std::size_t i = 0; i < titles.size(); ++i) {
        WorkbenchTile t = tile("t" + std::to_string(i), view);
        t.title = titles[i];
        workspace.add_tile(t, i == 0 ? std::string() : "t0");
    }
    // Wide, every tab is shown at its full length
    workspace.set_view_size(1200.0, 500.0);
    static_cast<void>(workspace.frame(target_of(1200, 500)));
    for (std::size_t i = 0; i < titles.size(); ++i) {
        CHECK(workspace.region_rect("tab:t" + std::to_string(i)).has_value());
    }
    CHECK(!workspace.region_rect("tile:t4:stack").has_value());
    // Narrower, the tabs share the room; narrower still, the ones that do not fit go into the chevron's list, the
    // shown one always in view; at every width every tab is a click away
    double previous = 1e9;
    bool overflowed = false;
    for (int pixels = 1200; pixels >= 160; pixels -= 20) {
        workspace.set_view_size(pixels, 500.0);
        static_cast<void>(workspace.frame(target_of(pixels, 500)));
        const std::string active = workspace.layout().focused_tile();
        CHECK(workspace.region_rect("tab:" + active).has_value());
        const bool chevron = workspace.region_rect("tile:" + active + ":stack").has_value();
        for (std::size_t i = 0; i < titles.size(); ++i) {
            CHECK(workspace.region_rect("tab:t" + std::to_string(i)).has_value() || chevron);
        }
        const std::optional<Rect> first = workspace.region_rect("tab:t0");
        if (first && !chevron) {
            CHECK(first->width <= previous + 1e-9);
            previous = first->width;
        }
        overflowed = overflowed || chevron;
        // No tab reaches into the buttons at the right
        for (std::size_t i = 0; i < titles.size(); ++i) {
            if (const std::optional<Rect> tab = workspace.region_rect("tab:t" + std::to_string(i))) {
                CHECK(tab->right() <= workspace.region_rect("tile:" + active + ":menu")->x);
            }
        }
    }
    CHECK(overflowed);
    // The chevron lists every tab; choosing one shows it
    click(workspace, workspace.region_rect("tile:t4:stack")->center());
    workspace.handle_key(key(Key::Home));
    workspace.handle_key(key(Key::Return));
    CHECK(workspace.layout().focused_tile() == "t0");

    // Click a tab to show it, Ctrl+Tab and Ctrl+Shift+Tab to go through them, the close button to close one
    workspace.set_view_size(1200.0, 500.0);
    static_cast<void>(workspace.frame(target_of(1200, 500)));
    click(workspace, workspace.region_rect("tab:t2")->center());
    CHECK(workspace.layout().focused_tile() == "t2");
    workspace.handle_key(key(Key::Tab, Modifier::Ctrl));
    CHECK(workspace.layout().focused_tile() == "t3");
    workspace.handle_key(key(Key::Tab, Modifier::Ctrl | Modifier::Shift));
    workspace.handle_key(key(Key::Tab, Modifier::Ctrl | Modifier::Shift));
    CHECK(workspace.layout().focused_tile() == "t1");
    CHECK(workspace.cycle_focus(-2) == "t4");
    static_cast<void>(workspace.frame(target_of(1200, 500)));
    click(workspace, workspace.region_rect("tab:t4:close")->center());
    CHECK(closed == std::vector<std::string>{"t4"} && !workspace.tile("t4"));

    // Drag a tab along the strip to reorder it
    static_cast<void>(workspace.frame(target_of(1200, 500)));
    drag(workspace, workspace.region_rect("tab:t3")->center(), {workspace.region_rect("tab:t0")->x + 4.0, workspace.region_rect("tab:t0")->center().y});
    CHECK((workspace.layout().tiles() == std::vector<std::string>{"t3", "t0", "t1", "t2"}));
    // The header's tooltip tells how to arrange
    const Rect tab = *workspace.region_rect("tab:t1");
    CHECK(workspace.tooltip(tab.center().x, tab.center().y).find("Drag to arrange") != std::string::npos);
}

//=============================================================================================================

void test_drop_compass()
{
    SolidView view(Color{255, 255, 255});
    TileWorkspace workspace;
    workspace.set_view_size(1200.0, 700.0);
    std::vector<std::string> undocked;
    TileWorkspace::Callbacks callbacks;
    callbacks.undock_requested = [&](const std::string& id) {
        undocked.push_back(id);
    };
    workspace.set_callbacks(callbacks);
    workspace.add_tile(tile("a", view));
    workspace.add_tile(tile("b", view), "a", DockSide::Right);
    workspace.add_tile(tile("c", view), "a", DockSide::Center);
    // a and c are tabs at the left, b at the right
    const auto stacks = [&workspace]() {
        std::vector<std::vector<std::string>> all;
        for (const TileStackSlot& stack : workspace.arrangement().stacks) {
            all.push_back(stack.tiles);
        }
        return all;
    };
    CHECK((stacks() == std::vector<std::vector<std::string>>{{"a", "c"}, {"b"}}));
    // While a tab is dragged, the view under the pointer shows the compass; each of its targets places the tab
    const auto drop = [&workspace](const std::string& id, Point to, bool cancel = false) {
        const Point from = workspace.region_rect("tab:" + id)->center();
        workspace.handle_pointer(pointer(PointerEvent::Type::Press, from, MouseButtons::Left));
        workspace.handle_pointer(pointer(PointerEvent::Type::Move, {from.x + 20.0, from.y + 20.0}, MouseButtons::Left));
        workspace.handle_pointer(pointer(PointerEvent::Type::Move, to, MouseButtons::Left));
        // The overlay is drawn while dragging
        static_cast<void>(workspace.frame(target_of(1200, 700)));
        if (cancel) {
            CHECK(workspace.handle_key(key(Key::Escape)));
        }
        workspace.handle_pointer(pointer(PointerEvent::Type::Release, to));
    };
    const Point bCenter = workspace.content_rect("b")->center();
    // Escape cancels even a pending undock; releasing the mouse must not commit it or change focus.
    const std::string before = workspace.layout().to_json();
    drop("b", {-60.0, 300.0}, true);
    CHECK(undocked.empty() && workspace.layout().to_json() == before);
    // The compass's top target puts c above b
    drop("c", {bCenter.x, bCenter.y - 46.0});
    CHECK((stacks() == std::vector<std::vector<std::string>>{{"a"}, {"c"}, {"b"}}));
    CHECK(workspace.arrangement().stacks[1].rect.bottom() < workspace.arrangement().stacks[2].rect.y);
    // Its middle target makes c a tab of b
    drop("c", workspace.content_rect("b")->center());
    CHECK((stacks() == std::vector<std::vector<std::string>>{{"a"}, {"b", "c"}}));
    // Its left target puts c left of b's stack, between a and b
    const Point stackCenter = workspace.content_rect("c")->center();
    drop("c", {stackCenter.x - 46.0, stackCenter.y});
    CHECK((stacks() == std::vector<std::vector<std::string>>{{"a"}, {"c"}, {"b"}}));
    // Onto a's header: a tab of a
    drop("c", {workspace.region_rect("tab:a")->right() + 20.0, workspace.region_rect("tab:a")->center().y});
    CHECK((stacks() == std::vector<std::vector<std::string>>{{"a", "c"}, {"b"}}));
    // Out of the workspace: into a window of its own
    drop("b", {1200.0 + 60.0, 300.0});
    CHECK(undocked == std::vector<std::string>{"b"});
    // Without windows of their own, a tab dragged out stays
    workspace.set_undock_available(false);
    drop("b", {-60.0, 300.0});
    CHECK(undocked.size() == 1);
    // Onto itself alone, nothing changes
    drop("b", workspace.content_rect("b")->center());
    CHECK((stacks() == std::vector<std::vector<std::string>>{{"a", "c"}, {"b"}}));
}

//=============================================================================================================

void test_arrange_all()
{
    // Consolidate to tabs, tile in columns, rows and a grid, keeping hidden and detached tiles where they are
    TileLayout layout;
    for (const std::string id : {"a", "b", "c", "d", "e"}) {
        layout.add_tile(id, id == "a" ? std::string() : std::string("a"), id == "a" ? DockSide::Center : DockSide::Right);
    }
    layout.hide("e");
    layout.activate("c");
    CHECK(layout.gather_into("b"));
    TileArrangement arranged = layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0);
    CHECK(arranged.stacks.size() == 1 && arranged.stacks[0].tiles.size() == 4 && arranged.stacks[0].tiles[0] == "b");
    CHECK(layout.focused_tile() == "c" && arranged.stacks[0].tiles[static_cast<std::size_t>(arranged.stacks[0].active)] == "c");
    CHECK(!layout.gather_into("b") && layout.is_hidden("e"));
    CHECK(layout.tile_all(TileGrid::Columns));
    arranged = layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0);
    CHECK(arranged.stacks.size() == 4 && arranged.dividers.size() == 3);
    for (const TileStackSlot& stack : arranged.stacks) {
        CHECK(std::abs(stack.rect.width - (1000.0 - 3 * 8.0) / 4.0) <= 1.0 && stack.rect.height == 600.0);
    }
    CHECK(!layout.tile_all(TileGrid::Columns));
    CHECK(layout.tile_all(TileGrid::Rows));
    arranged = layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0);
    CHECK(arranged.stacks.size() == 4 && arranged.stacks[0].rect.width == 1000.0);
    // A grid of 4: 2 x 2; of 5: 3 + 2
    CHECK(layout.tile_all(TileGrid::Grid));
    arranged = layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0);
    CHECK(arranged.stacks.size() == 4 && std::abs(arranged.stacks[0].rect.width - 496.0) <= 1.0 && std::abs(arranged.stacks[0].rect.height - 296.0) <= 1.0);
    layout.show("e");
    CHECK(layout.tile_all(TileGrid::Grid));
    arranged = layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0);
    CHECK(arranged.stacks.size() == 5 && arranged.stacks[0].rect.y == arranged.stacks[2].rect.y && arranged.stacks[3].rect.y > arranged.stacks[0].rect.y);
    CHECK(std::abs(arranged.stacks[3].rect.width - 496.0) <= 1.0);
    CHECK(layout.stack_of("a") == std::vector<std::string>{"a"} && layout.stack_of("x").empty());
    // Through the JSON of a project
    CHECK(TileLayout::from_json(layout.to_json())->to_json() == layout.to_json());

    // In a window: Window › Arrange and the tile's menu, each undoable
    SolidView view(Color{255, 255, 255});
    TileWorkspace workspace;
    WorkbenchShell shell(workspace);
    WindowLayout window(shell);
    std::vector<std::string> labels;
    std::vector<std::function<void()>> undos;
    window.set_undo_hook([&](const std::string& label, std::function<void()> undo, std::function<void()>) {
        labels.push_back(label);
        undos.push_back(std::move(undo));
    });
    workspace.set_view_size(1200.0, 700.0);
    workspace.add_tile(tile("a", view));
    workspace.add_tile(tile("b", view), "a", DockSide::Right);
    workspace.add_tile(tile("c", view), "b", DockSide::Bottom);
    const std::string start = workspace.layout().to_json();
    window.set_base(workspace.layout());
    CHECK(window.handle_command("arrange.tabs"));
    CHECK(workspace.arrangement().stacks.size() == 1);
    CHECK(window.handle_command("arrange.grid"));
    CHECK(workspace.arrangement().stacks.size() == 3);
    CHECK(window.move("c", "a", DockSide::Center));
    CHECK(workspace.layout().stack_of("a") == (std::vector<std::string>{"a", "c"}));
    CHECK((labels == std::vector<std::string>{"Consolidate all to tabs", "Tile all in a grid", "Move Tile c"}));
    // Dragged by the person: undoable too
    static_cast<void>(workspace.frame(target_of(1200, 700)));
    // Onto the middle of the stack of a and c, whose shown tile is c
    drag(workspace, workspace.region_rect("tab:b")->center(), workspace.content_rect("c")->center());
    CHECK(labels.back() == "Arrange views" && workspace.arrangement().stacks.size() == 1);
    // Undone in turn, back to the start
    for (auto it = undos.rbegin(); it != undos.rend(); ++it) {
        (*it)();
    }
    CHECK(workspace.layout().to_json() == start);
    // Merge all views here and move to another stack from a tile's menu
    static_cast<void>(workspace.frame(target_of(1200, 700)));
    CHECK(workspace.use_control("menu:c:@join:a"));
    CHECK(workspace.layout().stack_of("a") == (std::vector<std::string>{"a", "c"}));
    CHECK(workspace.use_control("menu:b:@gather"));
    CHECK(workspace.arrangement().stacks.size() == 1 && workspace.layout().stack_of("a").front() == "b");
    CHECK(workspace.use_control("menu:c:@split_right"));
    CHECK(workspace.arrangement().stacks.size() == 2);
    // The tile's menu arranges every view as Window › Arrange does, with the same undo
    CHECK(workspace.use_control("menu:c:@arrange:rows"));
    CHECK(workspace.arrangement().stacks.size() == 3 && labels.back() == "Tile all in rows");
    CHECK(workspace.arrangement().stacks[0].rect.width == workspace.arrangement().stacks[1].rect.width);
    CHECK(workspace.use_control("menu:a:@gather") && labels.back() == "Consolidate all to tabs" && workspace.layout().stack_of("b").front() == "a");
    // Reset: the base arrangement again
    CHECK(workspace.use_control("menu:a:@arrange:reset") && workspace.arrangement().stacks.size() == 3 && workspace.layout().stack_of("a") == std::vector<std::string>{"a"});
    // Next and previous view
    const std::string focused = workspace.layout().focused_tile();
    CHECK(window.handle_command("arrange.next") && workspace.layout().focused_tile() != focused);
    CHECK(window.handle_command("arrange.previous") && workspace.layout().focused_tile() == focused);
    // Without a host no tile floats
    CHECK(window.float_all().empty() && window.dock_all().empty());
}

//=============================================================================================================

void test_workspace_menu_layout()
{
    SolidView raw(Color::white());
    SolidView spectrum(Color::white());
    SolidView events(Color::white());
    SolidView notes(Color::white());
    TileWorkspace workspace;
    workspace.set_view_size(1200.0, 700.0);
    workspace.add_tile(tile("raw", raw));
    workspace.add_tile(tile("spectrum", spectrum), "raw", DockSide::Right);
    workspace.add_tile(tile("notes", notes), "raw", DockSide::Center);
    CHECK(workspace.hide_tile("notes"));

    // Without a WindowLayout the menu moves a lone view below its neighbour, then gathers the views as tabs.
    CHECK(workspace.use_control("menu:raw:@split_down"));
    const auto upper = workspace.content_rect("spectrum");
    const auto lower = workspace.content_rect("raw");
    CHECK(upper && lower && upper->bottom() < lower->y);
    CHECK(workspace.use_control("menu:raw:@gather"));
    CHECK((workspace.layout().stack_of("raw") == std::vector<std::string>{"raw", "spectrum"}));
    workspace.add_tile(tile("events", events), "raw", DockSide::Center);
    CHECK(workspace.use_control("menu:events:@arrange:columns"));
    const auto columns = workspace.arrangement().stacks;
    CHECK(columns.size() == 3 && columns[0].rect.right() < columns[1].rect.x && columns[1].rect.right() < columns[2].rect.x);
    CHECK(workspace.use_control("menu:events:@arrange:rows"));
    const auto rows = workspace.arrangement().stacks;
    CHECK(rows.size() == 3 && rows[0].rect.bottom() < rows[1].rect.y && rows[1].rect.bottom() < rows[2].rect.y);
    CHECK(workspace.use_control("menu:events:@arrange:grid"));
    const auto grid = workspace.arrangement().stacks;
    CHECK(grid.size() == 3 && grid[0].rect.right() < grid[1].rect.x && grid[1].rect.bottom() < grid[2].rect.y);

    // Restoring the saved grid closes only the windows made by Float All, keeping hidden views hidden.
    const std::string saved = workspace.layout().to_json();
    std::vector<std::string> closed;
    TileWorkspace::Callbacks callbacks;
    callbacks.redock_requested = [&](const std::string& id) {
        closed.push_back(id);
    };
    workspace.set_callbacks(callbacks);
    CHECK(workspace.use_control("menu:events:@arrange:float_all"));
    CHECK(workspace.arrangement().stacks.empty() && workspace.is_hidden("notes"));
    CHECK(workspace.detached_view("raw") && workspace.detached_view("spectrum") && workspace.detached_view("events"));
    const auto restored = TileLayout::from_json(saved);
    CHECK(restored && workspace.set_layout(*restored));
    std::ranges::sort(closed);
    CHECK((closed == std::vector<std::string>{"events", "raw", "spectrum"}));
    CHECK(workspace.layout().to_json() == saved && workspace.is_hidden("notes"));
    CHECK(!workspace.detached_view("raw") && !workspace.detached_view("spectrum") && !workspace.detached_view("events"));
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
    // The wheel reaches the view in the window in its own coordinates, and not over the title bar
    WheelEvent wheel;
    wheel.x = 300.0;
    wheel.y = 300.0;
    wheel.angle_delta_y = 120.0;
    CHECK(view->handle_wheel(wheel) && b.wheels.size() == 1 && b.wheels.back().y < 300.0 && b.wheels.back().x <= 300.0);
    wheel.y = 2.0;
    CHECK(!view->handle_wheel(wheel) && b.wheels.size() == 1);
    // ... and over a docked tile the view of that tile
    WheelEvent overA;
    overA.x = 500.0;
    overA.y = 150.0;
    overA.angle_delta_y = -120.0;
    CHECK(workspace.handle_wheel(overA) && a.wheels.size() == 1 && a.wheels.back().angle_delta_y == -120.0);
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
    for (int i = 0; i <= static_cast<int>(Icon::Slice); ++i) {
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

void test_version_and_recording_controls()
{
    SolidView view(Color{255, 255, 255});
    TileWorkspace workspace;
    WorkbenchShell shell(workspace);
    CountingSurface surface;
    shell.attach(&surface);
    shell.set_view_size(1280.0, 800.0);
    build_shell(shell, workspace, view);
    std::vector<std::string> commands;
    WorkbenchShell::Callbacks callbacks;
    callbacks.command = [&](const std::string& command) {
        CHECK(shell.version_popover_open() == (command == "version.open"));
        commands.push_back(command);
    };
    shell.set_callbacks(callbacks);
    const auto activate = [&](const std::string& id) {
        static_cast<void>(shell.frame(target_of(1280, 800)));
        const auto region = shell.region_rect(id);
        CHECK(region.has_value());
        if (region) {
            click(shell, region->center());
        }
    };

    VersionCard card;
    card.version = "3.0.0";
    card.channel = "Stable";
    card.title = "MNE Scan 3.0.0";
    card.subtitle = "Stable channel";
    card.notice = "An update is available";
    card.rows = {InspectorRow{"Commit", "abc123", StatusSeverity::Neutral, true, -1.0}};
    card.notes = "Release notes";
    card.notes_actions = {{"notes.show", "What's new", false, true}};
    card.actions = {{"update.check", "Check for updates", true, false}};
    shell.set_version_card(card);
    activate("version.open");
    CHECK(shell.version_popover_open());
    activate("notes.show");
    CHECK((commands == std::vector<std::string>{"version.open", "notes.show"}));
    activate("version.open");
    activate("update.check");
    CHECK((commands == std::vector<std::string>{"version.open", "notes.show", "version.open", "update.check"}));
    commands.clear();
    activate("version.open");
    shell.handle_key(key(Key::Escape));
    CHECK(!shell.version_popover_open());
    activate("version.open");
    activate("version.close");
    CHECK(!shell.version_popover_open());
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(!shell.region_rect("notes.show") && !shell.region_rect("update.check"));
    CHECK((commands == std::vector<std::string>{"version.open", "version.open", "version.close"}));

    commands.clear();
    shell.set_recording(RecordingState::Armed);
    activate("record.toggle");
    CHECK(!shell.region_rect("record.stop"));
    const Rect area = shell.workspace_rect();
    shell.set_banners({ShellBanner{"agent", "Recording by agent", "run.fif", StatusSeverity::AlarmMedium, "Stop", true}});
    CHECK(shell.workspace_rect().y > area.y);
    activate("banner.action.agent");
    CHECK((commands == std::vector<std::string>{"record.toggle", "banner.action.agent"}));
    shell.set_banners({});
    CHECK(shell.workspace_rect().y == area.y);
    CHECK(!shell.region_rect("banner.action.agent"));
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
    // Both the full and compact palette controls advertise the platform shortcut.
#ifdef __APPLE__
    constexpr auto shortcut = "Cmd+K";
#else
    constexpr auto shortcut = "Ctrl+K";
#endif
    bool compactPalette = false;
    bool fullPalette = false;
    for (double width : {720.0, 800.0, 880.0, 960.0, 1040.0, 1280.0}) {
        shell.set_view_size(width, 800.0);
        if (const auto palette = shell.region_rect("palette.open")) {
            CHECK(shell.tooltip(palette->center().x, palette->center().y).contains(shortcut));
            const auto currentStep = shell.region_rect("step.devices");
            CHECK(currentStep && currentStep->right() <= palette->x);
            compactPalette |= palette->width < 100.0;
            fullPalette |= palette->width >= 100.0;
        }
    }
    CHECK(compactPalette && fullPalette);
    InspectorSection section;
    section.id = "device";
    section.title = "Device";
    section.rows = {InspectorRow{"Rate", "1000 Hz", StatusSeverity::Neutral, true, -1.0}};
    shell.set_inspector("Inspector", {section});

    // Clicks on the chrome are commands
    click(shell, shell.region_rect("record.stop")->center());
    click(shell, shell.region_rect("step.devices")->center());
    click(shell, shell.region_rect("rail.help")->center());
    click(shell, shell.region_rect("marker.add.1")->center());
    CHECK((commands == std::vector<std::string>{"record.stop", "step.devices", "rail.help", "marker.add.1"}));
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

    // The keyboard starts on Cancel. Tab skips the disabled confirmation until Space checks the acknowledgement.
    commands.clear();
    const auto keysBefore = view.keys.size();
    shell.show_dialog(dialog);
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.focused_control() == "dialog.cancel.stop");
    CHECK(shell.handle_key(character(U'K', Modifier::Ctrl)) && !shell.palette().is_open());
    CHECK(shell.handle_key(key(Key::Tab)) && shell.focused_control() == "dialog.acknowledge.stop");
    CHECK(shell.handle_key(character(U' ')));
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.handle_key(key(Key::Tab, Modifier::Shift)) && shell.focused_control() == "dialog.confirm.stop");
    CHECK(shell.handle_key(key(Key::Escape)) && !shell.dialog());
    CHECK((commands == std::vector<std::string>{"dialog.acknowledge.stop", "dialog.cancel.stop"}));
    // Reopening starts afresh, without the previous acknowledgement or focus on Confirm.
    shell.show_dialog(dialog);
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(!shell.region_rect("dialog.confirm.stop") && shell.focused_control() == "dialog.cancel.stop");
    CHECK(shell.handle_key(key(Key::Return)) && !shell.dialog());
    CHECK(commands.size() == 3 && commands.back() == "dialog.cancel.stop" && view.keys.size() == keysBefore);

    commands.clear();
    shell.show_dialog(dialog);
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.handle_key(key(Key::Tab)) && shell.focused_control() == "dialog.acknowledge.stop");
    CHECK(shell.handle_key(character(U' ')));
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.handle_key(key(Key::Tab, Modifier::Shift)) && shell.focused_control() == "dialog.confirm.stop");
    CHECK(shell.handle_key(key(Key::Return)) && !shell.dialog());
    CHECK((commands == std::vector<std::string>{"dialog.acknowledge.stop", "dialog.confirm.stop"}));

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
    CHECK(shell.handle_key(key(Key::Escape)) && !shell.alert_centre_open());

    // Eleven steps in a narrow window: the current one keeps its label, the others are their numbers, all of them targets
    std::vector<WorkflowStep> many;
    for (int i = 0; i < 11; ++i) {
        WorkflowStep step;
        step.id = "s" + std::to_string(i);
        step.label = "Step number " + std::to_string(i);
        step.state = i < 10 ? WorkflowStep::State::Done : WorkflowStep::State::Current;
        many.push_back(step);
    }
    shell.set_steps(many);
    shell.set_view_size(1100.0, 800.0);
    static_cast<void>(shell.frame(target_of(1100, 800)));
    for (const WorkflowStep& step : many) {
        CHECK(shell.region_rect("step." + step.id).has_value());
    }
    CHECK(shell.region_rect("step.s10") && shell.region_rect("step.s0") && shell.region_rect("step.s10")->width > shell.region_rect("step.s0")->width + 40.0);
    shell.attach(nullptr);
}

//=============================================================================================================

/** A view the tools work on: it records the tool it has, reads a value for the context bar and says why it does not take one tool. */
class FakeToolView : public ToolTarget
{
public:
    std::string tool;
    int given = 0;
    std::vector<mne::JSONObject> applied;

    std::string tool_unavailable(const std::string& id) const override
    {
        return id == "zoom" ? std::string("Zoom needs a recording: open one") : std::string();
    }
    void set_tool(const std::string& id, SettingsForm*) override
    {
        tool = id;
        ++given;
    }
    std::vector<ToolReadout> tool_readout() const override
    {
        std::vector<ToolReadout> readouts;
        if (tool == "measure") {
            readouts.emplace_back("\xCE\x94t", "120.0 ms", "Time between the cursors");
        }
        return readouts;
    }
    std::expected<mne::JSONValue, std::string> apply_tool(const std::string& id, const mne::JSONObject& params) override
    {
        applied.push_back(params);
        return mne::JSONValue(mne::JSONObject{{"tool", id}});
    }
};

std::vector<ToolDescription> trace_tools()
{
    return {ToolDescription{"navigate", "Navigate", Icon::Pointer, U'V', CursorShape::Default, {}, "Scroll and zoom"},
            ToolDescription{"zoom", "Zoom", Icon::ZoomIn, U'Z', CursorShape::Crosshair, {}, "Box zoom"},
            ToolDescription{"measure", "Measure", Icon::Ruler, U'M', CursorShape::Crosshair, "inspect", "Two cursors"},
            ToolDescription{"probe", "Probe", Icon::Crosshair, U'I', CursorShape::Crosshair, "inspect", "Values under the pointer"}};
}

void test_tool_registry()
{
    ToolRegistry tools;
    int heard = 0;
    const int handle = tools.subscribe([&heard]() { ++heard; });
    tools.set_tools(trace_tools());
    CHECK(tools.active() == "navigate" && heard == 1);
    // Tools of a slot share a button; the slot shows the one last used
    const std::vector<std::vector<const ToolDescription*>> slots = tools.tool_slots();
    CHECK(slots.size() == 3 && slots[2].size() == 2 && slots[2][1]->id == "probe");
    CHECK(tools.shown_in_slot("probe") == "measure");
    CHECK(tools.activate("probe") && tools.shown_in_slot("measure") == "probe" && !tools.activate("lasso"));
    // A key chooses its tool, lower or upper case; the options of a tool tell their listeners
    CHECK(tools.tool_for_key(U'z') == "zoom" && tools.tool_for_key(U'M') == "measure" && tools.tool_for_key(U'Q').empty());
    tools.options("measure")->add_bool("snap", "Snap to peaks", true);
    const int before = heard;
    tools.options("measure")->set_value("snap", false);
    CHECK(heard == before + 1);
    // The tools set again keep the options of those that stay
    tools.set_tools(trace_tools());
    CHECK(tools.options("measure")->field("snap") != nullptr && !tools.options("measure")->get<bool>("snap"));
    tools.unsubscribe(handle);
}

//=============================================================================================================

void test_tool_palette()
{
    SolidView view(Color{255, 255, 255});
    SolidView other(Color{200, 200, 200});
    TileWorkspace workspace;
    WorkbenchShell shell(workspace);
    shell.set_view_size(1280.0, 800.0);
    std::vector<std::string> commands;
    WorkbenchShell::Callbacks callbacks;
    callbacks.command = [&commands](const std::string& command) {
        commands.push_back(command);
    };
    shell.set_callbacks(callbacks);
    build_shell(shell, workspace, view);
    FakeToolView traces;
    WorkbenchTile raw = *workspace.tile("raw");
    raw.tools = &traces;
    workspace.update_tile(raw);
    WorkbenchTile plain = tile("plain", other);
    plain.title = "Notes";
    workspace.add_tile(plain, "raw", DockSide::Right);
    workspace.focus_tile("raw");

    // Without tools there is no context bar and the rail has its entries only
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(!shell.region_rect("context.tool").has_value() && shell.workspace_rect().y == 56.0);
    ToolRegistry& tools = shell.tools();
    tools.set_tools(trace_tools());
    SettingsForm& options = *tools.options("measure");
    options.add_bool("snap", "Snap", true);
    options.add_choice("snap_to", "Snap to", {SettingChoice{"peak", "Peak"}, SettingChoice{"zero", "Zero crossing"}}, "peak");
    options.add_int("cursors", "Cursors", 2, 1, 4);
    options.add_text("label", "Label", "BAD_");
    static_cast<void>(shell.frame(target_of(1280, 800)));
    // With tools: a context bar under the top bar, the tools at the top of the rail, every view with the active tool
    CHECK(shell.workspace_rect().y == 56.0 + WorkbenchShell::context_bar_height);
    CHECK(shell.region_rect("context.tool").has_value() && shell.region_rect("tool.navigate").has_value() && shell.region_rect("rail.help").has_value());
    // The rail holds the tools and at its foot Help; the panels are in the dock
    CHECK(shell.region_rect("tool.navigate")->bottom() < shell.region_rect("rail.help")->y && !shell.region_rect("rail.sources") && shell.region_rect("dock.tab.sources"));
    CHECK(traces.tool == "navigate" && !shell.region_rect("tool.probe").has_value() && shell.region_rect("toolflyout.measure").has_value());

    // A click on a tool, its key, a held press and the right button on its slot
    click(shell, shell.region_rect("tool.measure")->center());
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(tools.active() == "measure" && traces.tool == "measure" && commands.back() == "tool.measure");
    // The context bar shows the options and what the tool reads in the focused view
    CHECK(shell.region_rect("toolopt.measure/snap").has_value() && shell.region_rect("toolopt.measure/snap_to:opt:1").has_value());
    CHECK(shell.region_rect("context.readout.\xCE\x94t").has_value() && shell.region_rect("context.view").has_value());
    shell.handle_key(character(U'z'));
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(tools.active() == "zoom" && traces.tool == "zoom");
    // A tool that does not work in the focused view says why, in the context bar and its button
    CHECK(shell.tool_unavailable() == "Zoom needs a recording: open one" && shell.region_rect("context.reason").has_value());
    const Rect zoom = *shell.region_rect("tool.zoom");
    CHECK(shell.tooltip(zoom.center().x, zoom.center().y).find("Zoom needs a recording") != std::string::npos);
    const Rect slot = *shell.region_rect("tool.measure");
    shell.handle_pointer(pointer(PointerEvent::Type::Move, slot.center()));
    shell.handle_pointer(pointer(PointerEvent::Type::Press, slot.center(), MouseButtons::Left));
    shell.tick(0);
    shell.tick(600);
    static_cast<void>(shell.frame(target_of(1280, 800)));
    shell.handle_pointer(pointer(PointerEvent::Type::Release, slot.center()));
    // The flyout lists the slot's tools; the slot shows the one chosen
    shell.handle_key(key(Key::End));
    shell.handle_key(key(Key::Return));
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(tools.active() == "probe" && shell.region_rect("tool.probe").has_value() && !shell.region_rect("tool.measure").has_value());
    PointerEvent right = pointer(PointerEvent::Type::Press, shell.region_rect("tool.probe")->center(), MouseButtons::Right);
    right.button = MouseButton::Right;
    shell.handle_pointer(right);
    shell.handle_key(key(Key::Home));
    shell.handle_key(key(Key::Return));
    CHECK(tools.active() == "measure");
    // Another view without tools: the context bar says so
    workspace.focus_tile("plain");
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.tool_unavailable() == "Measure does not work in Notes");
    workspace.focus_tile("raw");
    static_cast<void>(shell.frame(target_of(1280, 800)));

    // The options as the person sets them
    shell.trigger("toolopt.measure/snap");
    shell.trigger("toolopt.measure/snap_to:opt:1");
    shell.trigger("toolopt.measure/cursors:inc");
    CHECK(!options.get<bool>("snap") && options.get<std::string>("snap_to") == "zero" && options.get<int>("cursors") == 3);
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, shell.region_rect("toolopt.measure/label:text")->center());
    for (const char32_t c : std::u32string(U"blink")) {
        shell.handle_key(character(c));
    }
    shell.handle_key(key(Key::Backspace));
    // Typing does not choose tools
    CHECK(tools.active() == "measure");
    shell.handle_key(key(Key::Return));
    CHECK(options.get<std::string>("label") == "BAD_blin");
    // Every change of an option reaches the views
    const int given = traces.given;
    options.set_value("cursors", 2);
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(traces.given == given + 1);

    // The current step again hides its panel at the left and shows it again
    SolidView panel(Color{240, 240, 240});
    shell.set_side_panel("Devices", &panel, false);
    commands.clear();
    shell.trigger("step.devices");
    CHECK(shell.side_collapsed() && commands == std::vector<std::string>{"arrange.side_panel"});
    shell.trigger("step.devices");
    CHECK(!shell.side_collapsed());
    shell.trigger("step.record");
    CHECK(commands.back() == "step.record");
    shell.set_side_panel({}, nullptr, false);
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

void test_inspector_tall_section()
{
    // A section taller than the space the inspector has left shows its top in the first frame, clipped to the
    // inspector; it used to be left out until a scroll made it fit
    const FontTextMetrics metrics(FontLibrary::shared());
    SolidView view(Color{250, 250, 250});
    const Color magenta{200, 30, 120, 255};
    SolidView tall(magenta);
    TileWorkspace workspace;
    WorkbenchShell shell(workspace);
    shell.set_text_metrics(&metrics);
    build_shell(shell, workspace, view);
    InspectorSection section;
    section.id = "tall";
    section.title = "Tall";
    section.client = &tall;
    section.client_height = 2000.0;
    shell.set_inspector("Inspector", {section}, true);
    shell.set_view_size(900.0, 560.0);
    // The group of the rail's panel above collapsed: the inspector has the dock's height
    CHECK(shell.arrange_dock([](PanelDock& dock) { return dock.set_collapsed(0, true); }));
    for (const double ratio : {1.0, 2.0}) {
        SoftwareRenderer renderer;
        renderer.set_fonts(FontLibrary::shared());
        const Image image = renderer.render(shell.frame(target_of(900, 560, ratio)), shell.resources());
        int inside = 0;
        int lowest = -1;
        for (int y = 0; y < image.height; ++y) {
            for (int x = 0; x < image.width; ++x) {
                if (image.pixel(x, y) == magenta) {
                    ++inside;
                    lowest = std::max(lowest, y);
                    CHECK(x >= static_cast<int>((900.0 - 330.0) * ratio));
                }
            }
        }
        CHECK(inside > static_cast<int>(200.0 * 200.0 * ratio * ratio));
        // Not over the status bar below the inspector
        CHECK(lowest >= 0 && lowest < image.height - static_cast<int>(20.0 * ratio));
    }
}

//=============================================================================================================

/** A view of one colour that leaves the wheel to what holds it, as a section of fixed layout does. */
class FixedView : public SolidView
{
public:
    using SolidView::SolidView;

    bool handle_wheel(const WheelEvent& /*event*/) override
    {
        return false;
    }
};

void test_inspector_scroll_range()
{
    // The inspector scrolls as far as its content goes and no further, also when its content becomes shorter: a short
    // section shown after a long one scrolled to its end starts at the top, without an empty gap above it
    const FontTextMetrics metrics(FontLibrary::shared());
    SolidView view(Color{250, 250, 250});
    FixedView tall(Color{200, 30, 120, 255});
    TileWorkspace workspace;
    WorkbenchShell shell(workspace);
    shell.set_text_metrics(&metrics);
    build_shell(shell, workspace, view);
    InspectorSection section;
    section.id = "tall";
    section.title = "Tall";
    section.client = &tall;
    section.client_height = 2000.0;
    shell.set_inspector("Inspector", {section}, true);
    shell.set_view_size(900.0, 560.0);
    static_cast<void>(shell.frame(target_of(900, 560, 1.0)));
    const std::optional<Rect> inspector = shell.child_rect("inspector");
    CHECK(inspector.has_value());
    if (!inspector) {
        return;
    }
    WheelEvent down;
    down.x = inspector->x + 20.0;
    down.y = inspector->y + 10.0;
    down.angle_delta_y = -120.0;
    for (int i = 0; i < 100; ++i) {
        shell.handle_wheel(down);
    }
    // At the end the section ends above the inspector's bottom by the section spacing (10) and fills it to its top
    const std::optional<Rect> end = shell.child_rect("section:tall");
    CHECK(end && std::abs(end->y - inspector->y) < 0.5 && std::abs(end->bottom() - (inspector->bottom() - 10.0)) < 0.5);
    section.id = "short";
    section.client_height = 100.0;
    shell.set_inspector("Inspector", {section}, true);
    static_cast<void>(shell.frame(target_of(900, 560, 1.0)));
    const std::optional<Rect> shortSection = shell.child_rect("section:short");
    CHECK(shortSection && std::abs(shortSection->height - 100.0) < 0.5 && shortSection->y < inspector->y + 60.0);
}

//=============================================================================================================

void test_inspector_form_fits_its_section()
{
    // A form in an inspector section takes the height of its content whatever height the application guessed: it
    // never scrolls inside the section (MNE Browse's projectors did), the wheel over it scrolls the inspector
    const FontTextMetrics metrics(FontLibrary::shared());
    SettingsForm form;
    for (int i = 0; i < 6; ++i) {
        form.add_bool(std::format("p{}", i), std::format("Projector {}", i), true, "Projectors");
    }
    FormView panel(form, Theme::light());
    SolidView view(Color{250, 250, 250});
    TileWorkspace workspace;
    WorkbenchShell shell(workspace);
    shell.set_text_metrics(&metrics);
    build_shell(shell, workspace, view);
    InspectorSection section;
    section.id = "projectors";
    section.title = "Projectors";
    section.client = &panel;
    section.client_height = 80.0;
    FixedView filler(Color{200, 30, 120, 255});
    InspectorSection tall;
    tall.id = "tall";
    tall.title = "Tall";
    tall.client = &filler;
    tall.client_height = 1500.0;
    shell.set_inspector("Inspector", {section, tall}, true);
    shell.set_view_size(900.0, 560.0);
    CHECK(shell.arrange_dock([](PanelDock& dock) { return dock.set_collapsed(0, true); }));
    static_cast<void>(shell.frame(target_of(900, 560, 1.0)));
    const std::optional<Rect> shown = shell.child_rect("section:projectors");
    CHECK(shown && shown->height > 80.0 && std::abs(shown->height - std::ceil(panel.content_height())) < 0.5);
    CHECK(shell.inspector_sections().front().client_height > 80.0);
    // The wheel over it: the form does not scroll, the inspector does
    WheelEvent down;
    down.x = shown ? shown->center().x : 0.0;
    down.y = shown ? shown->center().y : 0.0;
    down.angle_delta_y = -120.0;
    CHECK(shell.handle_wheel(down));
    const std::optional<Rect> after = shell.child_rect("section:projectors");
    CHECK(after && shown && after->y < shown->y + 0.5 && panel.scroll_offset() == 0.0);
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
        // Every condition is a tab, or listed by the chevron
        const bool chevron = workspace.region_rect("tile:e0:stack").has_value();
        for (int i = 1; i < 4; ++i) {
            CHECK(workspace.region_rect("tab:e" + std::to_string(i)).has_value() || chevron);
        }
        CHECK(workspace.tooltip(title->x + 14.0, title->center().y).starts_with("Evoked \xC2\xB7 Auditory left"));
        if (width >= 260.0) {
            CHECK(workspace.region_rect("badge:e0").has_value());
            CHECK(workspace.tooltip(workspace.region_rect("badge:e0")->center().x, workspace.region_rect("badge:e0")->center().y) == "11 averages");
        }
    }
    // A narrow stack keeps its view kinds and shows a chevron, which lists the conditions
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

void test_layout_hide_show()
{
    // a | b+c (tabs) over d
    TileLayout layout;
    layout.add_tile("a");
    layout.add_tile("b", "a", DockSide::Right);
    layout.add_tile("c", "b", DockSide::Center);
    layout.add_tile("d", "b", DockSide::Bottom);
    // A hidden tab returns onto its stack, a hidden stack beside its neighbour
    CHECK(layout.hide("c"));
    CHECK(!layout.contains("c") && layout.is_hidden("c") && layout.hidden().size() == 1);
    CHECK(layout.hidden().front().anchor == "b" && layout.hidden().front().side == DockSide::Center);
    CHECK(!layout.hide("c") && !layout.hide("zz"));
    CHECK(layout.hide("b"));
    CHECK(layout.tiles() == (std::vector<std::string>{"a", "d"}));
    // c returns to where b, its anchor, returns: beside d
    CHECK(layout.show("c"));
    CHECK(layout.contains("c") && layout.tiles().size() == 3);
    CHECK(layout.show("b") && layout.contains("b") && layout.hidden().empty());
    CHECK(!layout.show("b") && !layout.show("zz"));
    CHECK(layout.tiles().size() == 4 && layout.arrange(Rect{0.0, 0.0, 1000.0, 600.0}, 8.0).stacks.size() == 4);

    // The hidden tiles are part of the JSON; layouts without them are read as before
    CHECK(layout.hide("d"));
    const std::string json = layout.to_json();
    std::optional<TileLayout> read = TileLayout::from_json(json);
    CHECK(read && read->to_json() == json && read->is_hidden("d") && !read->contains("d"));
    CHECK(read && read->show("d") && read->contains("d"));
    const std::optional<TileLayout> old = TileLayout::from_json(R"({"version": 1, "focus": "a", "maximised": "", "root": {"tabs": ["a"], "active": 0}, "detached": []})");
    CHECK(old && old->hidden().empty());
    // A tile both shown and hidden is rejected
    CHECK(!TileLayout::from_json(R"({"version": 1, "root": {"tabs": ["a"], "active": 0}, "hidden": [{"tile": "a", "anchor": "", "side": "right"}]})"));
    // A removed tile is forgotten, hidden or not
    CHECK(layout.remove_tile("d") && !layout.is_hidden("d"));
}

//=============================================================================================================

void test_workspace_hide()
{
    SolidView a(Color{200, 0, 0});
    SolidView b(Color{0, 200, 0});
    TileWorkspace workspace;
    workspace.set_view_size(1000.0, 600.0);
    workspace.add_tile(tile("a", a));
    workspace.add_tile(tile("b", b), "a", DockSide::Right);
    int arranged = 0;
    TileWorkspace::Callbacks callbacks;
    callbacks.arranged = [&arranged]() {
        ++arranged;
    };
    workspace.set_callbacks(callbacks);

    // The hide button next to maximise hides the tile; it stays in the workspace
    CHECK(workspace.region_rect("tile:b:hide").has_value() && workspace.region_rect("tile:b:maximise").has_value());
    CHECK(workspace.region_rect("tile:b:hide")->right() < workspace.region_rect("tile:b:maximise")->x);
    click(workspace, workspace.region_rect("tile:b:hide")->center());
    CHECK(workspace.is_hidden("b") && workspace.tile("b") != nullptr && arranged == 1);
    CHECK(workspace.tile_ids() == (std::vector<std::string>{"a", "b"}));
    CHECK(!workspace.content_rect("b").has_value() && workspace.content_rect("a")->width > 900.0);
    // Shown again where it was; what the program does is no arrangement of the person
    CHECK(workspace.show_tile("b") && !workspace.is_hidden("b") && workspace.content_rect("b").has_value());
    CHECK(workspace.hide_tile("b") && workspace.show_tile("b") && arranged == 1);
    CHECK(!workspace.show_tile("b") && !workspace.hide_tile("zz"));

    // With a hide_requested callback the owner hides it, e.g. undoably; the overflow menu offers Hide first
    std::vector<std::string> requested;
    callbacks.hide_requested = [&requested](const std::string& id) {
        requested.push_back(id);
    };
    workspace.set_callbacks(callbacks);
    click(workspace, workspace.region_rect("tile:a:hide")->center());
    click(workspace, workspace.region_rect("tile:a:menu")->center());
    workspace.handle_key(key(Key::Home));
    workspace.handle_key(key(Key::Return));
    CHECK((requested == std::vector<std::string>{"a", "a"}) && !workspace.is_hidden("a"));

    // A narrow header gives up the hide button before maximise
    workspace.set_view_size(250.0, 600.0);
    CHECK(!workspace.region_rect("tile:a:hide").has_value() || workspace.region_rect("tile:a:maximise").has_value());
}

//=============================================================================================================

void test_shell_window_management()
{
    SolidView view(Color{255, 255, 255});
    SolidView panel(Color{240, 240, 240});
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
    workspace.add_tile(tile("raw", view));
    workspace.add_tile(tile("spectrum", view), "raw", DockSide::Right);
    shell.set_rail({RailEntry{"files", Icon::Folder, "Files", 0, false}, RailEntry{"notes", Icon::Notes, "Notes", 0, false}}, "files");
    shell.set_side_panel("Files", &panel, false);
    InspectorSection section;
    section.id = "pick";
    section.title = "Pick";
    section.rows = {InspectorRow{"Vertex", "lh 70819", StatusSeverity::Neutral, true, -1.0}};

    // Escape dismisses one layer at a time: the layout popover, keyboard focus in the tile header, then maximisation.
    CHECK(workspace.use_control("menu:raw:@maximise"));
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, shell.workspace_rect().center());
    CHECK(shell.handle_key(key(Key::Tab)));
    click(shell, shell.region_rect("arrange.open")->center());
    CHECK(shell.layout_popover_open());
    CHECK(shell.handle_key(key(Key::Escape)) && !shell.layout_popover_open() && workspace.layout().maximised() == "raw");
    CHECK(shell.handle_key(key(Key::Escape)) && workspace.layout().maximised() == "raw");
    CHECK(shell.handle_key(key(Key::Escape)) && workspace.content_rect("spectrum"));

    // The layout button opens a popover with every tile and both side panels
    click(shell, shell.region_rect("arrange.open")->center());
    CHECK(shell.layout_popover_open() && commands.back() == "arrange.open");
    static_cast<void>(shell.frame(target_of(1280, 800)));
    for (const char* id : {"arrange.tile.raw", "arrange.tile.spectrum", "arrange.side_panel", "arrange.inspector", "arrange.inspector_mode.automatic",
                           "arrange.inspector_mode.always", "arrange.inspector_mode.hidden", "arrange.reset", "arrange.close"}) {
        CHECK(shell.region_rect(id).has_value());
    }
    // Its eye hides a tile and shows it again; the shell reports what it did
    click(shell, shell.region_rect("arrange.tile.spectrum")->center());
    CHECK(workspace.is_hidden("spectrum") && commands.back() == "arrange.tile.spectrum");
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, shell.region_rect("arrange.tile.spectrum")->center());
    CHECK(!workspace.is_hidden("spectrum"));
    // Reset is left to the owner of the step layouts
    click(shell, shell.region_rect("arrange.reset")->center());
    CHECK(commands.back() == "arrange.reset");

    // The inspector: Automatic opens it when asked, Always with sections, Hidden never
    shell.set_inspector("Pick", {section}, false);
    CHECK(shell.inspector_mode() == InspectorMode::Automatic && !shell.inspector_shown());
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, shell.region_rect("arrange.inspector_mode.always")->center());
    CHECK(shell.inspector_mode() == InspectorMode::Always && shell.inspector_shown());
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, shell.region_rect("arrange.inspector_mode.hidden")->center());
    shell.set_inspector("Pick", {section}, true);
    CHECK(shell.inspector_mode() == InspectorMode::Hidden && !shell.inspector_shown());
    // The eye shows a hidden inspector at once, which then opens when asked
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, shell.region_rect("arrange.inspector")->center());
    CHECK(shell.inspector_mode() == InspectorMode::Automatic && shell.inspector_shown() && !shell.inspector_closed());
    // The close button of its tab closes it: it stays closed when something new is picked and in every mode, until
    // reopened
    shell.set_layout_popover_open(false);
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.region_rect("dock.close.inspector").has_value());
    click(shell, shell.region_rect("dock.close.inspector").value_or(Rect{}).center());
    CHECK(!shell.inspector_shown() && shell.inspector_closed() && commands.back() == "dock.close.inspector");
    shell.set_inspector("Pick", {section}, true);
    CHECK(!shell.inspector_shown() && !shell.inspector_has_unseen_content());
    InspectorSection vertex = section;
    vertex.id = "vertex";
    vertex.title = "Vertex";
    shell.set_inspector("Vertex 12", {vertex}, true);
    CHECK(!shell.inspector_shown() && shell.inspector_has_unseen_content() && shell.inspector_title() == "Vertex 12");
    shell.set_inspector_mode(InspectorMode::Always);
    CHECK(!shell.inspector_shown() && shell.inspector_closed());
    shell.set_inspector_mode(InspectorMode::Automatic);
    // The close button closed the popover; the Inspector row of the popover tells that it is closed
    CHECK(!shell.layout_popover_open());
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, shell.region_rect("arrange.open")->center());
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.region_rect("arrange.inspector").has_value());
    // The top bar has one toggle, the dock's; the inspector's command opens it with the new content and the dot
    // goes. The popover stays open and follows
    CHECK(shell.region_rect("panel.dock").has_value() && !shell.region_rect("panel.side_panel") && !shell.region_rect("panel.inspector"));
    commands.clear();
    shell.trigger("panel.inspector");
    CHECK(shell.inspector_shown() && !shell.inspector_closed() && !shell.inspector_has_unseen_content());
    CHECK(commands == std::vector<std::string>{"arrange.inspector"} && shell.layout_popover_open());
    shell.trigger("panel.inspector");
    CHECK(!shell.inspector_shown() && shell.inspector_closed() && commands.back() == "arrange.inspector");
    // and its shortcut (Ctrl+Alt+I, Cmd+Option+I on macOS), also while a view has the keys
    shell.handle_key(character(U'I', Modifier::Ctrl | Modifier::Alt));
    CHECK(shell.inspector_shown() && !shell.inspector_closed());
    shell.handle_key(character(U'I', Modifier::Meta | Modifier::Alt));
    CHECK(!shell.inspector_shown() && shell.inspector_closed());
    // Picking a mode in the popover decides anew
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, shell.region_rect("arrange.inspector_mode.always")->center());
    CHECK(shell.inspector_mode() == InspectorMode::Always && shell.inspector_shown() && !shell.inspector_closed());
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, shell.region_rect("arrange.inspector_mode.automatic")->center());
    shell.set_inspector("Pick", {section}, true);
    CHECK(shell.inspector_shown() && shell.inspector_title() == "Pick");
    // set_inspector_shown() is what ui.inspector.toggle runs; from Hidden it shows it in Automatic
    shell.set_inspector_mode(InspectorMode::Hidden);
    shell.set_inspector_shown(true);
    CHECK(shell.inspector_mode() == InspectorMode::Automatic && shell.inspector_shown());
    CHECK(inspector_mode_from_name("always") == InspectorMode::Always && !inspector_mode_from_name("sometimes"));
    CHECK(inspector_mode_name(InspectorMode::Hidden) == "hidden");

    // A click elsewhere closes the popover
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, Point{640.0, 500.0});
    CHECK(!shell.layout_popover_open());

    // The rail holds the tools: the panels of its entries are tabs of the dock, with the step's panel
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(!shell.region_rect("rail.files") && !shell.region_rect("rail.notes"));
    CHECK(shell.region_rect("dock.tab.files") && shell.region_rect("dock.tab.notes") && shell.region_rect("dock.tab.step"));
    CHECK(shell.panel_shown("step") && !shell.panel_shown("files") && shell.dock().group_of("files") == shell.dock().group_of("step"));
    // A tab shows its panel; the application is asked for its content at the next tick
    commands.clear();
    click(shell, shell.region_rect("dock.tab.notes").value_or(Rect{}).center());
    CHECK(shell.panel_shown("notes") && !shell.panel_shown("files") && commands == std::vector<std::string>{"dock.shown"});
    shell.tick(0);
    CHECK(commands.back() == "rail.notes");
    // Too many tabs for the width: the ones behind show their icons alone, with their names in the tooltips
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.region_rect("dock.tab.step").value_or(Rect{}).width < 40.0 && !shell.region_rect("dock.close.step"));
    // The step's tab closes its panel, which its step or its toggle brings back
    click(shell, shell.region_rect("dock.tab.step").value_or(Rect{}).center());
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.region_rect("dock.tab.step").value_or(Rect{}).width > 60.0);
    commands.clear();
    click(shell, shell.region_rect("dock.close.step").value_or(Rect{}).center());
    CHECK(shell.side_collapsed() && !shell.side_panel_shown() && shell.has_side_panel() && !shell.region_rect("dock.tab.step"));
    CHECK((commands == std::vector<std::string>{"arrange.side_panel", "dock.close.step"}));
    // The panels of the rail stay: their tabs have no close button
    CHECK(!shell.region_rect("dock.close.files"));
    // The toggle of the step's panel collapses and opens it, as its shortcut does (Ctrl+Alt+S, Cmd+Option+S on macOS)
    commands.clear();
    shell.trigger("panel.side_panel");
    CHECK(!shell.side_collapsed() && shell.side_panel_shown() && shell.panel_shown("step"));
    CHECK(commands == std::vector<std::string>{"arrange.side_panel"});
    shell.handle_key(character(U'S', Modifier::Ctrl | Modifier::Alt));
    CHECK(shell.side_collapsed());
    shell.handle_key(character(U'S', Modifier::Ctrl | Modifier::Alt));
    CHECK(!shell.side_collapsed() && commands.back() == "arrange.side_panel");
    // Ctrl+S without Alt is not the toggle
    shell.handle_key(character(U'S', Modifier::Ctrl));
    CHECK(!shell.side_collapsed());
    // The panels the application shows while it is collapsed wait collapsed
    shell.set_side_collapsed(true);
    shell.set_side_panel("Notes", &panel, false);
    CHECK(shell.has_side_panel() && !shell.side_panel_shown());
    // Without a side panel its toggle does nothing
    shell.set_side_panel({}, nullptr, false);
    commands.clear();
    shell.trigger("panel.side_panel");
    CHECK(commands.empty() && !shell.has_side_panel());
    shell.attach(nullptr);
}

//=============================================================================================================

void test_panel_dock()
{
    // The model: tabs of groups, moved, shown, collapsed and resized as plain data
    PanelDock dock;
    dock.set_default({DockGroup{{"step"}}, DockGroup{{"inspector"}}});
    CHECK(dock.groups().size() == 2 && dock.group_of("step") == 0 && dock.group_of("inspector") == 1 && dock.group_of("files") < 0);
    CHECK(dock.add("files", 0) && !dock.add("files", 1) && dock.groups()[0].panels == std::vector<std::string>({"step", "files"}));
    CHECK(dock.show("files") && dock.groups()[0].active == "files" && !dock.show("files"));
    // Behind another tab, into another group, into a group of its own; an emptied group goes
    CHECK(dock.move("files", 1, 0) && dock.groups()[1].panels == std::vector<std::string>({"files", "inspector"}));
    CHECK(dock.move("files", 2, -1, true) && dock.groups().size() == 3 && dock.group_of("files") == 2);
    CHECK(dock.move("step", 1) && dock.groups().size() == 2 && dock.group_of("inspector") == 0 && dock.group_of("files") == 1);
    CHECK(dock.set_collapsed(0, true) && dock.groups()[0].collapsed && dock.show("inspector") && !dock.groups()[0].collapsed);
    CHECK(dock.set_width(5000.0) && dock.width() == PanelDock::maximum_width && dock.set_width(10.0) && dock.width() == PanelDock::minimum_width);
    CHECK(dock.set_strip(true) && dock.strip() && dock.show("step") && !dock.strip());
    // It lays the groups out: shown panels only, an empty group takes no room, a collapsed one its header
    const Rect rect{0.0, 0.0, 300.0, 600.0};
    std::vector<DockGroupSlot> slots = dock.arrange(rect, [](const std::string& panel) { return panel != "files"; });
    CHECK(slots.size() == 1 && slots[0].panels == std::vector<std::string>({"inspector", "step"}) && slots[0].active == "step");
    CHECK(slots.size() == 1 && std::abs(slots[0].content.height + PanelDock::header_height - 600.0) < 1.0);
    slots = dock.arrange(rect, [](const std::string&) { return true; });
    CHECK(slots.size() == 2 && std::abs(slots[0].content.height + slots[1].content.height + 2.0 * PanelDock::header_height - 600.0) < 1.0);
    CHECK(dock.set_weight(0, 3.0));
    slots = dock.arrange(rect, [](const std::string&) { return true; });
    CHECK(slots.size() == 2 && slots[0].content.height > 2.0 * slots[1].content.height);
    CHECK(dock.set_collapsed(1, true));
    slots = dock.arrange(rect, [](const std::string&) { return true; });
    CHECK(slots[1].collapsed && slots[1].content.height < 1.0 && std::abs(slots[0].content.bottom() + PanelDock::header_height - 600.0) < 1.0);
    // As JSON and back; a panel of the default it does not name stays where the default has it
    const mne::JSONObject json = dock.to_json();
    PanelDock again;
    again.set_default({DockGroup{{"step"}}, DockGroup{{"inspector"}}});
    CHECK(again.from_json(json) && again.groups() == dock.groups() && again.width() == dock.width());
    PanelDock partial;
    partial.set_default({DockGroup{{"step"}}, DockGroup{{"inspector"}}});
    CHECK(partial.from_json(mne::JSONDocument::from_json(R"({"groups":[{"panels":["inspector"]}]})").object()));
    CHECK(partial.group_of("inspector") == 0 && partial.group_of("step") >= 0);
    CHECK(!partial.from_json(mne::JSONObject{{"groups", 3}}));
    dock.reset();
    CHECK(dock.groups().size() == 2 && dock.group_of("step") == 0 && dock.group_of("inspector") == 1 && dock.width() == PanelDock::default_width && !dock.strip());
}

//=============================================================================================================

void test_shell_dock()
{
    // The shell's dock: tabs dragged between groups, a group collapsed, the dock resized and collapsed to its icons
    SolidView view(Color{255, 255, 255});
    SolidView panel(Color{240, 240, 240});
    SolidView notes(Color{230, 230, 230});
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
    workspace.add_tile(tile("raw", view));
    shell.set_rail({RailEntry{"notes", Icon::Notes, "Notes", 0, false}, RailEntry{"help", Icon::Help, "Help", 0, true}});
    shell.set_side_panel("Filter", &panel, false);
    InspectorSection device;
    device.id = "device";
    device.title = "Device";
    shell.set_inspector("Pick", {device}, true);
    shell.set_panel("notes", "Notes", &notes);
    static_cast<void>(shell.frame(target_of(1280, 800)));
    // Default: the step's group above the inspector's, both open; the dock at the right of the workspace
    CHECK(shell.panel_shown("step") && shell.panel_shown("inspector") && !shell.panel_shown("notes"));
    const std::optional<Rect> side = shell.child_rect("side");
    CHECK(side && side->right() > 1279.0 && std::abs(side->width - (PanelDock::default_width - 1.0)) < 1.0);
    CHECK(shell.workspace_rect().right() <= 1280.0 - PanelDock::default_width + 0.5);
    CHECK(shell.child_rect("panel:notes") == std::nullopt || shell.child_rect("panel:notes")->height < 1.0);

    // Notes dragged onto the inspector's content joins its group and shows there; the move can be undone
    commands.clear();
    const Rect inspectorContent = shell.child_rect("inspector").value_or(Rect{});
    drag(shell, shell.region_rect("dock.tab.notes").value_or(Rect{}).center(), inspectorContent.center());
    CHECK(shell.dock().group_of("notes") == shell.dock().group_of("inspector"));
    CHECK(std::ranges::find(commands, "dock.arranged") != commands.end());
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.panel_shown("notes") && shell.panel_shown("step") && !shell.panel_shown("inspector"));
    // Dragged to the top edge of the step's content: a group of its own between
    const Rect stepContent = shell.child_rect("side").value_or(Rect{});
    drag(shell, shell.region_rect("dock.tab.notes").value_or(Rect{}).center(), Point{stepContent.center().x, stepContent.bottom() - 8.0});
    CHECK(shell.dock().groups().size() == 3 && shell.dock().group_of("notes") == 1);
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.panel_shown("notes") && shell.panel_shown("step") && shell.panel_shown("inspector"));
    // A group collapses to its header and opens again
    click(shell, shell.region_rect("dock.group.1").value_or(Rect{}).center());
    CHECK(shell.dock().groups()[1].collapsed && !shell.panel_shown("notes"));
    static_cast<void>(shell.frame(target_of(1280, 800)));
    click(shell, shell.region_rect("dock.group.1").value_or(Rect{}).center());
    CHECK(!shell.dock().groups()[1].collapsed);
    // The edge between two groups shares their height
    static_cast<void>(shell.frame(target_of(1280, 800)));
    const double before = shell.child_rect("side").value_or(Rect{}).height;
    const Rect split = shell.region_rect("dock.split.0").value_or(Rect{});
    drag(shell, split.center(), Point{split.center().x, split.center().y + 60.0});
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(std::abs(shell.child_rect("side").value_or(Rect{}).height - (before + 60.0)) < 2.0);
    // The left edge widens the dock, and the workspace gives way
    const Rect edge = shell.region_rect("dock.edge").value_or(Rect{});
    drag(shell, edge.center(), Point{edge.center().x - 80.0, edge.center().y});
    CHECK(std::abs(shell.dock().width() - (PanelDock::default_width + 80.0)) < 1.0);
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.workspace_rect().right() <= 1280.0 - PanelDock::default_width - 79.5);
    // Collapsed to its icons with the top bar's toggle; an icon opens the dock with its panel
    commands.clear();
    click(shell, shell.region_rect("panel.dock").value_or(Rect{}).center());
    CHECK(shell.dock().strip() && !shell.panel_shown("step") && commands == std::vector<std::string>{"dock.arranged"});
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.region_rect("dock.strip.notes") && shell.region_rect("dock.strip.inspector") && shell.workspace_rect().right() >= 1280.0 - PanelDock::strip_width - 0.5);
    click(shell, shell.region_rect("dock.strip.inspector").value_or(Rect{}).center());
    CHECK(!shell.dock().strip() && shell.panel_shown("inspector"));
    // and with its shortcut
    shell.handle_key(character(U'P', Modifier::Ctrl | Modifier::Alt));
    CHECK(shell.dock().strip());
    shell.handle_key(character(U'P', Modifier::Ctrl | Modifier::Alt));
    CHECK(!shell.dock().strip());
    // A panel of the application has a close button; it goes from the dock
    static_cast<void>(shell.frame(target_of(1280, 800)));
    shell.set_panel("command", "Run", &notes);
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.panel_shown("command") && shell.region_rect("dock.close.command").has_value());
    click(shell, shell.region_rect("dock.close.command").value_or(Rect{}).center());
    CHECK(shell.dock().group_of("command") < 0 && commands.back() == "dock.close.command");
    // Reset: as at first
    shell.trigger("dock.reset");
    CHECK(shell.dock().groups().size() == 2 && shell.dock().group_of("step") == 0 && shell.dock().group_of("inspector") == 1 && shell.dock().width() == PanelDock::default_width);
    // The dock goes with its last panel
    shell.set_side_panel({}, nullptr, false);
    shell.set_inspector_shown(false);
    shell.set_rail({});
    shell.clear_panels();
    static_cast<void>(shell.frame(target_of(1280, 800)));
    CHECK(shell.workspace_rect().right() > 1279.0);
    shell.attach(nullptr);
}

//=============================================================================================================

void test_window_layout()
{
    const mne::TemporaryDirectory dir("test_viz_workbench");
    const std::filesystem::path file = dir.path() / "app" / "layout.json";
    SolidView view(Color{255, 255, 255});
    SolidView panel(Color{240, 240, 240});
    const auto steps = []() {
        StepLayout one;
        one.step = "one";
        one.tiles = {"a", "b"};
        one.active = "b";
        StepLayout two;
        two.step = "two";
        two.tiles = {"c"};
        StepLayout three;
        three.step = "three";
        three.maximised = "a";
        // A step with an arrangement of its own: c left of a, a narrower
        StepLayout four;
        four.step = "four";
        four.tiles = {"a", "c"};
        four.arrangement = R"({"version": 1, "root": {"split": "horizontal", "weights": [0.7, 0.3], "children": [{"tabs": ["c"]}, {"tabs": ["a"]}]}})";
        return std::vector<StepLayout>{one, two, three, four};
    };
    const auto build = [&view](TileWorkspace& workspace) {
        workspace.set_view_size(1200.0, 700.0);
        workspace.add_tile(tile("a", view));
        workspace.add_tile(tile("b", view), "a", DockSide::Right);
        workspace.add_tile(tile("c", view), "b", DockSide::Bottom);
    };
    {
        TileWorkspace workspace;
        WorkbenchShell shell(workspace);
        WindowLayout layout(shell, file);
        std::vector<std::string> labels;
        std::vector<std::function<void()>> undos;
        std::vector<std::function<void()>> redos;
        layout.set_undo_hook([&](const std::string& label, std::function<void()> undo, std::function<void()> redo) {
            labels.push_back(label);
            undos.push_back(std::move(undo));
            redos.push_back(std::move(redo));
        });
        build(workspace);
        layout.set_base(workspace.layout());
        layout.set_steps(steps());

        // Each step shows its tiles; one it does not declare shows every tile
        layout.enter("one");
        CHECK(workspace.layout().tiles() == (std::vector<std::string>{"a", "b"}) && workspace.is_hidden("c"));
        CHECK(workspace.layout().focused_tile() == "b");
        layout.enter("two");
        CHECK(workspace.layout().tiles() == std::vector<std::string>{"c"} && workspace.is_hidden("a") && workspace.is_hidden("b"));
        layout.enter("three");
        CHECK(workspace.layout().tiles().size() == 3 && workspace.layout().maximised() == "a");
        layout.enter("four");
        CHECK(workspace.layout().tiles() == (std::vector<std::string>{"c", "a"}) && workspace.is_hidden("b"));
        CHECK(std::abs(workspace.layout().weights({}).front() - 0.7) < 1e-9);
        layout.enter("nothing declared");
        CHECK(workspace.layout().tiles().size() == 3 && workspace.layout().maximised().empty());
        CHECK(labels.empty());

        // The person hides b in step one (the hide button of its header): it stays hidden after another step and back
        layout.enter("one");
        click(workspace, workspace.region_rect("tile:b:hide")->center());
        CHECK(workspace.is_hidden("b") && labels.back() == "Hide Tile b");
        CHECK(layout.to_json()["changed"].to_bool());
        layout.enter("two");
        CHECK(!workspace.is_hidden("c") && workspace.is_hidden("b"));
        CHECK(!layout.to_json()["changed"].to_bool());
        layout.enter("one");
        CHECK(workspace.is_hidden("b") && !workspace.is_hidden("a"));
        // Undo shows it again, redo hides it
        undos.back()();
        CHECK(!workspace.is_hidden("b"));
        redos.back()();
        CHECK(workspace.is_hidden("b"));
        // show() brings c into step one, hide() takes it out again
        CHECK(layout.show("c") && !workspace.is_hidden("c") && workspace.layout().focused_tile() == "c");
        CHECK(layout.hide("c") && !layout.hide("c") && !layout.show("zz"));
        CHECK(labels.back() == "Hide Tile c");

        // View › Tiles lists the step's tiles, checked while shown, so a hidden one comes back with one click
        {
            std::vector<MenuItemDescription> menus(1);
            menus.front().label = "View";
            const std::size_t before = layout.tile_menu_state();
            layout.add_tile_menu(menus);
            CHECK(!menus.front().children.empty() && menus.front().children.front().label == "Tiles");
            const std::vector<MenuItemDescription> tiles = menus.front().children.empty() ? std::vector<MenuItemDescription>() : menus.front().children.front().children;
            CHECK(tiles.size() == 2 && tiles[0].id == "arrange.tile.a" && tiles[1].id == "arrange.tile.b" && tiles[1].label == "Tile b");
            CHECK(tiles.size() == 2 && tiles[0].checkable && tiles[0].checked && !tiles[1].checked);
            shell.trigger("arrange.tile.b");
            CHECK(layout.handle_command("arrange.tile.b") && !workspace.is_hidden("b") && labels.back() == "Show Tile b");
            CHECK(layout.tile_menu_state() != before);
            shell.trigger("arrange.tile.b");
            CHECK(layout.handle_command("arrange.tile.b") && workspace.is_hidden("b"));
        }

        // The step's panel is kept collapsed per step
        shell.set_side_panel("Step one", &panel, false);
        CHECK(layout.set_side_panel_shown(false) && shell.side_collapsed());
        layout.enter("two");
        CHECK(!shell.side_collapsed());
        layout.enter("one");
        CHECK(shell.side_collapsed());
        // as its toggle and the close button of its tab collapse and open it
        shell.trigger("panel.side_panel");
        CHECK(!shell.side_collapsed());
        CHECK(layout.handle_command("arrange.side_panel"));
        shell.trigger("dock.close.step");
        layout.handle_command("arrange.side_panel");
        CHECK(shell.side_collapsed() && labels.back() == "Collapse the step panel");

        // The inspector mode is kept for every step
        layout.set_inspector_mode(InspectorMode::Always);
        CHECK(shell.inspector_mode() == InspectorMode::Always && labels.back() == "Inspector always");
        shell.trigger("arrange.inspector_mode.hidden");
        CHECK(layout.handle_command("arrange.inspector_mode.hidden") && labels.back() == "Inspector hidden");
        undos.back()();
        CHECK(shell.inspector_mode() == InspectorMode::Always);

        // A closed inspector stays closed in every step and the next time the application starts; undoable
        layout.set_inspector_shown(false);
        CHECK(shell.inspector_closed() && labels.back() == "Close the inspector");
        undos.back()();
        CHECK(!shell.inspector_closed());
        redos.back()();
        CHECK(shell.inspector_closed() && shell.inspector_mode() == InspectorMode::Always);
        // as its toggle and its close button do
        shell.trigger("panel.inspector");
        CHECK(layout.handle_command("arrange.inspector") && !shell.inspector_closed() && labels.back() == "Open the inspector");
        shell.trigger("inspector.close");
        CHECK(!layout.handle_command("inspector.close") && shell.inspector_closed() && labels.back() == "Close the inspector");
        layout.enter("two");
        CHECK(shell.inspector_closed());
        layout.enter("one");

        // The dock: a move of a panel is undone and redone, and remembered in every step
        shell.set_panel("notes", "Notes", &panel);
        CHECK(layout.handle_command("dock.shown"));
        CHECK(shell.arrange_dock([](PanelDock& dock) { return dock.move("notes", 1); }));
        CHECK(layout.handle_command("dock.arranged") && labels.back() == "Arrange the panels" && shell.dock().group_of("notes") == 1);
        undos.back()();
        CHECK(shell.dock().group_of("notes") == 0);
        redos.back()();
        CHECK(shell.dock().group_of("notes") == 1);
        CHECK(shell.arrange_dock([](PanelDock& dock) { return dock.set_width(400.0); }));
        layout.handle_command("dock.arranged");
        layout.enter("two");
        layout.enter("one");
        CHECK(shell.dock().group_of("notes") == 1 && shell.dock().width() == 400.0);
        shell.remove_panel("notes");

        // What ui.tiles.list reports
        const mne::JSONObject listed = layout.to_json();
        CHECK(listed["step"].to_string() == "one" && listed["changed"].to_bool());
        CHECK(listed["inspector"]["mode"].to_string() == "always" && !listed["side_panel"]["shown"].to_bool() && listed["side_panel"]["title"].to_string() == "Step one");
        CHECK(listed["inspector"]["closed"].to_bool() && !listed["inspector"]["shown"].to_bool(true));
        const mne::JSONArray& tiles = listed["tiles"].to_array();
        CHECK(tiles.size() == 3 && tiles[1]["id"].to_string() == "b" && tiles[1]["hidden"].to_bool() && !tiles[1]["visible"].to_bool() && tiles[1]["in_step"].to_bool());
        CHECK(tiles[2]["hidden"].to_bool() && !tiles[2]["in_step"].to_bool() && tiles[0]["front"].to_bool());
        CHECK(std::filesystem::exists(file));
    }
    {
        // A new window reads what the person changed
        TileWorkspace workspace;
        WorkbenchShell shell(workspace);
        WindowLayout layout(shell, file);
        build(workspace);
        layout.set_base(workspace.layout());
        layout.set_steps(steps());
        CHECK(shell.inspector_mode() == InspectorMode::Always && shell.inspector_closed());
        // and the dock as the person arranged it
        CHECK(shell.dock().width() == 400.0);
        shell.set_side_panel("Step one", &panel, false);
        layout.enter("one");
        CHECK(workspace.is_hidden("b") && workspace.is_hidden("c") && shell.side_collapsed());
        // Reset forgets the person's changes of the step, not of the others: a restored in step three stays so
        layout.enter("three");
        CHECK(workspace.layout().maximised() == "a");
        click(workspace, workspace.region_rect("tile:a:maximise")->center());
        CHECK(workspace.layout().maximised().empty());
        layout.enter("one");
        layout.reset();
        CHECK(!workspace.is_hidden("b") && workspace.is_hidden("c") && !shell.side_collapsed() && !layout.to_json()["changed"].to_bool());
        CHECK(layout.handle_command("arrange.reset") && !workspace.is_hidden("b"));
        layout.enter("three");
        CHECK(workspace.layout().maximised().empty() && layout.to_json()["changed"].to_bool());
    }
    // A broken file is ignored
    static_cast<void>(mne::write_text_file(file, "not json"));
    TileWorkspace workspace;
    WorkbenchShell shell(workspace);
    const WindowLayout layout(shell, file);
    CHECK(shell.inspector_mode() == InspectorMode::Automatic && layout.file() == file);
}

//=============================================================================================================

void test_popup_lists()
{
    // A long list (every colour map) fits on neither side of its anchor: it takes the larger side and scrolls,
    // with the checked entry in view
    std::vector<MenuItemDescription> items;
    for (int i = 0; i < 30; ++i) {
        MenuItemDescription item;
        item.id = "map" + std::to_string(i);
        item.label = "Map " + std::to_string(i);
        item.checkable = true;
        item.checked = i == 25;
        items.push_back(item);
    }
    const ApproximateTextMetrics metrics;
    const Theme theme = Theme::light();
    const Rect bounds{0.0, 0.0, 400.0, 500.0};
    PopupMenu menu;
    menu.open(items, Rect{20.0, 380.0, 200.0, 28.0}, bounds, theme, metrics);
    CHECK(menu.rect().y >= bounds.y && menu.rect().bottom() <= 380.0);
    CHECK(menu.rect().height > 300.0 && menu.scroll_offset() > 0.0);
    // The wheel over the list scrolls it, up to its top
    WheelEvent up;
    up.x = menu.rect().center().x;
    up.y = menu.rect().center().y;
    up.angle_delta_y = 120.0 * 50.0;
    CHECK(menu.handle_wheel(up) && menu.scroll_offset() == 0.0);
    WheelEvent outside = up;
    outside.x = bounds.right() - 2.0;
    outside.y = bounds.bottom() - 2.0;
    CHECK(!menu.handle_wheel(outside));
    // The keyboard brings the highlighted entry into view, where a click chooses it
    menu.handle_key(key(Key::End));
    CHECK(menu.highlighted() == 29 && menu.scroll_offset() > 0.0);
    const Point last{menu.rect().center().x, menu.rect().bottom() - 12.0};
    menu.handle_pointer(pointer(PointerEvent::Type::Press, last, MouseButtons::Left));
    CHECK(menu.handle_pointer(pointer(PointerEvent::Type::Release, last)) == "map29");
    // A short list without room below opens above its anchor, whole
    const std::vector<MenuItemDescription> few(items.begin(), items.begin() + 5);
    menu.open(few, Rect{20.0, 440.0, 200.0, 28.0}, bounds, theme, metrics);
    CHECK(menu.rect().bottom() <= 440.0 && menu.rect().height >= 5.0 * 26.0 && menu.scroll_offset() == 0.0);

    // A select box of a form the window shows in part (the inspector's View section): its list stays in the part
    // that is seen
    std::vector<ControlDescription> controls(1);
    controls[0].id = "colormap";
    controls[0].kind = ControlDescription::Kind::Choice;
    controls[0].label = "Colour map";
    for (int i = 0; i < 30; ++i) {
        controls[0].choices.push_back(SettingChoice{"map" + std::to_string(i), "Map " + std::to_string(i)});
    }
    controls[0].value = std::string("map0");
    SettingsForm form;
    add_controls(form, controls);
    FormView view(form);
    view.set_view_size(360.0, 900.0);
    const auto compose = [&view](double shown) {
        SurfaceCompositor compositor;
        compositor.begin(target_of(360, 900), Color::white());
        compositor.add_client(view, Rect{0.0, 0.0, 360.0, 900.0}, Rect{0.0, 0.0, 360.0, shown});
        static_cast<void>(compositor.finish());
    };
    compose(260.0);
    click(view, view.editor_rect("colormap")->center());
    CHECK(view.open_select() == "colormap" && view.select_list().rect().bottom() <= 260.0 && view.select_list().rect().height > 100.0);
    // Shown taller, e.g. after the window grew, the open list takes the room
    compose(700.0);
    CHECK(view.open_select() == "colormap" && view.select_list().rect().bottom() > 600.0 && view.select_list().rect().bottom() <= 700.0);
}

//=============================================================================================================

void test_undock_controls()
{
    // The Undock button of a tile's header, next to Hide and Maximise, asks the owner of the layout; without one the
    // tile is detached at once
    SolidView a(Color{10, 20, 30});
    SolidView b(Color{40, 50, 60});
    TileWorkspace workspace;
    CountingSurface surface;
    workspace.attach(&surface);
    workspace.set_view_size(1200.0, 700.0);
    workspace.add_tile(tile("a", a));
    workspace.add_tile(tile("b", b), "a", DockSide::Right);
    static_cast<void>(workspace.frame(target_of(1200, 700)));
    const std::optional<Rect> undock = workspace.region_rect("tile:a:undock");
    const std::optional<Rect> hide = workspace.region_rect("tile:a:hide");
    CHECK(undock && hide && undock->right() < hide->x && std::abs(undock->center().y - hide->center().y) < 0.5);
    CHECK(workspace.tooltip(undock->center().x, undock->center().y).starts_with("Undock"));
    click(workspace, undock->center());
    CHECK(!workspace.layout().contains("a") && workspace.detached_view("a") != nullptr);
    CHECK(workspace.redock("a"));

    std::vector<std::string> undocks;
    std::vector<std::string> docks;
    TileWorkspace::Callbacks callbacks;
    callbacks.undock_requested = [&](const std::string& id) {
        undocks.push_back(id);
        workspace.detach(id);
    };
    callbacks.dock_requested = [&](const std::string& id) {
        docks.push_back(id);
    };
    workspace.set_callbacks(callbacks);
    static_cast<void>(workspace.frame(target_of(1200, 700)));
    click(workspace, workspace.region_rect("tile:b:undock")->center());
    CHECK(undocks == std::vector<std::string>{"b"} && !workspace.layout().contains("b"));
    // The overflow menu undocks too: its third entry after Hide and Maximise
    static_cast<void>(workspace.frame(target_of(1200, 700)));
    click(workspace, workspace.region_rect("tile:a:menu")->center());
    workspace.handle_key(key(Key::Down));
    workspace.handle_key(key(Key::Down));
    workspace.handle_key(key(Key::Down));
    workspace.handle_key(key(Key::Return));
    CHECK((undocks == std::vector<std::string>{"b", "a"}));

    // The window of an undocked tile: its title bar in the workspace's theme, the Dock button and its menu
    auto* view = static_cast<DetachedTileView*>(workspace.detached_view("b"));
    CHECK(view != nullptr);
    if (view == nullptr) {
        return;
    }
    CountingSurface window;
    view->attach(&window);
    view->resize(RenderSurfaceSize{700, 400, 700, 400, 1.0});
    SoftwareRenderer renderer;
    renderer.set_fonts(FontLibrary::shared());
    Image image = renderer.render(view->frame(target_of(700, 400)), view->resources());
    CHECK(image.pixel(350, 300) == (Color{40, 50, 60, 255}));
    CHECK(image.pixel(4, 4) == Theme::light().chrome);
    const int before = window.updates;
    workspace.set_theme(Theme::dark());
    CHECK(window.updates > before);
    image = renderer.render(view->frame(target_of(700, 400)), view->resources());
    CHECK(image.pixel(4, 4) == Theme::dark().chrome);
    CHECK(view->tooltip(view->dock_button().center().x, view->dock_button().center().y).starts_with("Dock"));
    // Its menu docks it, as the Dock button does
    click(*view, view->menu_button().center());
    view->handle_key(key(Key::End));
    view->handle_key(key(Key::Return));
    CHECK(docks == std::vector<std::string>{"b"});
    click(*view, view->dock_button().center());
    CHECK((docks == std::vector<std::string>{"b", "b"}));
    // The layout popover docks it as well
    workspace.request_dock("b");
    workspace.request_dock("zz");
    CHECK(docks.size() == 3);
    view->attach(nullptr);
    workspace.attach(nullptr);
}

//=============================================================================================================

void test_undocked_windows()
{
    const mne::TemporaryDirectory dir("test_viz_workbench_undock");
    const std::filesystem::path file = dir.path() / "app" / "layout.json";
    SolidView va(Color{255, 255, 255});
    SolidView vb(Color{200, 200, 200});
    SolidView vc(Color{100, 100, 100});
    const auto steps = []() {
        StepLayout one;
        one.step = "one";
        one.tiles = {"a", "b"};
        StepLayout two;
        two.step = "two";
        two.tiles = {"a", "c"};
        return std::vector<StepLayout>{one, two};
    };
    const auto build = [&](TileWorkspace& workspace) {
        workspace.set_view_size(1200.0, 700.0);
        workspace.add_tile(tile("a", va));
        workspace.add_tile(tile("b", vb), "a", DockSide::Right);
        workspace.add_tile(tile("c", vc), "b", DockSide::Bottom);
    };
    const WindowPlacement dell{"DELL U2720Q", 300, 120, 1000, 700};
    {
        TileWorkspace workspace;
        WorkbenchShell shell(workspace);
        WindowLayout layout(shell, file);
        std::vector<std::string> labels;
        std::vector<std::function<void()>> undos;
        std::vector<std::function<void()>> redos;
        layout.set_undo_hook([&](const std::string& label, std::function<void()> undo, std::function<void()> redo) {
            labels.push_back(label);
            undos.push_back(std::move(undo));
            redos.push_back(std::move(redo));
        });
        build(workspace);
        layout.set_base(workspace.layout());
        layout.set_steps(steps());
        layout.enter("one");
        // Without a host nothing can be undocked
        CHECK(!layout.can_undock() && !layout.undock("b") && workspace.layout().contains("b") && !layout.to_json()["can_undock"].to_bool());

        mne::test::FakeWindowHost host;
        layout.set_host(&host);
        CHECK(layout.can_undock() && layout.to_json()["can_undock"].to_bool());
        CHECK(!layout.undock("zz") && !layout.undock("c") && !layout.dock("b"));
        // The Undock button: the tile goes into a window of the host, the same view, and the step remembers it
        static_cast<void>(workspace.frame(target_of(1200, 700)));
        click(workspace, workspace.region_rect("tile:b:undock")->center());
        CHECK(layout.is_undocked("b") && !workspace.layout().contains("b") && labels.back() == "Undock Tile b");
        const int window = host.detached_tile_window("b");
        CHECK(window > 0 && host.windows.size() == 1 && host.windows[window].client == workspace.detached_view("b"));
        CHECK(vb.surface() != nullptr);
        CHECK(layout.to_json()["changed"].to_bool());
        mne::JSONValue listed = layout.to_json()["tiles"].to_array()[1];
        CHECK(listed["undocked"].to_bool() && listed["window"]["screen"].to_string() == "Built-in Display");
        CHECK(!layout.undock("b") && !layout.hide("b"));
        // The person moves it onto the other screen and docks it with the Dock button of its window: after the event
        host.move(window, dell);
        auto* detached = static_cast<DetachedTileView*>(workspace.detached_view("b"));
        detached->resize(RenderSurfaceSize{1000, 700, 1000, 700, 1.0});
        static_cast<void>(detached->frame(target_of(1000, 700)));
        click(*detached, detached->dock_button().center());
        CHECK(layout.is_undocked("b"));
        host.run_posted();
        CHECK(!layout.is_undocked("b") && workspace.layout().contains("b") && host.windows.empty() && labels.back() == "Dock Tile b");
        // Maximise and hide work again
        static_cast<void>(workspace.frame(target_of(1200, 700)));
        click(workspace, workspace.region_rect("tile:b:maximise")->center());
        CHECK(workspace.layout().maximised() == "b");
        CHECK(workspace.toggle_maximised("b") && workspace.layout().maximised().empty());
        // Undo opens the window again where it was, redo docks it
        undos.back()();
        CHECK(layout.is_undocked("b") && host.windows.size() == 1 && host.windows.begin()->second.placement == dell);
        redos.back()();
        CHECK(!layout.is_undocked("b") && host.windows.empty());
        // Undocked again, it goes where the step had it
        CHECK(layout.undock("b") && host.windows.begin()->second.placement == dell);
        // Closing the window docks the tile
        host.user_closes(host.detached_tile_window("b"));
        host.run_posted();
        CHECK(!layout.is_undocked("b") && workspace.layout().contains("b") && labels.back() == "Dock Tile b");
        // A step that does not show the tile closes its window; the step that undocked it opens it again
        CHECK(layout.undock("b") && host.windows.size() == 1);
        layout.enter("two");
        CHECK(host.windows.empty() && workspace.is_hidden("b") && !layout.is_undocked("b"));
        layout.enter("one");
        CHECK(layout.is_undocked("b") && host.windows.size() == 1 && host.windows.begin()->second.placement == dell);
        // Entering a step without changes keeps the windows of the tiles it shows
        CHECK(layout.undock("a"));
        layout.enter("two");
        CHECK(layout.is_undocked("a") && !layout.is_undocked("b") && host.windows.size() == 1);
        layout.enter("one");
        CHECK(layout.is_undocked("a") && layout.is_undocked("b") && host.windows.size() == 2);
        CHECK(layout.dock("a") && !layout.dock("a"));
        // The layout popover lists the undocked tile with its Dock button
        shell.set_view_size(1400.0, 900.0);
        shell.trigger("arrange.open");
        static_cast<void>(shell.frame(target_of(1400, 900)));
        CHECK(shell.layout_popover_open());
        shell.trigger("arrange.dock.b");
        host.run_posted();
        CHECK(!layout.is_undocked("b") && host.windows.empty());
        undos.back()();
        CHECK(layout.is_undocked("b"));
        // A host that opens no window keeps the tile docked
        host.refuse_windows = true;
        CHECK(!layout.undock("a") && workspace.layout().contains("a"));
        host.refuse_windows = false;
        // The windows close with the host and the file keeps where they were
        layout.set_host(nullptr);
        CHECK(!layout.is_undocked("b") && workspace.layout().contains("b"));
    }
    const mne::Expected<std::string> saved = mne::read_text_file(file);
    CHECK(saved.has_value() && saved->find("\"windows\"") != std::string::npos && saved->find("DELL U2720Q") != std::string::npos);
    {
        // The next start opens the window on its screen again
        TileWorkspace workspace;
        WorkbenchShell shell(workspace);
        WindowLayout layout(shell, file);
        build(workspace);
        layout.set_base(workspace.layout());
        layout.set_steps(steps());
        layout.enter("one");
        CHECK(!layout.is_undocked("b") && workspace.layout().contains("b"));
        mne::test::FakeWindowHost host;
        layout.set_host(&host);
        CHECK(layout.is_undocked("b") && host.windows.size() == 1 && host.windows.begin()->second.placement == dell);
        const mne::JSONValue listed = layout.to_json()["tiles"].to_array()[1];
        CHECK(listed["window"]["screen"].to_string() == "DELL U2720Q" && listed["window"]["x"].to_int() == 300 && listed["window"]["width"].to_int() == 1000);
        layout.set_host(nullptr);
    }
    {
        // Without that screen the tile stays docked
        TileWorkspace workspace;
        WorkbenchShell shell(workspace);
        WindowLayout layout(shell, file);
        build(workspace);
        layout.set_base(workspace.layout());
        layout.set_steps(steps());
        layout.enter("one");
        mne::test::FakeWindowHost host;
        host.connected.pop_back();
        layout.set_host(&host);
        CHECK(!layout.is_undocked("b") && workspace.layout().contains("b") && host.windows.empty());
        layout.set_host(nullptr);
    }
}

//=============================================================================================================

int main()
{
    test_layout_operations();
    test_layout_json();
    test_divider_drag();
    test_tab_drag_and_chrome();
    test_quick_controls();
    test_tab_strip();
    test_drop_compass();
    test_arrange_all();
    test_workspace_menu_layout();
    test_detach_and_redock();
    test_workbench_host();
    test_palette();
    test_generated_controls();
    test_theme_contrast();
    test_icons_and_painter();
    test_compositor();
    test_compositor_damage();
    test_embedded_services();
    test_version_and_recording_controls();
    test_shell();
    test_tool_registry();
    test_tool_palette();
    test_shell_damage();
    test_shell_text_input();
    test_event_strip_ticks();
    test_narrow_headers();
    test_inspector_tall_section();
    test_inspector_scroll_range();
    test_inspector_form_fits_its_section();
    test_layout_hide_show();
    test_workspace_hide();
    test_shell_window_management();
    test_panel_dock();
    test_shell_dock();
    test_window_layout();
    test_popup_lists();
    test_undock_controls();
    test_undocked_windows();
    test_goldens();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All workbench tests passed\n");
    return 0;
}
