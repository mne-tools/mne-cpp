//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_form_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests FormView, the toolkit-free view of settings forms, with synthetic input and a golden image.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/scene_golden.h"
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/forms/control_description.h>
#include <mne/viz/forms/settings_form.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/host/render_surface.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/viz/models/item_list.h>
#include <mne/viz/models/item_tree.h>
#include <mne/viz/models/channel_table.h>
#include <mne/core/channel_info.h>
#include <mne/core/info.h>
#include <mne/viz/panels/channel_selection_panel.h>
#include <mne/viz/panels/form_view.h>
#include <mne/viz/panels/panel.h>
#include <mne/viz/panels/projectors_panel.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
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

class CountingSurface : public RenderSurface
{
public:
    void request_update() override
    {
        ++updates;
    }

    std::int64_t now_ms() const override
    {
        return 0;
    }

    int updates = 0;
};

/** A panel with a tree of a data set, as the structure panel of MNE Analyze has; Delete removes all but subjects. */
class TreePanel : public Panel
{
public:
    static constexpr const char* tree_key = "data";

    TreePanel()
    : Panel("TreeView", "Data")
    , m_items(std::make_shared<ItemTree>())
    {
        m_items->set_visible_rows(12);
        add_tree(tree_key, {}, m_items);
        SettingField name;
        name.key = "name";
        name.kind = SettingField::Kind::Text;
        name.label = "Name";
        name.default_value = std::string();
        name.group = "Add";
        name.persistent = false;
        form().add(std::move(name));
        m_items->set_remove_handler([this](int node) {
            if (!m_items->contains(node) || m_items->node(node).parent < 0) {
                return false;
            }
            removed.push_back(node);
            return true;
        });
    }

    ItemTree& items() const
    {
        return *m_items;
    }

    std::vector<int> removed;

private:
    std::shared_ptr<ItemTree> m_items;
};

bool click(FormView& view, const std::string& key, FormView::Part part = FormView::Part::Editor)
{
    const std::optional<Rect> rect = view.editor_rect(key, part);
    if (!rect) {
        return false;
    }
    PointerEvent press;
    press.type = PointerEvent::Type::Press;
    press.x = rect->center().x;
    press.y = rect->center().y;
    press.button = MouseButton::Left;
    press.buttons = MouseButtons::Left;
    const bool used = view.handle_pointer(press);
    PointerEvent release = press;
    release.type = PointerEvent::Type::Release;
    release.buttons = MouseButtons::None;
    view.handle_pointer(release);
    return used;
}

void type(FormView& view, const std::string& text)
{
    for (const char c : text) {
        KeyEvent key;
        key.key = Key::Character;
        key.character = static_cast<char32_t>(c);
        view.handle_key(key);
    }
}

void press_key(FormView& view, Key k)
{
    KeyEvent key;
    key.key = k;
    view.handle_key(key);
}

void build_form(SettingsForm& form)
{
    form.add_bool("filter", "Band-pass filter", true, "Filter");
    form.add_double("highpass", "High-pass", 1.0, 0.1, 40.0, 0.5, 1, " Hz", "Filter");
    form.add_int("order", "Order", 4, 1, 8, 1, {}, "Filter");
    form.add_choice("design", "Design", {{"fir", "FIR"}, {"iir", "Butterworth"}, {"cheby", "Chebyshev"}}, "fir", "Filter");
    form.add_text("name", "Name", "raw_sss", "Output");
    form.add_path("file", "File", "/data/sample_audvis_raw.fif", "FIFF files (*.fif)", "Output");
    form.add_color("color", "Trace colour", "#2f6fde", "Output");
    form.add_info("status", "Status", "Ready", "Output");
    form.set_tone("status", SettingField::Tone::Positive);
    form.add_action("apply", "Apply", "Output");
}

void test_bool_toggles()
{
    SettingsForm form("Preprocessing");
    build_form(form);
    FormView view(form);
    view.set_view_size(420, 600);
    CHECK(form.get<bool>("filter"));
    CHECK(click(view, "filter"));
    CHECK(!form.get<bool>("filter"));
    CHECK(click(view, "filter"));
    CHECK(form.get<bool>("filter"));
}

void test_steppers()
{
    SettingsForm form("Preprocessing");
    build_form(form);
    FormView view(form);
    view.set_view_size(420, 600);

    // + and - step by the field's step and the form clamps
    CHECK(click(view, "order", FormView::Part::Increment) && form.get<int>("order") == 5);
    CHECK(click(view, "order", FormView::Part::Decrement) && form.get<int>("order") == 4);
    for (int i = 0; i < 10; ++i) {
        click(view, "order", FormView::Part::Increment);
    }
    CHECK(form.get<int>("order") == 8);
    for (int i = 0; i < 20; ++i) {
        click(view, "order", FormView::Part::Decrement);
    }
    CHECK(form.get<int>("order") == 1);
    // A click on the value itself does nothing
    CHECK(click(view, "order") && form.get<int>("order") == 1);

    CHECK(click(view, "highpass", FormView::Part::Increment) && form.get<double>("highpass") == 1.5);

    // The wheel over a stepper steps it
    const Rect rect = *view.editor_rect("highpass");
    WheelEvent wheel;
    wheel.x = rect.center().x;
    wheel.y = rect.center().y;
    wheel.angle_delta_y = -240.0;
    CHECK(view.handle_wheel(wheel) && form.get<double>("highpass") == 0.5);
}

void test_choice_cycles()
{
    SettingsForm form("Preprocessing");
    build_form(form);
    FormView view(form);
    view.set_view_size(420, 600);
    CHECK(click(view, "design", FormView::Part::Increment) && form.get<std::string>("design") == "iir");
    CHECK(click(view, "design", FormView::Part::Increment) && form.get<std::string>("design") == "cheby");
    CHECK(click(view, "design", FormView::Part::Increment) && form.get<std::string>("design") == "fir");
    CHECK(click(view, "design", FormView::Part::Decrement) && form.get<std::string>("design") == "cheby");
    CHECK(!view.editor_rect("filter", FormView::Part::Increment));
}

void test_segments_that_do_not_fit()
{
    // A segmented choice too narrow for its labels becomes a select box
    ControlDescription type;
    type.id = "type";
    type.label = "Type";
    type.kind = ControlDescription::Kind::Choice;
    type.choices = {{"lowpass", "lowpass"}, {"highpass", "highpass"}, {"bandpass", "bandpass"}, {"bandstop", "bandstop"}};
    type.value = std::string("lowpass");
    SettingsForm form("Filter");
    add_controls(form, std::vector<ControlDescription>{type});
    const FontTextMetrics metrics(FontLibrary::shared());
    FormView view(form);
    view.set_text_metrics(&metrics);
    view.set_view_size(900, 400);
    const std::optional<Rect> wide = view.editor_rect("type", FormView::Part::Editor);
    CHECK(wide.has_value());
    CHECK(click(view, "type") && view.open_select().empty() && form.get<std::string>("type") != "lowpass");
    view.set_view_size(300, 400);
    CHECK(click(view, "type") && view.open_select() == "type");
}

void test_text_editing()
{
    SettingsForm form("Preprocessing");
    build_form(form);
    SettingField finished;
    finished.key = "subject";
    finished.kind = SettingField::Kind::Text;
    finished.label = "Subject";
    finished.default_value = std::string("sample");
    finished.commit = SettingField::Commit::WhenFinished;
    form.add(finished);
    FormView view(form);
    view.set_view_size(420, 800);
    std::vector<std::string> heard;
    form.add_listener([&heard](const std::string& key, const std::optional<SettingValue>&) {
        heard.push_back(key);
    });

    // Typing commits on Enter
    CHECK(click(view, "subject") && view.focused_key() == "subject");
    press_key(view, Key::Backspace);
    type(view, "Xy");
    CHECK(view.edit_text() == "samplXy" && form.get<std::string>("subject") == "sample" && heard.empty());
    press_key(view, Key::Return);
    CHECK(view.focused_key().empty() && form.get<std::string>("subject") == "samplXy" && heard.size() == 1);

    // Escape cancels
    click(view, "subject");
    type(view, "zz");
    press_key(view, Key::Escape);
    CHECK(view.focused_key().empty() && form.get<std::string>("subject") == "samplXy");

    // Immediate fields commit every keystroke; Escape restores the value
    click(view, "name");
    type(view, "2");
    CHECK(form.get<std::string>("name") == "raw_sss2");
    press_key(view, Key::Escape);
    CHECK(form.get<std::string>("name") == "raw_sss");

    // A click elsewhere finishes editing
    click(view, "subject");
    type(view, "!");
    click(view, "filter");
    CHECK(view.focused_key().empty() && form.get<std::string>("subject") == "samplXy!");

    // Without focus, characters are not used
    KeyEvent key;
    key.key = Key::Character;
    key.character = U'q';
    CHECK(!view.handle_key(key));
}

void test_action_and_disabled()
{
    SettingsForm form("Preprocessing");
    build_form(form);
    form.add_bool("advanced", "Advanced", false);
    SettingField taps;
    taps.key = "taps";
    taps.kind = SettingField::Kind::Int;
    taps.label = "Taps";
    taps.default_value = 64;
    taps.minimum = 16;
    taps.maximum = 512;
    taps.enabled_if = "advanced";
    form.add(taps);
    FormView view(form);
    view.set_view_size(420, 800);

    int triggered = 0;
    form.add_listener([&triggered](const std::string& key, const std::optional<SettingValue>& value) {
        triggered += key == "apply" && !value ? 1 : 0;
    });
    CHECK(click(view, "apply") && triggered == 1);

    // Disabled fields ignore clicks and the wheel until their condition holds
    click(view, "taps", FormView::Part::Increment);
    CHECK(form.get<int>("taps") == 64);
    const Rect rect = *view.editor_rect("taps");
    WheelEvent wheel;
    wheel.x = rect.center().x;
    wheel.y = rect.center().y;
    wheel.angle_delta_y = 120.0;
    view.handle_wheel(wheel);
    CHECK(form.get<int>("taps") == 64);
    click(view, "advanced");
    click(view, "taps", FormView::Part::Increment);
    CHECK(form.get<int>("taps") == 65);
}

void test_structure_and_visibility()
{
    SettingsForm form("Preprocessing");
    build_form(form);
    form.add_bool("advanced", "Advanced", false);
    FormView view(form);
    CountingSurface surface;
    view.attach(&surface);
    view.set_view_size(420, 200);
    const double before = view.content_height();
    CHECK(!view.editor_rect("extra"));

    // Added fields are laid out and repainted
    const int updates = surface.updates;
    SettingField extra;
    extra.key = "extra";
    extra.kind = SettingField::Kind::Bool;
    extra.label = "Extra";
    extra.default_value = false;
    extra.visible_if = "advanced";
    form.add(extra);
    CHECK(surface.updates > updates);
    CHECK(!view.editor_rect("extra") && view.content_height() == before);
    form.set_value("advanced", true);
    CHECK(view.editor_rect("extra") && view.content_height() > before);
    form.remove("extra");
    CHECK(!view.editor_rect("extra") && view.content_height() == before);

    // Hidden fields and custom editors have no editor; content taller than the view scrolls
    form.add_flag("mode");
    CHECK(!view.editor_rect("mode"));
    CHECK(view.content_height() > 200);
    const Rect top = *view.editor_rect("filter");
    WheelEvent wheel;
    wheel.x = 10;
    wheel.y = 10;
    wheel.angle_delta_y = -120.0;
    CHECK(view.handle_wheel(wheel) && view.scroll_offset() > 0.0);
    CHECK(view.editor_rect("filter")->y < top.y);
    wheel.angle_delta_y = -12000.0;
    view.handle_wheel(wheel);
    CHECK(view.scroll_offset() == view.content_height() - 200);
    view.attach(nullptr);
}

void test_item_list()
{
    ItemList single;
    int items = 0;
    int selections = 0;
    single.add_listener([&](ItemList::Change change) {
        (change == ItemList::Change::Items ? items : selections) += 1;
    });
    single.set_items({"All", "Left temporal", "Vertex"});
    single.click(1);
    single.click(2, true);
    CHECK(single.selected() == std::vector<int>({2}) && single.current_item() == "Vertex");
    single.set_selected({0, 2});
    CHECK(single.selected() == std::vector<int>({0}) && items == 1 && selections == 3);
    // Not removable: Delete does nothing; removable: the protected item stays
    CHECK(!single.remove_selected());
    single.set_removable(true);
    single.set_protected_items({"All"});
    CHECK(!single.remove_selected());
    single.click(1);
    CHECK(single.remove_selected() && single.items() == std::vector<std::string>({"All", "Vertex"}) && single.selected().empty());
    single.click(5);
    CHECK(single.current() == -1 && single.find("Vertex") == 1 && single.find("x") == -1);

    ItemList multi(ItemList::SelectionMode::Multi);
    multi.set_items({"MEG 0111", "MEG 0112", "MEG 0113"});
    multi.click(0);
    multi.click(2, true);
    CHECK(multi.selected() == std::vector<int>({0, 2}));
    multi.click(0, true);
    CHECK(multi.selected() == std::vector<int>({2}));
    multi.set_selected({2, 1, 1, 7});
    CHECK(multi.selected() == std::vector<int>({1, 2}) && multi.is_selected(1) && !multi.is_selected(0));

    ItemList none(ItemList::SelectionMode::None);
    none.set_items({"a"});
    none.click(0);
    CHECK(none.selected().empty());
}

void test_lists_in_form_view()
{
    // The channel selection panel: its three lists in FormView, clicked, scrolled and edited with the keyboard
    ChannelSelectionPanel panel;
    std::vector<std::vector<std::string>> shown;
    ChannelSelectionPanel::Callbacks callbacks;
    callbacks.channels_shown = [&shown](const std::vector<std::string>& channels) {
        shown.push_back(channels);
    };
    panel.set_callbacks(std::move(callbacks));
    CHECK(!panel.layout_map().empty() && panel.selection_groups().size() > 2);
    panel.set_mapped_channels({"MEG 0113", "MEG 0112", "MEG 0111"});
    CHECK(panel.groups().current_item() == "All" && panel.group_channels().count() == 3 && !shown.empty());
    CHECK(panel.selected_channels() == std::vector<std::string>({"MEG 0113", "MEG 0112", "MEG 0111"}));

    // As drawn with the bundled fonts, with a channel picked
    {
        panel.select_channels({"MEG 0112"});
        const auto fonts = std::make_shared<FontLibrary>();
        const FontTextMetrics metrics(fonts);
        FormView golden(panel);
        golden.set_text_metrics(&metrics);
        GPUFrameTarget target;
        target.pixel_width = 380;
        target.pixel_height = 900;
        SoftwareRenderer renderer;
        renderer.set_fonts(fonts);
        CHECK(scene_golden::matches_png(renderer.render(golden.frame(target), golden.resources()), GOLDEN_DIR "/channel_selection.png"));
        panel.select_channels({});
    }

    FormView view(panel);
    view.set_view_size(380, 2000);
    const std::string groups = ChannelSelectionPanel::groups_key;
    const std::string picked = ChannelSelectionPanel::picked_key;
    CHECK(view.editor_rect(groups).has_value() && view.item_rect(groups, 0).has_value());
    // A click on a group chooses it and shows its channels
    const int vertex = panel.groups().find("Vertex");
    CHECK(vertex >= 0);
    auto clickItem = [&view](const std::string& key, int row, Modifier modifiers = Modifier::None) {
        const std::optional<Rect> item = view.item_rect(key, row);
        if (!item) {
            return false;
        }
        PointerEvent press;
        press.type = PointerEvent::Type::Press;
        press.x = item->center().x;
        press.y = item->center().y;
        press.button = MouseButton::Left;
        press.modifiers = modifiers;
        return view.handle_pointer(press);
    };
    // The wheel scrolls a list whose groups do not fit, until the group shows
    for (int notch = 0; notch < 20 && !view.item_rect(groups, vertex); ++notch) {
        WheelEvent wheel;
        const Rect box = *view.editor_rect(groups);
        wheel.x = box.center().x;
        wheel.y = box.center().y;
        wheel.angle_delta_y = -120.0;
        view.handle_wheel(wheel);
    }
    CHECK(clickItem(groups, vertex) && panel.groups().current_item() == "Vertex");
    CHECK(panel.group_channels().count() > 0 && panel.sensors().channel_kind() == FIFFV_MEG_CH);

    // The arrow keys move the choice; Delete removes a group, but never "All"
    KeyEvent key;
    key.key = Key::Up;
    CHECK(view.handle_key(key) && panel.groups().current() == vertex - 1);
    const std::string removed = panel.groups().current_item();
    key.key = Key::Delete;
    CHECK(view.handle_key(key) && panel.groups().find(removed) < 0 && !panel.selection_groups().contains(removed));
    panel.groups().set_selected({panel.groups().find("All")});
    CHECK(!view.handle_key(key) && panel.groups().find("All") >= 0);

    // Picking sensors fills the picked list; a group keeps them under a name
    panel.select_channels({"MEG 0111", "MEG 0112"});
    CHECK(panel.picked_channels().items() == std::vector<std::string>({"MEG 0111", "MEG 0112"}));
    CHECK(shown.back() == std::vector<std::string>({"MEG 0111", "MEG 0112"}) && !panel.selection_empty());
    panel.form().set_value("groupName", std::string("Mine"));
    panel.form().trigger("addGroup");
    CHECK(panel.selection_groups().at("Mine") == std::vector<std::string>({"MEG 0111", "MEG 0112"}));
    CHECK(panel.groups().current_item() == "All");

    // Ctrl+click extends the picked selection; Delete drops those channels, in the layout too
    CHECK(clickItem(picked, 0) && clickItem(picked, 1, Modifier::Ctrl));
    CHECK(panel.picked_channels().selected() == std::vector<int>({0, 1}));
    CHECK(view.handle_key(key) && panel.picked_channels().count() == 0 && panel.sensors().selected_names().empty());
    CHECK(panel.selection_empty());

    // Saving and reading the groups back
    const mne::TemporaryDirectory directory("test_viz_form_view");
    CHECK(directory.is_valid());
    const std::filesystem::path file = directory.file_path("groups.sel");
    CHECK(panel.save_selection_groups(file));
    CHECK(panel.load_selection_groups(mne::utf8_from_path(file)) && panel.selection_groups().contains("Mine"));
    CHECK(panel.group_file() == mne::utf8_from_path(file));
    CHECK(!panel.load_layout("missing.lout") && panel.layout_map().empty());
    CHECK(panel.form().field("selectedLayoutFile")->choices.back().value == "missing.lout");
    CHECK(panel.load_layout("Vectorview-mag.lout") && !panel.layout_map().empty());
}

void test_channel_selection_of_a_measurement()
{
    // Two magnetometers, one bad, and three EEG electrodes on a cap of radius 9 cm that the layout file does not have
    auto info = std::make_shared<mne::Info>();
    const auto add = [&info](const std::string& name, int kind, const Eigen::Vector3f& position) {
        mne::ChannelInfo ch;
        ch.ch_name = name;
        ch.kind = kind;
        ch.unit = kind == FIFFV_MEG_CH ? FIFF_UNIT_T : FIFF_UNIT_V;
        ch.chpos.r0 = position;
        info->chs.push_back(ch);
        info->ch_names.push_back(name);
    };
    add("MEG 0111", FIFFV_MEG_CH, {0.0f, 0.0f, 0.0f});
    add("MEG 0121", FIFFV_MEG_CH, {0.0f, 0.0f, 0.0f});
    add("EEG 001", FIFFV_EEG_CH, {0.0f, 0.09f, 0.0f});
    add("EEG 002", FIFFV_EEG_CH, {-0.09f, 0.0f, 0.0f});
    add("EEG 003", FIFFV_EEG_CH, {0.0f, 0.0f, 0.09f});
    info->nchan = static_cast<int>(info->chs.size());
    info->bads = {"MEG 0111"};
    auto table = std::make_shared<ChannelTable>();
    table->set_info(info);

    ChannelSelectionPanel panel;
    std::map<std::string, Point> loaded;
    int selections = 0;
    ChannelSelectionPanel::Callbacks callbacks;
    callbacks.layout_loaded = [&loaded](const std::map<std::string, Point>& layout) {
        loaded = layout;
    };
    callbacks.selection_changed = [&selections](const std::vector<SensorLayout::Sensor>&) {
        ++selections;
    };
    panel.set_callbacks(std::move(callbacks));
    panel.set_channel_table(table);
    panel.reload_layout();

    // The layout file and the electrodes laid out from their positions, reported to the host
    CHECK(!loaded.empty() && loaded.contains("MEG 0111") && loaded.contains("EEG 001") && loaded.contains("EEG 003"));
    CHECK(panel.layout_map().contains("EEG 002") && selections > 0);
    // "All EEG" holds the electrodes of the measurement
    panel.set_mapped_channels({"MEG 0111", "MEG 0121"});
    CHECK(panel.selection_groups().at("All EEG") == std::vector<std::string>({"EEG 001", "EEG 002", "EEG 003"}));

    // The bad magnetometer is shown as bad until that is switched off
    const auto bad = [&panel](const std::string& name) {
        for (const SensorLayout::Sensor& sensor : panel.sensors().sensor_layout().sensors()) {
            if (sensor.name == name) {
                return sensor.bad;
            }
        }
        return false;
    };
    CHECK(bad("MEG 0111") && !bad("MEG 0121"));
    panel.form().set_value("showBadChannelsAsRed", false);
    CHECK(!bad("MEG 0111"));

    // Choosing another layout file reads it
    loaded.clear();
    panel.form().set_value("selectedLayoutFile", std::string("Vectorview-grad.lout"));
    CHECK(panel.layout_file() == "Vectorview-grad.lout" && loaded.contains("MEG 0112") && !loaded.contains("MEG 0111"));
}

void test_item_tree()
{
    ItemTree tree;
    int items = 0;
    int selections = 0;
    int expansions = 0;
    tree.add_listener([&](ItemTree::Change change) {
        (change == ItemTree::Change::Items ? items : change == ItemTree::Change::Selection ? selections
                                                                                           : expansions) += 1;
    });
    const int a = tree.add("a");
    const int a1 = tree.add("a1", a);
    const int a2 = tree.add("a2", a);
    const int a11 = tree.add("a11", a1);
    const int b = tree.add("b");
    CHECK(tree.count() == 5 && tree.roots() == std::vector<int>({a, b}) && tree.children(a) == std::vector<int>({a1, a2}));
    CHECK(tree.depth(a11) == 2 && tree.node(a11).parent == a1 && items == 5);
    CHECK(tree.visible_nodes() == std::vector<int>({a, a1, a11, a2, b}));
    CHECK(tree.toggle(a1) && !tree.is_expanded(a1) && !tree.toggle(a11) && expansions == 1);
    CHECK(tree.visible_nodes() == std::vector<int>({a, a1, a2, b}));

    // Selecting a hidden node expands its ancestors
    tree.select(a11);
    CHECK(tree.current() == a11 && tree.is_expanded(a1) && selections == 1 && expansions == 2);
    tree.select(42);
    CHECK(tree.current() == -1 && selections == 2);

    // The keys of a tree view: Up and Down between visible rows, Right and Left in and out
    CHECK(tree.move_current(1) && tree.current() == a);
    CHECK(tree.move_current(1) && tree.current() == a1);
    CHECK(tree.expand_or_descend() && tree.current() == a11);
    CHECK(!tree.expand_or_descend() && tree.current() == a11);
    CHECK(tree.collapse_or_ascend() && tree.current() == a1);
    CHECK(tree.collapse_or_ascend() && !tree.is_expanded(a1) && tree.current() == a1);
    CHECK(tree.expand_or_descend() && tree.is_expanded(a1) && tree.current() == a1);
    CHECK(tree.move_current(10) && tree.current() == b && !tree.move_current(1));
    CHECK(!tree.collapse_or_ascend() && tree.current() == b);

    // Delete only asks the remove handler
    CHECK(!tree.request_remove());
    std::vector<int> asked;
    tree.set_remove_handler([&asked](int id) {
        asked.push_back(id);
        return true;
    });
    CHECK(tree.request_remove() && asked == std::vector<int>({b}) && tree.contains(b));

    // Owner ids: the selection and expansion survive, unknown parents become roots
    tree.set_expanded(a, false);
    tree.set_items({{10, "x", -1, true}, {11, "y", 10, false}, {12, "z", 11, true}, {-3, "skipped"}, {11, "again"}, {13, "w", 99, true}});
    CHECK(tree.count() == 4 && tree.roots() == std::vector<int>({10, 13}) && tree.current() == -1);
    CHECK(tree.visible_nodes() == std::vector<int>({10, 11, 13}));
    tree.select(12);
    tree.set_text(12, "zz");
    CHECK(tree.node(12).text == "zz" && tree.is_expanded(11));
    tree.remove(11);
    CHECK(tree.count() == 2 && tree.current() == -1 && tree.children(10).empty() && tree.add("v", 10) == 14);
    tree.set_all_expanded(false);
    CHECK(!tree.is_expanded(10) && tree.visible_nodes() == std::vector<int>({10, 13}));
    CHECK(tree.children(-1) == tree.roots());
    tree.clear();
    CHECK(tree.count() == 0 && tree.visible_nodes().empty() && !tree.move_current(1));

    ItemTree none(ItemTree::SelectionMode::None);
    none.add("n");
    none.select(0);
    CHECK(none.current() == -1);
}

void test_tree_in_form_view()
{
    // A tree in FormView (sub-01, ses-01, func, raw.fif, average, sub-02, ses-02): clicked, expanded and collapsed,
    // and driven with the keyboard
    TreePanel panel;
    ItemTree& tree = panel.items();
    const int subject = tree.add("sub-01");
    const int session = tree.add("ses-01", subject);
    const int folder = tree.add("func", session);
    const int item = tree.add("raw.fif", folder);
    const int average = tree.add("average", item);
    const int second = tree.add("sub-02");
    const int secondSession = tree.add("ses-02", second);
    std::vector<int> picked;
    tree.add_listener([&picked, &tree](ItemTree::Change change) {
        if (change == ItemTree::Change::Selection) {
            picked.push_back(tree.current());
        }
    });
    tree.select(item);
    picked.clear();

    // As drawn with the bundled fonts, the raw file selected
    {
        const auto fonts = std::make_shared<FontLibrary>();
        const FontTextMetrics metrics(fonts);
        FormView golden(panel);
        golden.set_text_metrics(&metrics);
        GPUFrameTarget target;
        target.pixel_width = 360;
        target.pixel_height = 860;
        SoftwareRenderer renderer;
        renderer.set_fonts(fonts);
        CHECK(scene_golden::matches_png(renderer.render(golden.frame(target), golden.resources()), GOLDEN_DIR "/tree_panel.png"));
    }
    tree.select(-1);
    CHECK(picked == std::vector<int>({-1}));
    picked.clear();

    FormView view(panel);
    CountingSurface surface;
    view.attach(&surface);
    view.set_view_size(360, 1200);
    const std::string key = TreePanel::tree_key;
    const auto pointer = [&view](const Rect& rect, PointerEvent::Type type = PointerEvent::Type::Press) {
        PointerEvent press;
        press.type = type;
        press.x = rect.x + rect.width - 4.0;
        press.y = rect.center().y;
        press.button = MouseButton::Left;
        return view.handle_pointer(press);
    };
    // Rows: sub-01, ses-01, func, raw.fif, average, sub-02, ses-02
    CHECK(view.item_rect(key, 6).has_value() && !view.item_rect(key, 7));
    CHECK(view.expander_rect(key, second).has_value() && !view.expander_rect(key, average) && !view.expander_rect(key, secondSession));
    CHECK(pointer(*view.item_rect(key, 3)) && tree.current() == item && picked == std::vector<int>({item}));

    // A click on a marker collapses the node; the rows below move up
    const Rect marker = *view.expander_rect(key, session);
    PointerEvent press;
    press.type = PointerEvent::Type::Press;
    press.x = marker.center().x;
    press.y = marker.center().y;
    press.button = MouseButton::Left;
    const int updates = surface.updates;
    CHECK(view.handle_pointer(press) && !tree.is_expanded(session) && surface.updates > updates);
    CHECK(tree.current() == item && view.item_rect(key, 3).has_value() && !view.item_rect(key, 4));
    CHECK(view.handle_pointer(press) && tree.is_expanded(session));

    // A double click on a row selects and toggles it
    CHECK(pointer(*view.item_rect(key, 0), PointerEvent::Type::DoubleClick) && tree.current() == subject);
    CHECK(!tree.is_expanded(subject) && !view.item_rect(key, 3));
    CHECK(pointer(*view.item_rect(key, 0), PointerEvent::Type::DoubleClick) && tree.is_expanded(subject));

    // The keys: Down and Up between rows, Left collapses or goes up, Right expands or goes down
    press_key(view, Key::Down);
    CHECK(tree.current() == session);
    press_key(view, Key::Left);
    CHECK(!tree.is_expanded(session) && tree.current() == session);
    press_key(view, Key::Right);
    CHECK(tree.is_expanded(session) && tree.current() == session);
    press_key(view, Key::Right);
    CHECK(tree.current() == folder);
    press_key(view, Key::Down);
    press_key(view, Key::Down);
    CHECK(tree.current() == average);
    press_key(view, Key::Left);
    CHECK(tree.current() == item);
    press_key(view, Key::Up);
    CHECK(tree.current() == folder);

    // Delete asks the owner to remove the node, but not a subject
    press_key(view, Key::Delete);
    CHECK(panel.removed == std::vector<int>({folder}));
    tree.select(subject);
    KeyEvent del;
    del.key = Key::Delete;
    CHECK(!view.handle_key(del) && panel.removed.size() == 1);

    // A box of fewer rows scrolls with the wheel and keeps the selection in view
    tree.set_visible_rows(3);
    view.set_view_size(360, 1200);
    CHECK(!view.item_rect(key, 3));
    press_key(view, Key::Down);
    press_key(view, Key::Down);
    press_key(view, Key::Down);
    CHECK(tree.current() == item && view.item_rect(key, 3).has_value() && !view.item_rect(key, 0));
    WheelEvent wheel;
    const Rect box = *view.editor_rect(key);
    wheel.x = box.center().x;
    wheel.y = box.center().y;
    wheel.angle_delta_y = 120.0;
    CHECK(view.handle_wheel(wheel) && view.item_rect(key, 0).has_value());
    view.attach(nullptr);
}

void test_panel_and_golden()
{
    ProjectorsPanel panel;
    std::vector<mne::Projection> projs(2);
    projs[0].desc = "Average EEG reference";
    projs[0].active = true;
    projs[1].desc = "PCA-v1";
    FormView panelView(panel);
    panelView.set_view_size(360, 240);
    panel.set_projectors(projs);
    CHECK(click(panelView, ProjectorsPanel::field_key(1)) && panel.projectors()[1].active);

    SettingsForm form("Preprocessing");
    build_form(form);
    form.add_custom("plot", "Response");
    // The bundled typefaces, identical on every machine, measured as drawn
    const auto fonts = std::make_shared<FontLibrary>();
    const FontTextMetrics metrics(fonts);
    FormView view(form);
    view.set_text_metrics(&metrics);
    GPUFrameTarget target;
    target.pixel_width = 420;
    target.pixel_height = 560;
    const GPUFrame frame = view.frame(target);
    CHECK(frame.passes.size() == 1 && frame.passes[0].draws.size() == 1);
    // Focus a field so the golden shows a caret
    click(view, "name");
    SoftwareRenderer renderer;
    renderer.set_fonts(fonts);
    CHECK(scene_golden::matches_png(renderer.render(view.frame(target), view.resources()), GOLDEN_DIR "/form_view.png"));

    // The dark theme clears to its background
    FormView dark(form, Theme::dark());
    const Image image = renderer.render(dark.frame(target), dark.resources());
    CHECK(image.width == 420 && image.pixel(2, 2) == Theme::dark().background);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

/** A host with file dialogs that answer later, a clipboard and input methods. */
class ServiceSurface : public CountingSurface
{
public:
    bool show_file_dialog(const FileDialogRequest& request, FileDialogCallback done) override
    {
        requests.push_back(request);
        pending = std::move(done);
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

    void set_text_input(bool active, const Rect& area) override
    {
        input = active;
        caret = area;
    }

    std::vector<FileDialogRequest> requests;
    FileDialogCallback pending;
    std::string clipboard;
    bool input = false;
    Rect caret;
};

void test_host_services()
{
    SettingsForm form("Preprocessing");
    build_form(form);
    form.add_directory("folder", "Folder", "/data", "Output");
    ServiceSurface host;
    {
        FormView view(form);
        view.attach(&host);
        view.set_view_size(420, 900);

        // A Path field browses with the host's file dialog, its filter as extensions
        CHECK(view.editor_rect("file", FormView::Part::Browse).has_value());
        CHECK(!view.editor_rect("name", FormView::Part::Browse).has_value());
        CHECK(click(view, "file", FormView::Part::Browse) && host.requests.size() == 1);
        CHECK(host.requests.back().kind == FileDialogRequest::Kind::Open && host.requests.back().location == "/data/sample_audvis_raw.fif");
        CHECK(host.requests.back().filters.size() == 1 && host.requests.back().filters.front().name == "FIFF files" &&
              host.requests.back().filters.front().pattern == "fif");
        host.pending({"/data/run_02_raw.fif"});
        CHECK(form.get<std::string>("file") == "/data/run_02_raw.fif");
        host.pending({});
        CHECK(form.get<std::string>("file") == "/data/run_02_raw.fif");
        CHECK(click(view, "folder", FormView::Part::Browse) && host.requests.back().kind == FileDialogRequest::Kind::Folder);

        // Editing a text field turns input methods on at the caret; paste, copy, cut and a composition
        CHECK(click(view, "name") && host.input && host.caret.height > 0.0);
        host.clipboard = "_tsss\nnot this";
        KeyEvent paste;
        paste.key = Key::Character;
        paste.character = U'V';
        paste.modifiers = Modifier::Ctrl;
        CHECK(view.handle_key(paste) && view.edit_text() == "raw_sss_tsss");
        TextEditingEvent composing;
        composing.text = "ka";
        CHECK(view.handle_text_editing(composing));
        CHECK(view.draw().commands.size() > 0);
        type(view, "k");
        KeyEvent copy = paste;
        copy.character = U'C';
        CHECK(view.handle_key(copy) && host.clipboard == "raw_sss_tsssk");
        KeyEvent cut = paste;
        cut.character = U'X';
        CHECK(view.handle_key(cut) && view.edit_text().empty() && host.clipboard == "raw_sss_tsssk");
        press_key(view, Key::Return);
        CHECK(!host.input);
        CHECK(!view.handle_text_editing(composing));
        CHECK(click(view, "file", FormView::Part::Browse));
    }
    // An answer after the view is gone changes nothing
    host.pending({"/elsewhere.fif"});
    CHECK(form.get<std::string>("file") == "/data/run_02_raw.fif");
}

int main()
{
    test_bool_toggles();
    test_steppers();
    test_choice_cycles();
    test_segments_that_do_not_fit();
    test_text_editing();
    test_action_and_disabled();
    test_structure_and_visibility();
    test_item_list();
    test_lists_in_form_view();
    test_channel_selection_of_a_measurement();
    test_item_tree();
    test_tree_in_form_view();
    test_host_services();
    test_panel_and_golden();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All FormView tests passed\n");
    return 0;
}
