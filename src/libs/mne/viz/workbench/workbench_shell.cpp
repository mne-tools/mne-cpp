//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     workbench_shell.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the WorkbenchShell.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "workbench_shell.h"
#include "panel_dock.h"
#include <mne/viz/figures/canvas.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <format>
#include <functional>
#include <set>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

constexpr double kTopHeight = 56.0;
constexpr double kRailWidth = 44.0;
constexpr double kStripHeight = 48.0;
constexpr double kStatusHeight = 28.0;
constexpr double kBannerHeight = 40.0;
constexpr std::int64_t kToolHoldMs = 450; // A press on a tool slot held this long opens its flyout
constexpr double kToolButton = 34.0;      // A tool slot of the palette, and a panel of the rail
constexpr double kPanelHeader = 48.0;
constexpr double kSectionHeader = 40.0;
constexpr double kRowHeight = 30.0;
constexpr double kToastWidth = 384.0;
constexpr double kOverlayMargin = 40.0;
constexpr int kTooltipDelayMs = 550;
constexpr double kArrangeRoom = 40.0; // The layout button of the top bar with its gap
constexpr double kTogglesRoom = 40.0; // The toggle of the dock with its gap

#ifdef __APPLE__
constexpr bool kPaletteCommandKey = true;
#else
constexpr bool kPaletteCommandKey = false;
#endif
constexpr std::string_view kPaletteShortcut = kPaletteCommandKey ? "Cmd+K" : "Ctrl+K";

/** @return The width of the platform's palette shortcut in the title bar and on the welcome screen. */
double palette_shortcut_width(const ChromePainter& painter, const Theme& theme)
{
    return kPaletteCommandKey ? 43.0 : std::ceil(painter.text_width(theme.font(theme.caption_font_size, true), kPaletteShortcut)) + 12.0;
}

/** Draw the complete palette shortcut, using the Command symbol on macOS. */
void draw_palette_shortcut(const ChromePainter& painter, const Theme& theme, const Rect& keys)
{
    if constexpr (kPaletteCommandKey) {
        const Rect modifier{keys.x, keys.y, 20.0, keys.height};
        painter.keycap(modifier, "");
        painter.icon(Icon::Command, modifier.adjusted(4.0, 4.0, -4.0, -4.0), theme.muted_text);
        painter.keycap(Rect{keys.x + 23.0, keys.y, 20.0, keys.height}, "K");
    } else {
        painter.keycap(keys, kPaletteShortcut);
    }
}

constexpr std::array<std::string_view, 10> kLayers = {"top", "context", "banner", "rail", "dock", "side", "inspector", "strip", "status", "welcome"};

/** @return @p c in UTF-8. */
std::string utf8_of(char32_t c)
{
    std::string out;
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
    return out;
}

/** @return @p text without its last UTF-8 character. */
std::string without_last_character(std::string text)
{
    while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) {
        text.pop_back();
    }
    if (!text.empty()) {
        text.pop_back();
    }
    return text;
}

/** The colours a colour option of a tool offers: the event and annotation colours of the theme's palette. */
constexpr std::array<std::string_view, 8> kToolColors = {"#e5484d", "#f76b15", "#ffc53d", "#46a758", "#12a594", "#0090ff", "#8e4ec6", "#8b8d98"};

/** @return The colour of "#rrggbb", grey for anything else. */
Color color_of_hex(std::string_view hex)
{
    if (hex.size() < 7 || hex[0] != '#') {
        return Color{139, 141, 152};
    }
    const auto byte = [&hex](std::size_t at) {
        return static_cast<std::uint8_t>(std::strtol(std::string(hex.substr(at, 2)).c_str(), nullptr, 16));
    };
    return Color{byte(1), byte(3), byte(5)};
}

/** @return The text of a number option, as its decimals and unit say. */
std::string option_number_text(const SettingField& field, double value)
{
    const int decimals = field.kind == SettingField::Kind::Int ? 0 : std::max(0, field.decimals);
    // Without the zeros that say nothing: 10 s, 0.5 s, ×2
    std::string number = std::format("{:.{}f}", value, decimals);
    if (decimals > 0) {
        while (number.ends_with('0')) {
            number.pop_back();
        }
        if (number.ends_with('.')) {
            number.pop_back();
        }
    }
    return field.prefix + number + (field.unit.empty() ? std::string() : (field.unit.front() == ' ' ? field.unit : " " + field.unit));
}

bool starts_with(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

double ease_out(double t)
{
    const double u = 1.0 - std::clamp(t, 0.0, 1.0);
    return 1.0 - u * u * u;
}

std::string clock_text(std::int64_t ms)
{
    const std::int64_t seconds = std::max<std::int64_t>(0, ms / 1000);
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%02lld:%02lld:%02lld", static_cast<long long>(seconds / 3600), static_cast<long long>((seconds / 60) % 60),
                  static_cast<long long>(seconds % 60));
    return text.data();
}

PointerEvent translated(const PointerEvent& event, const Rect& rect)
{
    PointerEvent result = event;
    result.x -= rect.x;
    result.y -= rect.y;
    return result;
}

RenderSurfaceSize size_of(const Rect& rect, double ratio)
{
    RenderSurfaceSize size;
    size.width = static_cast<int>(std::lround(rect.width));
    size.height = static_cast<int>(std::lround(rect.height));
    const GPURect pixels = SurfaceCompositor::pixel_rect(rect, ratio);
    size.pixel_width = pixels.width;
    size.pixel_height = pixels.height;
    size.device_pixel_ratio = ratio;
    return size;
}

/** Whether a key event matches a shortcut such as "Ctrl+Shift+R" ("Ctrl" also matches Cmd). */
bool matches(const KeyEvent& event, std::string_view shortcut)
{
    if (shortcut.empty()) {
        return false;
    }
    bool ctrl = false;
    bool shift = false;
    bool alt = false;
    std::string key;
    std::size_t start = 0;
    while (start < shortcut.size()) {
        std::size_t plus = shortcut.find('+', start + 1);
        if (plus == std::string_view::npos) {
            plus = shortcut.size();
        }
        const std::string_view part = shortcut.substr(start, plus - start);
        if (part == "Ctrl" || part == "Cmd" || part == "Meta") {
            ctrl = true;
        } else if (part == "Shift") {
            shift = true;
        } else if (part == "Alt") {
            alt = true;
        } else {
            key = std::string(part);
        }
        start = plus + 1;
    }
    const bool eventCtrl = has_flag(event.modifiers, Modifier::Ctrl) || has_flag(event.modifiers, Modifier::Meta);
    if (ctrl != eventCtrl || shift != has_flag(event.modifiers, Modifier::Shift) || alt != has_flag(event.modifiers, Modifier::Alt)) {
        return false;
    }
    if (key == "Space") {
        return event.is_character(U' ');
    }
    if (key == "Enter" || key == "Return") {
        return event.key == Key::Return;
    }
    if (key == "Esc" || key == "Escape") {
        return event.key == Key::Escape;
    }
    if (key == "Delete" || key == "Del") {
        return event.key == Key::Delete;
    }
    for (const auto& [name, named] : {std::pair{"Left", Key::Left}, std::pair{"Right", Key::Right}, std::pair{"Up", Key::Up}, std::pair{"Down", Key::Down},
                                      std::pair{"Home", Key::Home}, std::pair{"End", Key::End}, std::pair{"PgUp", Key::PageUp}, std::pair{"PgDown", Key::PageDown}}) {
        if (key == name) {
            return event.key == named;
        }
    }
    if (key.size() >= 2 && key[0] == 'F' && key.find_first_not_of("0123456789", 1) == std::string::npos) {
        const int number = std::stoi(key.substr(1));
        return number >= 1 && number <= 12 && event.key == static_cast<Key>(static_cast<int>(Key::F1) + number - 1);
    }
    return key.size() == 1 && event.is_character(static_cast<char32_t>(static_cast<unsigned char>(key[0])));
}

/** @return A shortcut in portable form as people read it here: "\xE2\x8C\xA5\xE2\x8C\x98I" on macOS, "Ctrl+Alt+I" elsewhere. */
std::string shortcut_text(std::string_view shortcut)
{
#if defined(__APPLE__)
    bool ctrl = false;
    bool shift = false;
    bool alt = false;
    std::string key;
    std::size_t start = 0;
    while (start < shortcut.size()) {
        std::size_t plus = shortcut.find('+', start + 1);
        if (plus == std::string_view::npos) {
            plus = shortcut.size();
        }
        const std::string_view part = shortcut.substr(start, plus - start);
        if (part == "Ctrl" || part == "Cmd" || part == "Meta") {
            ctrl = true;
        } else if (part == "Shift") {
            shift = true;
        } else if (part == "Alt") {
            alt = true;
        } else {
            key = std::string(part);
        }
        start = plus + 1;
    }
    // In the order of macOS menus: Option, Shift, Command
    return std::string(alt ? "\xE2\x8C\xA5" : "") + (shift ? "\xE2\x87\xA7" : "") + (ctrl ? "\xE2\x8C\x98" : "") + key;
#else
    return std::string(shortcut);
#endif
}

constexpr double kTickLabelInset = 4.0; // Label right of its tick
constexpr double kTickLabelGap = 10.0;  // Between two labels

/** The label of a tick @p seconds before now in the unit of the @p step: "-45 s", "-20 min", "-2 h". */
std::string tick_offset_label(double seconds, double step)
{
    const auto whole = std::llround(seconds);
    if (step >= 3600.0) {
        return std::format("-{} h", whole / 3600);
    }
    if (step >= 60.0) {
        return std::format("-{} min", whole / 60);
    }
    return std::format("-{} s", whole);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::vector<EventStripTick> mne::viz::event_strip_ticks(const EventStripContent& strip, double width,
                                                        const std::function<double(const std::string&)>& measure)
{
    constexpr std::array<double, 13> kSteps = {1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0, 120.0, 300.0, 600.0, 900.0, 1800.0, 3600.0};
    std::vector<EventStripTick> ticks;
    const double span = strip.end - strip.start;
    if (span <= 0.0 || width <= 0.0 || !measure) {
        return ticks;
    }
    const double perSecond = width / span;
    const double back = strip.now - strip.start; // seconds from the left edge to now
    // The shortest step whose widest label fits between two ticks; the longest if none does
    double step = kSteps.back();
    const double narrowest = measure("-1 s");
    for (const double candidate : kSteps) {
        if (narrowest + kTickLabelInset + kTickLabelGap > candidate * perSecond) {
            continue;
        }
        double widest = 0.0;
        const auto count = static_cast<long long>(std::floor(back / candidate + 1e-9));
        for (long long k = 1; k <= count; ++k) {
            widest = std::max(widest, measure(tick_offset_label(static_cast<double>(k) * candidate, candidate)));
        }
        if (widest + kTickLabelInset + kTickLabelGap <= candidate * perSecond) {
            step = candidate;
            break;
        }
    }
    const auto first = static_cast<long long>(std::floor(back / step + 1e-9));
    const auto last = static_cast<long long>(std::ceil((strip.now - strip.end) / step - 1e-9));
    ticks.reserve(static_cast<std::size_t>(std::max(0LL, first - last + 1)));
    double labelEnd = -kTickLabelGap; // right edge of the last label drawn
    for (long long k = first; k >= last; --k) {
        EventStripTick tick;
        tick.offset = -static_cast<double>(k) * step;
        tick.x = (strip.now + tick.offset - strip.start) * perSecond;
        if (tick.x < -1e-9 || tick.x > width + 1e-9) {
            continue;
        }
        if (k > 0) {
            std::string label = tick_offset_label(static_cast<double>(k) * step, step);
            const double left = tick.x + kTickLabelInset;
            const double right = left + measure(label);
            if (left >= labelEnd + kTickLabelGap && right <= width) {
                tick.label = std::move(label);
                labelEnd = right;
            }
        }
        ticks.push_back(std::move(tick));
    }
    return ticks;
}

//=============================================================================================================

std::string_view mne::viz::inspector_mode_name(InspectorMode mode)
{
    switch (mode) {
        case InspectorMode::Always:
            return "always";
        case InspectorMode::Hidden:
            return "hidden";
        case InspectorMode::Automatic:
            break;
    }
    return "automatic";
}

//=============================================================================================================

std::optional<InspectorMode> mne::viz::inspector_mode_from_name(std::string_view name)
{
    for (const InspectorMode mode : {InspectorMode::Automatic, InspectorMode::Always, InspectorMode::Hidden}) {
        if (inspector_mode_name(mode) == name) {
            return mode;
        }
    }
    return std::nullopt;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

WorkbenchShell::WorkbenchShell(TileWorkspace& workspace, Theme theme)
: m_workspace(workspace)
, m_theme(std::move(theme))
, m_dock(std::make_unique<PanelDock>())
{
    m_workspace.set_theme(m_theme);
    set_child("workspace", &m_workspace);
    // The palette, the context bar and the views follow the active tool and its options
    m_tools.subscribe([this]() {
        ++m_toolsRevision;
        invalidate("rail");
        invalidate("context");
    });
    // The panels in one dock at the right: the step's panel with the application's above the inspector
    m_dock->set_default({DockGroup{{"step"}, "step", false, 1.0}, DockGroup{{"inspector"}, "inspector", false, 1.0}});
    // An option set or a button pressed acts on the focused view, which shows what it did in the options again
    m_tools.set_option_handler([this](const std::string& tool, const std::string& key, const std::optional<SettingValue>& value) {
        if (m_routingToolOption) {
            return;
        }
        ToolTarget* target = tool_target(m_workspace.layout().focused_tile());
        SettingsForm* options = m_tools.options(tool);
        if (target == nullptr || options == nullptr) {
            return;
        }
        m_routingToolOption = true;
        if (value) {
            target->tool_option_changed(tool, key, *options);
        } else {
            static_cast<void>(target->tool_action(tool, key));
        }
        m_routingToolOption = false;
    });
}

//=============================================================================================================

WorkbenchShell::~WorkbenchShell()
{
    for (auto& [key, c] : m_children) {
        if (c.client && c.client->surface() == c.surface.get()) {
            c.client->attach(nullptr);
        }
    }
}

//=============================================================================================================

std::string WorkbenchShell::shortcut_label(std::string_view shortcut)
{
    return shortcut_text(shortcut);
}

//=============================================================================================================

void WorkbenchShell::set_theme(Theme theme)
{
    m_theme = std::move(theme);
    m_workspace.set_theme(m_theme);
    invalidate_all();
}

//=============================================================================================================

void WorkbenchShell::set_callbacks(Callbacks callbacks)
{
    m_callbacks = std::move(callbacks);
}

//=============================================================================================================

void WorkbenchShell::request_update()
{
    if (RenderSurface* s = surface()) {
        s->request_update();
    }
}

//=============================================================================================================

void WorkbenchShell::invalidate(const std::string& layer)
{
    ++m_layerRevisions[layer];
    request_update();
}

//=============================================================================================================

void WorkbenchShell::invalidate_all()
{
    for (const std::string_view layer : kLayers) {
        ++m_layerRevisions[std::string(layer)];
    }
    ++m_overlayRevision;
    request_update();
}

//=============================================================================================================

void WorkbenchShell::report_command(const std::string& command)
{
    if (m_callbacks.command) {
        m_callbacks.command(command);
    }
}

//=============================================================================================================

void WorkbenchShell::set_child(const std::string& key, RenderSurfaceClient* client)
{
    Child& c = m_children[key];
    if (c.client == client) {
        return;
    }
    if (c.client) {
        m_compositor.forget(*c.client);
        if (c.client->surface() == c.surface.get()) {
            c.client->attach(nullptr);
        }
    }
    c.client = client;
    c.size = RenderSurfaceSize{};
    if (!client) {
        m_children.erase(key);
        return;
    }
    if (!c.surface) {
        c.surface = std::make_unique<EmbeddedSurface>(*this);
    }
    client->set_text_metrics(m_metrics == &m_approximateMetrics ? nullptr : m_metrics);
    client->attach(surface() ? c.surface.get() : nullptr);
}

//=============================================================================================================

void WorkbenchShell::set_identity(std::string application, std::string subject, std::string protocol)
{
    m_application = std::move(application);
    m_subject = std::move(subject);
    m_protocol = std::move(protocol);
    invalidate("top");
}

//=============================================================================================================

void WorkbenchShell::set_brand_image(std::shared_ptr<const Image> image)
{
    m_brandImage = std::move(image);
    m_brandIcon = ApplicationIcon::of(m_brandImage);
    invalidate("top");
}

//=============================================================================================================

void WorkbenchShell::set_steps(std::vector<WorkflowStep> steps)
{
    m_steps = std::move(steps);
    invalidate("top");
}

//=============================================================================================================

const std::vector<WorkflowStep>& WorkbenchShell::steps() const
{
    return m_steps;
}

//=============================================================================================================

void WorkbenchShell::set_health(std::vector<HealthIndicator> indicators)
{
    m_health = std::move(indicators);
    invalidate("top");
}

//=============================================================================================================

void WorkbenchShell::set_recording(RecordingState state, std::int64_t elapsed_ms, std::string detail)
{
    m_recording = state;
    m_elapsedMs = elapsed_ms;
    m_recordDetail = std::move(detail);
    invalidate("top");
}

//=============================================================================================================

void WorkbenchShell::set_record_enabled(bool enabled)
{
    m_recordEnabled = enabled;
    invalidate("top");
}

//=============================================================================================================

void WorkbenchShell::set_record_shown(bool shown)
{
    m_recordShown = shown;
    invalidate("top");
}

//=============================================================================================================

void WorkbenchShell::set_rail(std::vector<RailEntry> entries, std::string active)
{
    m_rail = std::move(entries);
    // The entries above the rail's foot are panels of the dock: the rail holds the tools
    bool changed = false;
    std::set<std::string> ids;
    for (const RailEntry& entry : m_rail) {
        if (entry.bottom || entry.id == "step" || entry.id == "inspector") {
            continue;
        }
        ids.insert(entry.id);
        Panel& panel = m_panels[entry.id];
        changed = changed || !panel.rail || panel.title != entry.label;
        panel.rail = true;
        panel.title = entry.label;
        panel.icon = entry.icon;
        panel.badge = entry.badge;
        if (m_dock->group_of(entry.id) < 0) {
            m_dock->add(entry.id, 0);
            changed = true;
        }
    }
    for (auto it = m_panels.begin(); it != m_panels.end();) {
        if (it->second.rail && !ids.contains(it->first)) {
            set_child("panel:" + it->first, nullptr);
            it = m_panels.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    // The entry the application names active shows its panel when that changes, as a click on it did before
    if (active != m_railActive && ids.contains(active)) {
        m_dock->show(active);
    }
    m_railActive = std::move(active);
    invalidate("rail");
    invalidate("dock");
    if (changed) {
        notify_panels();
    }
}

//=============================================================================================================

const std::vector<RailEntry>& WorkbenchShell::rail_entries() const
{
    return m_rail;
}

//=============================================================================================================

const std::string& WorkbenchShell::rail_active() const
{
    return m_railActive;
}

//=============================================================================================================

void WorkbenchShell::set_side_panel(std::string title, RenderSurfaceClient* client, bool animate)
{
    // A step chosen shows its panel in the dock, also behind another tab of its group
    if (client != nullptr && (m_focusStep || title != m_sideTitle) && m_dock->show("step")) {
        dock_changed(false);
    }
    if (client != nullptr) {
        m_focusStep = false;
    }
    m_sideTitle = std::move(title);
    m_sideRequested = client != nullptr;
    if (client) {
        m_sideClient = client;
        set_child("side", client);
    }
    update_side_target();
    if (!animate) {
        m_sideOpen = m_sideTarget;
    }
    if (!client && !animate) {
        m_sideClient = nullptr;
        set_child("side", nullptr);
    }
    invalidate("side");
    invalidate("rail");
    invalidate("dock");
}

//=============================================================================================================

void WorkbenchShell::set_inspector(std::string title, std::vector<InspectorSection> sections, bool open)
{
    m_inspectorTitle = std::move(title);
    for (auto it = m_children.begin(); it != m_children.end();) {
        if (starts_with(it->first, "section:")) {
            if (it->second.client) {
                m_compositor.forget(*it->second.client);
                if (it->second.client->surface() == it->second.surface.get()) {
                    it->second.client->attach(nullptr);
                }
            }
            it = m_children.erase(it);
        } else {
            ++it;
        }
    }
    m_sections = std::move(sections);
    for (const InspectorSection& section : m_sections) {
        if (section.client) {
            set_child("section:" + section.id, section.client);
        }
    }
    m_inspectorRequested = open;
    // New content in a closed inspector: its toggle gets a dot. Other values of the same sections are not new, nor
    // is a section's view made anew
    std::size_t content = std::hash<std::string>{}(m_inspectorTitle);
    for (const InspectorSection& section : m_sections) {
        content = content * 31U + std::hash<std::string>{}(section.id);
        content = content * 31U + std::hash<std::string>{}(section.title);
    }
    if (m_sections.empty()) {
        m_inspectorUnseen = false;
    } else if (m_inspectorClosed && content != m_inspectorContent) {
        m_inspectorUnseen = true;
    }
    m_inspectorContent = content;
    update_inspector_target();
    invalidate("inspector");
}

//=============================================================================================================

void WorkbenchShell::update_inspector_target()
{
    bool shown = m_inspectorRequested;
    if (m_inspectorMode == InspectorMode::Always) {
        shown = shown || !m_sections.empty();
    } else if (m_inspectorMode == InspectorMode::Hidden) {
        shown = false;
    }
    // The person's close wins over every mode
    if (m_inspectorClosed) {
        shown = false;
    }
    m_inspectorTarget = shown ? 1.0 : 0.0;
    // In the dock it is there or not, at once
    m_inspectorOpen = m_inspectorTarget;
    invalidate("inspector");
    invalidate("dock");
    invalidate("top");
}

//=============================================================================================================

void WorkbenchShell::set_inspector_shown(bool shown)
{
    if (shown) {
        m_inspectorClosed = false;
        m_inspectorUnseen = false;
        if (m_inspectorMode == InspectorMode::Hidden) {
            m_inspectorMode = InspectorMode::Automatic;
        }
        m_inspectorRequested = true;
    } else {
        m_inspectorClosed = true;
    }
    update_inspector_target();
}

//=============================================================================================================

void WorkbenchShell::set_inspector_mode(InspectorMode mode)
{
    m_inspectorMode = mode;
    update_inspector_target();
}

//=============================================================================================================

void WorkbenchShell::update_side_target()
{
    m_sideTarget = m_sideRequested && !m_sideCollapsed ? 1.0 : 0.0;
    m_sideOpen = m_sideTarget;
    invalidate("dock");
    invalidate("side");
    invalidate("rail");
    invalidate("top");
}

//=============================================================================================================

void WorkbenchShell::set_side_collapsed(bool collapsed)
{
    m_sideCollapsed = collapsed;
    update_side_target();
}

//=============================================================================================================

void WorkbenchShell::set_version_card(VersionCard card)
{
    m_version = std::move(card);
    if (m_version.version.empty()) {
        m_versionOpen = false;
    }
    ++m_overlayRevision;
    invalidate("top");
}

//=============================================================================================================

const VersionCard& WorkbenchShell::version_card() const
{
    return m_version;
}

//=============================================================================================================

void WorkbenchShell::set_version_popover_open(bool open)
{
    m_versionOpen = open && !m_version.version.empty();
    if (!m_versionOpen) {
        m_versionRegions.clear();
    }
    ++m_overlayRevision;
    invalidate("top");
}

//=============================================================================================================

bool WorkbenchShell::version_popover_open() const
{
    return m_versionOpen;
}

//=============================================================================================================

void WorkbenchShell::set_layout_popover_open(bool open)
{
    m_arrangeOpen = open;
    if (!open) {
        m_arrangeRegions.clear();
    }
    ++m_overlayRevision;
    invalidate("top");
}

//=============================================================================================================

bool WorkbenchShell::showing_welcome() const
{
    const TileLayout& layout = m_workspace.layout();
    return m_welcome && layout.empty() && layout.detached().empty() && layout.hidden().empty();
}

//=============================================================================================================

void WorkbenchShell::set_event_strip(EventStripContent content)
{
    if (content.keys.empty() && content.markers.empty()) {
        m_strip.reset();
    } else {
        m_strip = std::move(content);
    }
    invalidate("strip");
}

//=============================================================================================================

const EventStripContent* WorkbenchShell::event_strip() const
{
    return m_strip ? &*m_strip : nullptr;
}

//=============================================================================================================

void WorkbenchShell::set_status(std::vector<StatusItem> items)
{
    m_status = std::move(items);
    invalidate("status");
}

//=============================================================================================================

void WorkbenchShell::set_frame_status(std::vector<StatusItem> items)
{
    m_frameStatus = std::move(items);
    invalidate("status");
}

//=============================================================================================================

void WorkbenchShell::set_banners(std::vector<ShellBanner> banners)
{
    const bool resized = banners.size() != m_banners.size();
    m_banners = std::move(banners);
    if (resized) {
        // The views move by the banners' height
        invalidate_all();
    } else {
        invalidate("banner");
    }
}

//=============================================================================================================

const std::vector<ShellBanner>& WorkbenchShell::banners() const
{
    return m_banners;
}

//=============================================================================================================

std::vector<StatusItem> WorkbenchShell::status_items() const
{
    std::vector<StatusItem> items = m_status;
    items.insert(items.end(), m_frameStatus.begin(), m_frameStatus.end());
    return items;
}

//=============================================================================================================

void WorkbenchShell::show_toast(ToastMessage toast)
{
    for (ShownToast& shown : m_toasts) {
        if (shown.toast.id == toast.id) {
            shown.toast = std::move(toast);
            shown.shown_ms = m_now;
            shown.leaving = false;
            ++shown.revision;
            request_update();
            return;
        }
    }
    ShownToast shown;
    shown.toast = std::move(toast);
    shown.shown_ms = m_lastTick < 0 ? -1 : m_now;
    // Without a running clock (headless) the toast is shown at once
    shown.appear = m_lastTick < 0 ? 1.0 : 0.0;
    m_toasts.push_back(std::move(shown));
    ++m_overlayRevision;
    request_update();
}

//=============================================================================================================

void WorkbenchShell::dismiss_toast(const std::string& id)
{
    for (ShownToast& shown : m_toasts) {
        if (shown.toast.id == id) {
            shown.leaving = true;
            if (m_lastTick < 0) {
                shown.appear = 0.0;
            }
        }
    }
    std::erase_if(m_toasts, [](const ShownToast& s) {
        return s.leaving && s.appear <= 0.0;
    });
    ++m_overlayRevision;
    request_update();
}

//=============================================================================================================

std::vector<std::string> WorkbenchShell::toasts() const
{
    std::vector<std::string> ids;
    ids.reserve(m_toasts.size());
    for (const ShownToast& shown : m_toasts) {
        if (!shown.leaving) {
            ids.push_back(shown.toast.id);
        }
    }
    return ids;
}

//=============================================================================================================

std::vector<std::string> WorkbenchShell::toast_titles() const
{
    std::vector<std::string> titles;
    titles.reserve(m_toasts.size());
    for (const ShownToast& shown : m_toasts) {
        if (!shown.leaving) {
            titles.push_back(shown.toast.title);
        }
    }
    return titles;
}

//=============================================================================================================

void WorkbenchShell::set_alerts(std::vector<AlertEntry> alerts)
{
    m_alerts = std::move(alerts);
    // Highest priority first, unacknowledged before acknowledged
    std::ranges::stable_sort(m_alerts, [](const AlertEntry& a, const AlertEntry& b) {
        if (a.acknowledged != b.acknowledged) {
            return !a.acknowledged;
        }
        return static_cast<int>(a.priority) > static_cast<int>(b.priority);
    });
    ++m_overlayRevision;
    invalidate("status");
}

//=============================================================================================================

const std::vector<AlertEntry>& WorkbenchShell::alerts() const noexcept
{
    return m_alerts;
}

//=============================================================================================================

void WorkbenchShell::set_alert_centre_open(bool open)
{
    m_alertsOpen = open;
    ++m_overlayRevision;
    invalidate("status");
}

//=============================================================================================================

void WorkbenchShell::show_dialog(ConfirmationDialog dialog)
{
    m_dialog = std::move(dialog);
    m_dialogAcknowledged = false;
    m_focus = "dialog.cancel." + m_dialog->id;
    ++m_overlayRevision;
    request_update();
}

//=============================================================================================================

void WorkbenchShell::close_dialog()
{
    m_dialog.reset();
    m_focus.clear();
    ++m_overlayRevision;
    request_update();
}

//=============================================================================================================

void WorkbenchShell::open_palette()
{
    m_palette.open();
    m_keyChild.clear();
    ++m_overlayRevision;
    request_update();
    // Input methods compose into the search field, their candidates below it
    if (RenderSurface* host = surface()) {
        host->set_text_input(true, m_palette.search_rect());
    }
}

//=============================================================================================================

void WorkbenchShell::set_welcome(std::optional<WelcomeContent> content)
{
    m_welcome = std::move(content);
    invalidate("welcome");
}

//=============================================================================================================

void WorkbenchShell::set_view_size(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        invalidate_all();
    }
}

//=============================================================================================================

WorkbenchShell::Areas WorkbenchShell::areas() const
{
    Areas a;
    const double stripHeight = m_strip ? kStripHeight : 0.0;
    a.top = Rect{0.0, 0.0, m_width, kTopHeight};
    a.context = Rect{0.0, kTopHeight, m_width, m_tools.empty() ? 0.0 : context_bar_height};
    a.status = Rect{0.0, m_height - kStatusHeight, m_width, kStatusHeight};
    const double bodyTop = a.context.bottom();
    const double bodyBottom = a.status.y;
    a.rail = Rect{0.0, bodyTop, m_rail.empty() && m_tools.empty() ? 0.0 : kRailWidth, bodyBottom - bodyTop};
    // Every panel in the dock at the right: the step's panel and the inspector are the content of the groups showing them
    const double dock = dock_width();
    a.dock = Rect{m_width - dock, bodyTop, dock, bodyBottom - bodyTop};
    if (!m_dock->strip()) {
        for (const DockGroupSlot& slot : dock_slots(a.dock)) {
            if (slot.collapsed || slot.content.height < 1.0) {
                continue;
            }
            if (slot.active == "step") {
                a.side = slot.content;
            } else if (slot.active == "inspector") {
                a.inspector = slot.content;
            }
        }
    }
    a.strip = Rect{a.rail.right(), bodyBottom - stripHeight, a.dock.x - a.rail.right(), stripHeight};
    // The banners stand above the workspace, between the rail and the dock; the views move down by their height
    a.banner = Rect{a.rail.right(), bodyTop, a.dock.x - a.rail.right(), kBannerHeight * static_cast<double>(m_banners.size())};
    a.center = Rect{a.rail.right(), a.banner.bottom(), a.dock.x - a.rail.right(), a.strip.y - a.banner.bottom()};
    return a;
}

//=============================================================================================================

Rect WorkbenchShell::workspace_rect() const
{
    return areas().center;
}

//=============================================================================================================

ControlState WorkbenchShell::control_state(const std::string& id, bool enabled) const
{
    ControlState s;
    s.hovered = m_hovered == id;
    s.pressed = m_pressed == id && m_hovered == id;
    s.focused = m_focus == id;
    s.enabled = enabled;
    return s;
}

//=============================================================================================================

std::string WorkbenchShell::layer_of(const std::string& region) const
{
    for (const auto& [layer, regions] : m_layerRegions) {
        if (regions.find(region)) {
            return layer;
        }
    }
    return {};
}

//=============================================================================================================

const HitRegion* WorkbenchShell::region_at(Point p) const
{
    if (const HitRegion* r = m_overlayRegions.at(p)) {
        return r;
    }
    const Areas a = areas();
    for (const auto& [layer, rect] :
         {std::pair{"top", a.top}, std::pair{"context", a.context}, std::pair{"banner", a.banner}, std::pair{"rail", a.rail}, std::pair{"side", a.side}, std::pair{"inspector", a.inspector}, std::pair{"dock", a.dock},
          std::pair{"strip", a.strip}, std::pair{"status", a.status}, std::pair{"welcome", a.center}}) {
        if (!rect.contains(p)) {
            continue;
        }
        const auto it = m_layerRegions.find(layer);
        if (it != m_layerRegions.end()) {
            if (const HitRegion* r = it->second.at(p)) {
                return r;
            }
        }
    }
    return nullptr;
}

//=============================================================================================================

void WorkbenchShell::refresh_regions()
{
    // Drawing records the regions; only layers that changed since they were drawn are drawn again
    const Areas a = areas();
    for (const std::string_view name : kLayers) {
        const std::string layer(name);
        if (m_regionRevisions[layer] != m_layerRevisions[layer] || !m_layerRegions.contains(layer)) {
            draw_layer(layer, a);
        }
    }
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_layer(const std::string& layer, const Areas& a)
{
    m_regionRevisions[layer] = m_layerRevisions[layer];
    if (layer == "top") {
        return draw_top(a.top);
    }
    if (layer == "rail") {
        return draw_rail(a.rail);
    }
    if (layer == "context") {
        return draw_context(a.context);
    }
    if (layer == "dock") {
        return draw_dock(a.dock);
    }
    if (layer == "banner") {
        return draw_banner(a.banner);
    }
    if (layer == "side") {
        return draw_side(a.side);
    }
    if (layer == "inspector") {
        return draw_inspector(a.inspector);
    }
    if (layer == "strip") {
        return draw_strip(a.strip);
    }
    if (layer == "status") {
        return draw_status(a.status);
    }
    if (showing_welcome()) {
        return draw_welcome(a.center);
    }
    m_layerRegions["welcome"].clear();
    return DisplayList{};
}

//=============================================================================================================

std::optional<Rect> WorkbenchShell::region_rect(const std::string& id)
{
    if (m_width <= 0.0) {
        return std::nullopt;
    }
    refresh_regions();
    if (const HitRegion* r = m_overlayRegions.find(id)) {
        return r->rect;
    }
    for (const auto& [layer, regions] : m_layerRegions) {
        if (const HitRegion* r = regions.find(id)) {
            return r->rect;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

double WorkbenchShell::inspector_content_height() const
{
    double h = 0.0;
    for (const InspectorSection& section : m_sections) {
        h += kSectionHeader;
        if (section.expanded) {
            for (const InspectorRow& row : section.rows) {
                h += row.level >= 0.0 ? kRowHeight + 8.0 : kRowHeight;
            }
            h += section.client ? section.client_height : 0.0;
            h += 10.0;
        }
    }
    return h;
}

//=============================================================================================================

void WorkbenchShell::layout_children(double ratio)
{
    const Areas a = areas();
    const bool welcome = showing_welcome();
    for (auto& [key, c] : m_children) {
        c.rect = Rect{};
        if (key == "workspace") {
            c.rect = welcome ? Rect{} : a.center;
        } else if (key == "side") {
            if (a.side.width > 1.0 && a.side.height > 1.0) {
                c.rect = a.side;
            }
        }
    }
    // The application's panels shown in the dock
    if (!m_dock->strip()) {
        for (const DockGroupSlot& slot : dock_slots(a.dock)) {
            if (!slot.collapsed && slot.content.height >= 1.0) {
                if (const auto it = m_children.find("panel:" + slot.active); it != m_children.end()) {
                    it->second.rect = slot.content;
                }
            }
        }
    }
    // A section's view has a fixed layout and takes the height of its content where it tells it, so it never scrolls by
    // itself (only the inspector scrolls) and leaves no gap
    bool resized = false;
    for (InspectorSection& section : m_sections) {
        if (const double preferred = section.client != nullptr ? section.client->preferred_height(std::max(a.inspector.width, m_dock->width()) - 1.0) : 0.0;
            preferred > 0.0 && std::abs(preferred - section.client_height) > 0.25) {
            section.client_height = preferred;
            resized = true;
        }
    }
    if (resized) {
        invalidate("inspector");
    }
    if (a.inspector.width > 1.0) {
        // The scroll stays within the content as it is now: sections collapse, content shrinks, the window grows
        if (const double scroll = std::clamp(m_inspectorScroll, 0.0, std::max(0.0, inspector_content_height() - (a.inspector.height - kPanelHeader))); scroll != m_inspectorScroll) {
            m_inspectorScroll = scroll;
            invalidate("inspector");
        }
        double y = a.inspector.y + kPanelHeader - m_inspectorScroll;
        for (const InspectorSection& section : m_sections) {
            y += kSectionHeader;
            if (!section.expanded) {
                continue;
            }
            for (const InspectorRow& row : section.rows) {
                y += row.level >= 0.0 ? kRowHeight + 8.0 : kRowHeight;
            }
            if (section.client) {
                const auto it = m_children.find("section:" + section.id);
                if (it != m_children.end()) {
                    it->second.rect = Rect{a.inspector.x, y, a.inspector.width, section.client_height};
                }
                y += section.client_height;
            }
            y += 10.0;
        }
    }
    for (auto& [key, c] : m_children) {
        if (!c.client || c.rect.empty()) {
            continue;
        }
        const RenderSurfaceSize size = size_of(c.rect, ratio);
        if (size.width != c.size.width || size.height != c.size.height || size.pixel_width != c.size.pixel_width) {
            c.size = size;
            if (key == "workspace") {
                m_workspace.set_view_size(c.rect.width, c.rect.height);
            }
            c.client->resize(size);
        }
    }
}

//=============================================================================================================

std::optional<Rect> WorkbenchShell::child_rect(const std::string& key)
{
    layout_children(m_ratio);
    if (key == "inspector") {
        // Not a child: the inspector's scrolled area below its heading
        const Rect inspector = areas().inspector.adjusted(0.0, kPanelHeader, 0.0, 0.0);
        return inspector.width > 1.0 && inspector.height > 1.0 && !m_sections.empty() ? std::optional<Rect>(inspector) : std::nullopt;
    }
    const auto it = m_children.find(key);
    if (it == m_children.end() || !it->second.client || it->second.rect.empty()) {
        return std::nullopt;
    }
    Rect shown = it->second.rect;
    if (starts_with(key, "section:")) {
        const Rect inspector = areas().inspector.adjusted(0.0, kPanelHeader, 0.0, 0.0);
        const double top = std::max(shown.y, inspector.y);
        const double bottom = std::min(shown.bottom(), inspector.bottom());
        if (bottom <= top || inspector.width <= 1.0) {
            return std::nullopt;
        }
        shown = Rect{shown.x, top, shown.width, bottom - top};
    }
    return shown;
}

//=============================================================================================================

WorkbenchShell::Child* WorkbenchShell::child_at(Point p)
{
    const Areas a = areas();
    for (auto& [key, c] : m_children) {
        if (!c.client || c.rect.empty() || !c.rect.contains(p)) {
            continue;
        }
        // Inspector sections are clipped to the inspector
        if (starts_with(key, "section:") && !a.inspector.adjusted(0.0, kPanelHeader, 0.0, 0.0).contains(p)) {
            continue;
        }
        return &c;
    }
    return nullptr;
}

//=============================================================================================================

void WorkbenchShell::trigger(const std::string& command)
{
    if (starts_with(command, "tool.")) {
        // A tool of the palette, its flyout or its key: the views get it at the next frame
        m_tools.activate(command.substr(5));
        report_command(command);
        return;
    }
    if (starts_with(command, "toolflyout.")) {
        open_tool_flyout(command.substr(11));
        return;
    }
    if (starts_with(command, "toolopt.")) {
        use_tool_option(command.substr(8));
        return;
    }
    if (starts_with(command, "step.")) {
        const auto step = std::ranges::find(m_steps, command.substr(5), &WorkflowStep::id);
        if (step != m_steps.end() && step->state == WorkflowStep::State::Current && m_sideRequested) {
            // The current step again: its panel shown in the dock hides, else it shows
            if (panel_shown("step")) {
                set_side_collapsed(true);
            } else {
                show_panel("step");
            }
            report_command("arrange.side_panel");
            return;
        }
        // Another step: its panel shows in the dock, in front of the tabs of its group
        m_focusStep = true;
        if (m_sideCollapsed) {
            set_side_collapsed(false);
        }
    }
    if (starts_with(command, "rail.")) {
        const std::string id = command.substr(5);
        const auto entry = std::ranges::find(m_rail, id, &RailEntry::id);
        if (entry != m_rail.end() && !entry->bottom) {
            // A panel of the dock: it shows; the application gives it its content
            show_panel(id);
        } else if (entry != m_rail.end() && m_panels.contains(id) && panel_shown(id)) {
            // An entry at the rail's foot whose panel shows: a second click takes it out of the dock again
            remove_panel(id);
            return;
        }
    }
    if (starts_with(command, "dock.tab.")) {
        show_panel(command.substr(9));
        return;
    }
    if (starts_with(command, "dock.strip.")) {
        show_panel(command.substr(11));
        return;
    }
    if (starts_with(command, "dock.close.")) {
        // Its owner hears of it, e.g. to let go of the panel's content
        remove_panel(command.substr(11));
        report_command(command);
        return;
    }
    if (starts_with(command, "dock.group.")) {
        const int group = std::atoi(command.substr(11).c_str());
        arrange_dock([group](PanelDock& dock) { return group >= 0 && group < static_cast<int>(dock.groups().size()) && dock.set_collapsed(group, !dock.groups()[static_cast<std::size_t>(group)].collapsed); });
        return;
    }
    if (command == "panel.dock" || command == "dock.toggle") {
        arrange_dock([](PanelDock& dock) { return dock.set_strip(!dock.strip()); });
        return;
    }
    if (command == "dock.reset") {
        arrange_dock([this](PanelDock& dock) {
            const JSONObject before = dock.to_json();
            dock.reset();
            // The panels of the rail where they first were
            for (const auto& [id, panel] : m_panels) {
                if (panel.rail) {
                    dock.add(id, 0);
                }
            }
            return JSONDocument(before).to_json() != JSONDocument(dock.to_json()).to_json();
        });
        return;
    }
    if (command == "panel.side_panel" || command == "panel.inspector") {
        // The panel's toggle and its shortcut, reported as the popover's row for the owner of the layout: a panel
        // behind another tab comes to the front, a shown one hides, a hidden one shows in front
        const bool step = command == "panel.side_panel";
        const std::string panel = step ? "step" : "inspector";
        if (step && !m_sideRequested) {
            return;
        }
        if (panel_available(panel) && !panel_shown(panel)) {
            show_panel(panel);
            return;
        }
        const bool open = !panel_available(panel);
        if (step) {
            set_side_collapsed(!open);
        } else {
            set_inspector_shown(open);
        }
        report_command(step ? "arrange.side_panel" : "arrange.inspector");
        if (open && m_dock->show(panel)) {
            dock_changed(false);
        }
        return;
    }
    if (command == "palette.open") {
        open_palette();
    } else if (command == "version.open") {
        set_version_popover_open(!m_versionOpen);
    } else if (command == "version.close") {
        set_version_popover_open(false);
    } else if (command == "arrange.open") {
        set_layout_popover_open(!m_arrangeOpen);
    } else if (command == "arrange.close") {
        set_layout_popover_open(false);
    } else if (starts_with(command, "arrange.dock.")) {
        // The owner of the layout docks it (TileWorkspace::Callbacks::dock_requested), else the host
        m_workspace.request_dock(command.substr(13));
        ++m_overlayRevision;
        return;
    } else if (starts_with(command, "arrange.tile.")) {
        const std::string tile = command.substr(13);
        if (m_workspace.is_hidden(tile)) {
            m_workspace.show_tile(tile);
        } else {
            m_workspace.hide_tile(tile);
        }
        ++m_overlayRevision;
    } else if (command == "arrange.side_panel") {
        if (!m_sideRequested) {
            return;
        }
        set_side_collapsed(!m_sideCollapsed);
    } else if (command == "arrange.inspector") {
        set_inspector_shown(!inspector_shown());
    } else if (starts_with(command, "arrange.inspector_mode.")) {
        const std::optional<InspectorMode> mode = inspector_mode_from_name(command.substr(23));
        if (!mode) {
            return;
        }
        // Picking a mode decides anew when the inspector opens: a close of the person no longer holds
        m_inspectorClosed = false;
        m_inspectorUnseen = false;
        set_inspector_mode(*mode);
    } else if (command == "alerts.toggle") {
        set_alert_centre_open(!m_alertsOpen);
    } else if (starts_with(command, "inspector.toggle.")) {
        const std::string id = command.substr(17);
        for (InspectorSection& section : m_sections) {
            if (section.id == id) {
                section.expanded = !section.expanded;
            }
        }
        invalidate("inspector");
    } else if (command == "inspector.close") {
        // Closed until the person opens it again, whatever the application asks for
        set_inspector_shown(false);
    } else if (starts_with(command, "toast.close.")) {
        dismiss_toast(command.substr(12));
    } else if (starts_with(command, "toast.action.")) {
        dismiss_toast(command.substr(13));
    } else if (starts_with(command, "dialog.acknowledge.")) {
        m_dialogAcknowledged = !m_dialogAcknowledged;
        ++m_overlayRevision;
        request_update();
    } else if (starts_with(command, "dialog.confirm.") || starts_with(command, "dialog.cancel.") || starts_with(command, "dialog.alternative.")) {
        if (starts_with(command, "dialog.confirm.") && m_dialog && !m_dialog->acknowledgement.empty() && !m_dialogAcknowledged) {
            return;
        }
        // Keyboard activation passes m_focus by reference; closing the dialog clears it.
        const std::string selected = command;
        close_dialog();
        report_command(selected);
        return;
    } else if (starts_with(command, "alert.acknowledge.")) {
        const std::string id = command.substr(18);
        for (AlertEntry& alert : m_alerts) {
            if (alert.id == id) {
                alert.acknowledged = true;
            }
        }
        set_alerts(std::move(m_alerts));
    }
    report_command(command);
}

//=============================================================================================================

bool WorkbenchShell::handles(std::string_view command) const
{
    static constexpr std::array<std::string_view, 14> kCommands{"palette.open", "panel.side_panel", "panel.inspector", "panel.dock", "arrange.open", "arrange.close",
                                                                "arrange.side_panel", "arrange.inspector", "alerts.toggle", "inspector.close", "dock.toggle", "dock.reset",
                                                                "version.open", "version.close"};
    static constexpr std::array<std::string_view, 15> kPrefixes{"arrange.dock.", "arrange.tile.", "arrange.inspector_mode.", "inspector.toggle.",
                                                                "toast.close.", "toast.action.", "dialog.acknowledge.", "dialog.confirm.",
                                                                "dialog.cancel.", "dialog.alternative.", "alert.acknowledge.", "dock.tab.",
                                                                "dock.strip.", "dock.close.", "dock.group."};
    if (std::ranges::find(kCommands, command) != kCommands.end()) {
        return true;
    }
    if (std::ranges::any_of(kPrefixes, [command](std::string_view prefix) { return command.starts_with(prefix) && command.size() > prefix.size(); })) {
        return true;
    }
    return command.starts_with("rail.") && std::ranges::any_of(m_rail, [command](const RailEntry& entry) { return command.substr(5) == entry.id; });
}

//=============================================================================================================

void WorkbenchShell::attach(RenderSurface* s)
{
    RenderSurfaceClient::attach(s);
    for (auto& [key, c] : m_children) {
        if (c.client) {
            c.client->attach(s ? c.surface.get() : nullptr);
        }
    }
}

//=============================================================================================================

void WorkbenchShell::resize(const RenderSurfaceSize& size)
{
    m_ratio = size.device_pixel_ratio > 0.0 ? size.device_pixel_ratio : 1.0;
    set_view_size(size.width, size.height);
}

//=============================================================================================================

void WorkbenchShell::set_text_metrics(const TextMetrics* metrics)
{
    // Hosts pass the same metrics before every frame; only a change lays the text out again
    if ((metrics ? metrics : &m_approximateMetrics) == m_metrics) {
        return;
    }
    m_metrics = metrics ? metrics : &m_approximateMetrics;
    for (auto& [key, c] : m_children) {
        if (c.client) {
            c.client->set_text_metrics(metrics);
        }
    }
    invalidate_all();
}

//=============================================================================================================

bool WorkbenchShell::handle_pointer(const PointerEvent& event)
{
    if (m_width <= 0.0) {
        return false;
    }
    layout_children(m_ratio);
    refresh_regions();
    const Point p{event.x, event.y};
    m_pointer = p;

    // A child that took a press keeps the pointer until release
    if (!m_pointerChild.empty()) {
        const auto it = m_children.find(m_pointerChild);
        if (it != m_children.end() && it->second.client) {
            it->second.client->handle_pointer(translated(event, it->second.rect));
        }
        if (event.type == PointerEvent::Type::Release && event.buttons == MouseButtons::None) {
            m_pointerChild.clear();
        }
        return true;
    }

    // The flyout of a tool slot or the choices of a tool option
    if (m_menu.is_open()) {
        const std::uint64_t before = m_menu.revision();
        const std::string chosen = m_menu.handle_pointer(event);
        if (m_menu.revision() != before || !m_menu.is_open()) {
            ++m_overlayRevision;
            request_update();
        }
        if (!chosen.empty()) {
            const std::string owner = std::exchange(m_menuOwner, std::string());
            m_menu.close();
            if (owner == "flyout") {
                trigger(chosen);
            } else if (const std::size_t slash = owner.find('/'); slash != std::string::npos) {
                if (SettingsForm* options = m_tools.options(owner.substr(0, slash))) {
                    options->set_value(owner.substr(slash + 1), chosen);
                }
            }
            return true;
        }
        if (m_menu.is_open() || event.type != PointerEvent::Type::Move) {
            return true;
        }
    }

    // The palette and dialogs are modal
    if (m_palette.is_open() && !m_dialog) {
        const std::uint64_t before = m_palette.revision();
        const std::string chosen = m_palette.handle_pointer(event);
        if (m_palette.revision() != before) {
            ++m_overlayRevision;
            request_update();
        }
        if (!m_palette.is_open() && surface() != nullptr) {
            surface()->set_text_input(false, {});
        }
        if (!chosen.empty()) {
            trigger(chosen);
        }
        return true;
    }

    // A tab, the edge between two groups or the dock's edge dragged
    if (!m_dialog && drag_dock(event)) {
        return true;
    }
    const HitRegion* region = region_at(p);
    if (m_dialog && (!region || !starts_with(region->id, "dialog."))) {
        region = nullptr;
    }
    const std::string hovered = region ? region->id : std::string();
    if (hovered != m_hovered) {
        const std::string before = std::exchange(m_hovered, hovered);
        for (const std::string& id : {before, hovered}) {
            const std::string layer = layer_of(id);
            if (!layer.empty()) {
                invalidate(layer);
            } else if (!id.empty()) {
                ++m_overlayRevision;
                request_update();
            }
        }
        m_hoverSince = m_now;
        if (!m_tooltip.empty()) {
            m_tooltip.clear();
            ++m_overlayRevision;
            request_update();
        }
    }
    if (RenderSurface* s = surface(); s && event.type == PointerEvent::Type::Move && (region || m_dialog)) {
        s->set_cursor(region != nullptr ? region->cursor : CursorShape::Default);
    }

    switch (event.type) {
        case PointerEvent::Type::Move:
            if (!region && !m_dialog) {
                if (Child* c = child_at(p)) {
                    c->client->handle_pointer(translated(event, c->rect));
                    return true;
                }
            }
            return region != nullptr;
        case PointerEvent::Type::Press:
        case PointerEvent::Type::DoubleClick:
            if (m_alertsOpen && !(region && (starts_with(region->id, "alert.") || region->id == "alerts.toggle"))) {
                set_alert_centre_open(false);
            }
            // The panel toggles of the top bar keep the popover open: it shows what they change
            if (m_arrangeOpen && !(region && (starts_with(region->id, "arrange.") || starts_with(region->id, "panel.")))) {
                set_layout_popover_open(false);
            }
            // A button of the version popover runs its command after the popover closed
            if (m_versionOpen && !(region && (region->id == "version.open" || region->id == "version.card"))) {
                set_version_popover_open(false);
            }
            // A click elsewhere ends typing into a tool's option, which keeps what was typed
            if (!m_toolText.empty() && !(region && region->id == "toolopt." + m_toolText + ":text")) {
                const std::string editing = std::exchange(m_toolText, std::string());
                if (SettingsForm* options = m_tools.options(editing.substr(0, editing.find('/')))) {
                    options->set_value(editing.substr(editing.find('/') + 1), m_toolTextValue);
                }
                if (surface() != nullptr) {
                    surface()->set_text_input(false, {});
                }
                invalidate("context");
            }
            if (region && starts_with(region->id, "tool.") && event.button == MouseButton::Right) {
                open_tool_flyout(region->id.substr(5));
                return true;
            }
            if (region) {
                m_pressed = region->id;
                m_pressedSince = starts_with(region->id, "tool.") ? m_now : -1;
                const std::string layer = layer_of(region->id);
                if (!layer.empty()) {
                    invalidate(layer);
                }
                return true;
            }
            if (m_dialog) {
                return true;
            }
            if (Child* c = child_at(p)) {
                for (const auto& [key, child] : m_children) {
                    if (&child == c) {
                        m_pointerChild = key;
                        m_keyChild = key;
                    }
                }
                m_focus.clear();
                c->client->handle_pointer(translated(event, c->rect));
                return true;
            }
            return false;
        case PointerEvent::Type::Release: {
            const std::string pressed = std::exchange(m_pressed, std::string());
            if (!pressed.empty()) {
                const std::string layer = layer_of(pressed);
                if (!layer.empty()) {
                    invalidate(layer);
                }
                if (pressed == hovered) {
                    trigger(pressed);
                }
                return true;
            }
            return false;
        }
    }
    return false;
}

//=============================================================================================================

bool WorkbenchShell::handle_wheel(const WheelEvent& event)
{
    if (m_dialog || m_palette.is_open()) {
        return true;
    }
    layout_children(m_ratio);
    const Point p{event.x, event.y};
    const Areas a = areas();
    if (Child* c = child_at(p)) {
        WheelEvent local = event;
        local.x -= c->rect.x;
        local.y -= c->rect.y;
        if (c->client->handle_wheel(local)) {
            return true;
        }
    }
    if (a.inspector.contains(p)) {
        const double maximum = std::max(0.0, inspector_content_height() - (a.inspector.height - kPanelHeader));
        const double before = m_inspectorScroll;
        m_inspectorScroll = std::clamp(m_inspectorScroll - event.angle_delta_y / 120.0 * 48.0, 0.0, maximum);
        if (m_inspectorScroll != before) {
            invalidate("inspector");
            return true;
        }
    }
    return false;
}

//=============================================================================================================

bool WorkbenchShell::match_shortcut(const KeyEvent& event)
{
    for (const PaletteEntry& entry : m_palette.entries()) {
        if (entry.enabled && matches(event, entry.shortcut)) {
            m_palette.note_used(entry.id);
            trigger(entry.id);
            return true;
        }
    }
    return false;
}

//=============================================================================================================

bool WorkbenchShell::handle_text_editing(const TextEditingEvent& event)
{
    if (m_palette.is_open()) {
        m_palette.set_composition(event.text);
        ++m_overlayRevision;
        request_update();
        return true;
    }
    // The view that has the keys composes, e.g. a text field of a form
    if (!m_keyChild.empty()) {
        const auto it = m_children.find(m_keyChild);
        return it != m_children.end() && it->second.client && it->second.client->handle_text_editing(event);
    }
    return false;
}

//=============================================================================================================

bool WorkbenchShell::handle_key(const KeyEvent& event)
{
    refresh_regions();
    const bool command = has_flag(event.modifiers, Modifier::Ctrl) || has_flag(event.modifiers, Modifier::Meta);

    if (m_dialog) {
        if (event.key == Key::Escape) {
            trigger("dialog.cancel." + m_dialog->id);
        } else if (event.key == Key::Tab) {
            m_focus = m_overlayRegions.next_focus(m_focus, has_flag(event.modifiers, Modifier::Shift));
            ++m_overlayRevision;
            request_update();
        } else if ((event.key == Key::Return || event.is_character(U' ')) && !m_focus.empty()) {
            trigger(m_focus);
        }
        return true;
    }
    if (m_menu.is_open()) {
        const std::string chosen = m_menu.handle_key(event);
        ++m_overlayRevision;
        request_update();
        if (!chosen.empty()) {
            const std::string owner = std::exchange(m_menuOwner, std::string());
            m_menu.close();
            if (owner == "flyout") {
                trigger(chosen);
            } else if (const std::size_t slash = owner.find('/'); slash != std::string::npos) {
                if (SettingsForm* options = m_tools.options(owner.substr(0, slash))) {
                    options->set_value(owner.substr(slash + 1), chosen);
                }
            }
        }
        return true;
    }
    if (!m_toolText.empty() && handle_tool_text_key(event)) {
        return true;
    }
    if (m_palette.is_open()) {
        std::string chosen;
        if (command && event.is_character(U'V') && surface() != nullptr) {
            // Paste the first line of the clipboard into the query
            std::string text = surface()->clipboard_text();
            text = text.substr(0, text.find_first_of("\r\n"));
            m_palette.set_query(m_palette.query() + text);
        } else {
            chosen = m_palette.handle_key(event);
        }
        ++m_overlayRevision;
        request_update();
        if (!m_palette.is_open() && surface() != nullptr) {
            surface()->set_text_input(false, {});
        }
        if (!chosen.empty()) {
            trigger(chosen);
        }
        return true;
    }
    if (command && event.is_character(U'K')) {
        open_palette();
        return true;
    }
    if (matches(event, WorkbenchShell::side_panel_shortcut)) {
        trigger("panel.side_panel");
        return true;
    }
    if (matches(event, WorkbenchShell::inspector_shortcut)) {
        trigger("panel.inspector");
        return true;
    }
    if (matches(event, WorkbenchShell::dock_shortcut)) {
        trigger("panel.dock");
        return true;
    }
    if (m_alertsOpen && event.key == Key::Escape) {
        set_alert_centre_open(false);
        return true;
    }
    if (m_arrangeOpen && event.key == Key::Escape) {
        set_layout_popover_open(false);
        return true;
    }
    if (m_versionOpen && event.key == Key::Escape) {
        set_version_popover_open(false);
        return true;
    }

    // A view that was clicked has the keys until Escape
    if (!m_keyChild.empty()) {
        const auto it = m_children.find(m_keyChild);
        if (it != m_children.end() && it->second.client && it->second.client->handle_key(event)) {
            return true;
        }
        if (event.key == Key::Escape) {
            m_keyChild.clear();
            m_focus = "palette.open";
            invalidate_all();
            return true;
        }
    }
    if (match_shortcut(event)) {
        return true;
    }
    if (event.key == Key::Tab && !command) {
        const bool backward = has_flag(event.modifiers, Modifier::Shift);
        // Tab order: top bar, rail, side panel, inspector, event strip, status bar
        HitRegions all;
        for (const std::string_view layer : kLayers) {
            const auto it = m_layerRegions.find(std::string(layer));
            if (it != m_layerRegions.end()) {
                for (const HitRegion& r : it->second.regions()) {
                    all.add(r);
                }
            }
        }
        const std::string before = m_focus;
        m_focus = all.next_focus(m_focus, backward);
        for (const std::string& id : {before, m_focus}) {
            const std::string layer = layer_of(id);
            if (!layer.empty()) {
                invalidate(layer);
            }
        }
        m_keyChild.clear();
        return true;
    }
    if ((event.key == Key::Return || event.is_character(U' ')) && !m_focus.empty()) {
        trigger(m_focus);
        return true;
    }
    if (event.key == Key::Escape && !m_focus.empty()) {
        const std::string layer = layer_of(m_focus);
        m_focus.clear();
        if (!layer.empty()) {
            invalidate(layer);
        }
        return true;
    }
    // Marker keys add events
    if (m_strip && event.key == Key::Character && !command) {
        for (const MarkerKey& key : m_strip->keys) {
            if (key.key.size() == 1 && event.is_character(static_cast<char32_t>(static_cast<unsigned char>(key.key[0])))) {
                trigger("marker.add." + key.key);
                return true;
            }
        }
    }
    // A tool's key chooses it, as in an image editor; pressed again it goes on to the next tool with the key
    if (event.key == Key::Character && !command && !has_flag(event.modifiers, Modifier::Alt) && !has_flag(event.modifiers, Modifier::Shift)) {
        if (const std::string tool = m_tools.tool_for_key(event.character); !tool.empty()) {
            trigger("tool." + tool);
            return true;
        }
    }
    // Otherwise the focused tile
    return m_workspace.handle_key(event);
}

//=============================================================================================================

bool WorkbenchShell::tick(std::int64_t now_ms)
{
    const std::int64_t dt = m_lastTick < 0 ? 0 : now_ms - m_lastTick;
    m_lastTick = now_ms;
    m_now = now_ms;
    // Also without frames, e.g. headless: the views take the active tool, the panels shown their content
    sync_tools();
    request_panels();
    bool running = false;
    const double step = static_cast<double>(dt) / std::max(1, m_theme.motion_normal_ms);

    const auto approach = [&](double& value, double target) {
        if (value == target) {
            return;
        }
        value = value < target ? std::min(target, value + step) : std::max(target, value - step);
        invalidate_all();
        running = true;
    };
    approach(m_sideOpen, m_sideTarget);
    if (m_sideOpen <= 0.0 && m_sideTarget <= 0.0 && m_sideClient && !m_sideRequested) {
        m_sideClient = nullptr;
        set_child("side", nullptr);
    }
    approach(m_inspectorOpen, m_inspectorTarget);

    for (ShownToast& shown : m_toasts) {
        if (shown.shown_ms < 0) {
            shown.shown_ms = now_ms;
        }
        const double target = shown.leaving ? 0.0 : 1.0;
        if (shown.appear != target) {
            shown.appear = shown.leaving ? std::max(0.0, shown.appear - step * 1.4) : std::min(1.0, shown.appear + step);
            ++shown.revision;
            ++m_overlayRevision;
            running = true;
        }
        if (!shown.leaving && shown.toast.duration_ms > 0 && now_ms - shown.shown_ms > shown.toast.duration_ms) {
            shown.leaving = true;
            running = true;
        }
    }
    const std::size_t before = m_toasts.size();
    std::erase_if(m_toasts, [](const ShownToast& s) {
        return s.leaving && s.appear <= 0.0;
    });
    if (m_toasts.size() != before) {
        ++m_overlayRevision;
        running = true;
    }

    // A tool slot held down opens the flyout of its tools
    if (starts_with(m_pressed, "tool.") && m_pressedSince >= 0) {
        if (now_ms - m_pressedSince >= kToolHoldMs) {
            const std::string tool = m_pressed.substr(5);
            m_pressed.clear();
            m_pressedSince = -1;
            open_tool_flyout(tool);
        } else {
            running = true;
        }
    }

    // Tooltips of chrome controls after a short rest of the pointer
    if (const HitRegion* r = region_at(m_pointer); r && r->id == m_hovered && !r->tooltip.empty() && m_tooltip.empty() && !m_palette.is_open() &&
        !m_menu.is_open() && !m_dialog && now_ms - m_hoverSince > kTooltipDelayMs) {
        m_tooltip = r->tooltip;
        ++m_overlayRevision;
        running = true;
    }

    for (auto& [key, c] : m_children) {
        if (c.client && !c.rect.empty()) {
            running = c.client->tick(now_ms) || running;
        }
    }
    return running;
}

//=============================================================================================================

std::string WorkbenchShell::tooltip(double x, double y) const
{
    if (const HitRegion* r = region_at({x, y})) {
        return r->tooltip;
    }
    for (const auto& [key, c] : m_children) {
        if (c.client && !c.rect.empty() && c.rect.contains({x, y})) {
            return c.client->tooltip(x - c.rect.x, y - c.rect.y);
        }
    }
    return {};
}

//=============================================================================================================

GPUFrame WorkbenchShell::frame(const GPUFrameTarget& target)
{
    const double ratio = target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0;
    m_ratio = ratio;
    if (m_width <= 0.0 || m_height <= 0.0) {
        set_view_size(target.pixel_width / ratio, target.pixel_height / ratio);
    }
    layout_children(ratio);
    sync_tools();
    const Areas a = areas();
    const bool welcome = showing_welcome();

    m_compositor.begin(target, m_theme.background);
    const auto layer = [this](const std::string& key, const Rect& rect, const std::function<DisplayList()>& draw) {
        if (rect.width >= 1.0 && rect.height >= 1.0) {
            m_compositor.add_layer(key, rect, m_layerRevisions[key], draw);
        }
    };
    layer("top", a.top, [&]() {
        return draw_layer("top", a);
    });
    layer("context", a.context, [&]() {
        return draw_layer("context", a);
    });
    layer("banner", a.banner, [&]() {
        return draw_layer("banner", a);
    });
    layer("rail", a.rail, [&]() {
        return draw_layer("rail", a);
    });
    layer("dock", a.dock, [&]() {
        return draw_layer("dock", a);
    });
    layer("side", a.side, [&]() {
        return draw_layer("side", a);
    });
    layer("inspector", a.inspector, [&]() {
        return draw_layer("inspector", a);
    });
    layer("strip", a.strip, [&]() {
        return draw_layer("strip", a);
    });
    layer("status", a.status, [&]() {
        return draw_layer("status", a);
    });
    if (welcome) {
        layer("welcome", a.center, [&]() {
            return draw_layer("welcome", a);
        });
    }
    for (auto& [key, c] : m_children) {
        if (!c.client || c.rect.empty()) {
            continue;
        }
        if (starts_with(key, "section:")) {
            // Clipped to the inspector below its header: a section taller than what is left of it shows its top
            const Rect visible = a.inspector.adjusted(0.0, kPanelHeader, 0.0, 0.0);
            if (visible.width >= 1.0 && c.rect.bottom() > visible.y && c.rect.y < visible.bottom()) {
                m_compositor.add_client(*c.client, c.rect, visible);
            }
            continue;
        }
        m_compositor.add_client(*c.client, c.rect);
    }

    // Overlays
    m_overlayRegions.clear();
    const Rect window{0.0, 0.0, m_width, m_height};
    for (std::size_t i = 0; i < m_toasts.size(); ++i) {
        const ShownToast& shown = m_toasts[i];
        const Rect card = toast_rect(i);
        const double slide = (1.0 - ease_out(shown.appear)) * 28.0;
        const Rect moved{card.x + slide, card.y, card.width, card.height};
        const Rect layerRect = moved.adjusted(-kOverlayMargin, -kOverlayMargin, kOverlayMargin, kOverlayMargin);
        m_overlayRegions.add(HitRegion{moved, "toast.body." + shown.toast.id, {}, false});
        if (!shown.toast.action_label.empty()) {
            const double w = std::ceil(m_metrics->advance(m_theme.font(m_theme.label_font_size, true), shown.toast.action_label) + 2.0 * m_theme.space(3));
            m_overlayRegions.add(HitRegion{Rect{moved.x + 48.0, moved.bottom() - 38.0, w, 26.0}, "toast.action." + shown.toast.id, {}, true});
        }
        m_overlayRegions.add(HitRegion{Rect{moved.right() - 34.0, moved.y + 10.0, 24.0, 24.0}, "toast.close." + shown.toast.id, "Dismiss", true});
        m_compositor.add_layer("toast:" + shown.toast.id, layerRect, shown.revision * 1000 + m_overlayRevision, [&, layerRect, moved]() {
            return draw_toast(shown, layerRect, moved);
        });
    }
    if (m_alertsOpen) {
        const Rect card = alerts_rect();
        const Rect layerRect = card.adjusted(-kOverlayMargin, -kOverlayMargin, kOverlayMargin, kOverlayMargin);
        m_compositor.add_layer("alerts", layerRect, m_overlayRevision, [&, layerRect, card]() {
            return draw_alerts(layerRect, card);
        });
        for (const HitRegion& region : m_alertRegions.regions()) {
            m_overlayRegions.add(region);
        }
    } else {
        m_compositor.forget_layer("alerts");
    }
    if (m_arrangeOpen) {
        const Rect card = arrange_rect();
        const Rect layerRect = card.adjusted(-kOverlayMargin, -kOverlayMargin, kOverlayMargin, kOverlayMargin);
        // Drawn again when what it shows changes, also by commands that did not go through the popover
        std::string shown = std::format("{}|{}|{}|{}|{}|{}|{}|{}|{}|{}", m_overlayRevision, m_layerRevisions["top"], m_sideRequested, m_sideCollapsed, m_sideTitle,
                                        m_inspectorTarget, static_cast<int>(m_inspectorMode), m_inspectorTitle, m_sections.size(), m_inspectorClosed);
        for (const std::string& id : m_workspace.tile_ids()) {
            shown += id + (m_workspace.is_hidden(id) ? "-" : "+");
        }
        m_compositor.add_layer("arrange", layerRect, std::hash<std::string>{}(shown), [&, layerRect, card]() {
            return draw_arrange(layerRect, card);
        });
        for (const HitRegion& region : m_arrangeRegions.regions()) {
            m_overlayRegions.add(region);
        }
    } else {
        m_compositor.forget_layer("arrange");
    }
    if (m_versionOpen) {
        const Rect card = version_rect();
        const Rect layerRect = card.adjusted(-kOverlayMargin, -kOverlayMargin, kOverlayMargin, kOverlayMargin);
        m_compositor.add_layer("version", layerRect, m_overlayRevision * 1000 + m_layerRevisions["top"], [&, layerRect, card]() {
            return draw_version(layerRect, card);
        });
        for (const HitRegion& region : m_versionRegions.regions()) {
            m_overlayRegions.add(region);
        }
    } else {
        m_compositor.forget_layer("version");
    }
    if (m_palette.is_open()) {
        m_compositor.add_fill(window, with_alpha(m_theme.scrim, static_cast<std::uint8_t>(m_theme.scrim.a * 3 / 4)));
        const Rect card = m_palette.layout(window);
        const Rect layerRect = card.adjusted(-kOverlayMargin - 8.0, -kOverlayMargin, kOverlayMargin + 8.0, kOverlayMargin + 16.0);
        m_compositor.add_layer("palette", layerRect, m_palette.revision() + m_overlayRevision * 1000, [&, layerRect]() {
            return m_palette.draw(layerRect, m_theme, *m_metrics);
        });
    }
    if (m_dialog) {
        m_compositor.add_fill(window, m_theme.scrim);
        const Rect card = dialog_rect();
        const Rect layerRect = card.adjusted(-kOverlayMargin - 8.0, -kOverlayMargin, kOverlayMargin + 8.0, kOverlayMargin + 16.0);
        m_compositor.add_layer("dialog", layerRect, m_overlayRevision, [&, layerRect, card]() {
            return draw_dialog(layerRect, card);
        });
        for (const HitRegion& region : m_dialogRegions.regions()) {
            m_overlayRegions.add(region);
        }
    }
    if (m_menu.is_open()) {
        m_compositor.add_layer("toolmenu", m_menu.layer_rect(), m_menu.revision() + m_overlayRevision * 1000, [this]() {
            return m_menu.draw(m_theme, *m_metrics);
        });
    } else {
        m_compositor.forget_layer("toolmenu");
    }
    if (!m_tooltip.empty()) {
        const Font font = m_theme.font(m_theme.caption_font_size + 0.5);
        const double w = std::min(320.0, m_metrics->advance(font, m_tooltip) + 20.0);
        Rect tip{m_pointer.x + 12.0, m_pointer.y + 20.0, w, 26.0};
        tip.x = std::min(tip.x, m_width - w - 8.0);
        if (tip.bottom() > m_height - 4.0) {
            tip.y = m_pointer.y - 34.0;
        }
        const Rect layerRect = tip.adjusted(-12.0, -12.0, 12.0, 12.0);
        m_compositor.add_layer("tooltip", layerRect, m_overlayRevision, [&, layerRect]() {
            return draw_tooltip(layerRect, m_tooltip);
        });
    }
    return m_compositor.finish();
}

//=============================================================================================================

const GPUResources& WorkbenchShell::resources() const
{
    return m_compositor.resources();
}

//=============================================================================================================
// Drawing of the chrome
//=============================================================================================================

DisplayList WorkbenchShell::draw_top(const Rect& r)
{
    HitRegions& regions = m_layerRegions["top"];
    regions.clear();
    const Theme& t = m_theme;
    Canvas canvas(std::max(1.0, r.width), std::max(1.0, r.height), t.chrome);
    canvas.set_antialiasing(true);
    canvas.translate(-r.x, -r.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.draw_line({r.x, r.bottom() - 0.5}, {r.right(), r.bottom() - 0.5});
    const double cy = r.center().y;

    // Brand: a rounded tile in MNE blue with the ice wave, and the application's name
    double x = r.x + 16.0;
    const Rect mark{x, cy - brand_mark_size / 2.0, brand_mark_size, brand_mark_size};
    if (m_brandImage) {
        // The application's icon as a rounded square, its own frame along the outline
        painter.application_icon(mark, m_brandIcon);
    } else {
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::linear_gradient({mark.x, mark.y}, {mark.right(), mark.bottom()}, {{0.0, Color{20, 104, 196}}, {1.0, Color{1, 60, 135}}}));
        canvas.draw_rounded_rect(mark, 8.0, 8.0);
        Pen wave{t.ice, 2.0};
        wave.cap = LineCap::Round;
        canvas.set_pen(wave);
        canvas.set_brush(Brush{});
        const double w = mark.width - 10.0;
        const std::array<Point, 7> curve = {Point{mark.x + 5.0, mark.center().y + 1.0}, Point{mark.x + 5.0 + w * 0.16, mark.center().y - 7.0},
                                            Point{mark.x + 5.0 + w * 0.34, mark.center().y - 7.0}, Point{mark.x + 5.0 + w * 0.5, mark.center().y + 1.0},
                                            Point{mark.x + 5.0 + w * 0.66, mark.center().y + 9.0}, Point{mark.x + 5.0 + w * 0.84, mark.center().y + 9.0},
                                            Point{mark.x + 5.0 + w, mark.center().y + 1.0}};
        canvas.draw_bezier(curve);
        Pen lime{t.lime, 2.0};
        lime.cap = LineCap::Round;
        canvas.set_pen(lime);
        canvas.draw_line({mark.x + 7.0, mark.bottom() - 7.0}, {mark.x + 12.0, mark.bottom() - 7.0});
    }
    x = mark.right() + 10.0;
    const Font brandFont = t.font(t.title_font_size, true);
    const double brandWidth = painter.text_width(brandFont, m_application) + 1.0;
    painter.text(Rect{x, r.y, brandWidth, r.height}, m_application, brandFont, t.text);
    x += brandWidth + 18.0;
    // The version and the channel's badge, a button that opens the version popover
    m_versionButton = Rect{};
    if (!m_version.version.empty()) {
        const Font versionFont = t.font(t.font_size);
        const double versionWidth = painter.text_width(versionFont, m_version.version) + 1.0;
        const double badgeWidth = m_version.channel.empty() ? 0.0 : painter.chip_width(m_version.channel);
        const Rect button{x - 18.0 + 6.0, cy - 15.0, 10.0 + versionWidth + (badgeWidth > 0.0 ? 8.0 + badgeWidth : 0.0) + 6.0, 30.0};
        const ControlState s = control_state("version.open");
        if (s.hovered || m_versionOpen) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(m_versionOpen ? t.pressed : t.hover));
            canvas.draw_rounded_rect(button, t.radius_medium, t.radius_medium);
        }
        painter.text(Rect{button.x + 6.0, button.y, versionWidth, button.height}, m_version.version, versionFont, t.muted_text);
        if (badgeWidth > 0.0) {
            painter.chip(Rect{button.x + 6.0 + versionWidth + 8.0, cy - 11.0, badgeWidth, 22.0}, m_version.channel, m_version.channel_severity);
        }
        if (s.focused) {
            painter.focus_ring(button, t.radius_medium);
        }
        regions.add(HitRegion{button, "version.open", "Version, build and links", true});
        m_versionButton = button;
        x = button.right() + 18.0;
    }

    // Room the identity and the stepper need on the left
    double stepsWidth = 0.0;
    for (std::size_t i = 0; i < m_steps.size(); ++i) {
        const bool current = m_steps[i].state == WorkflowStep::State::Current;
        stepsWidth += 22.0 + 8.0 + painter.text_width(t.font(t.font_size, current), m_steps[i].label) + 12.0 + (i + 1 < m_steps.size() ? 28.0 : 0.0);
    }
    double identityWidth = 0.0;
    if (!m_subject.empty()) {
        identityWidth = std::min(230.0, std::max(painter.text_width(t.font(t.font_size, true), m_subject), painter.text_width(t.font(t.caption_font_size + 0.5), m_protocol)) + 30.0) + 22.0;
    }
    const double needed = x + identityWidth + stepsWidth + 24.0;

    // Right side first: Record control, health chips, search
    double right = r.right() - 16.0;
    if (m_recordShown) {
        const Font timeFont = t.mono_font(t.font_size + 1.0);
        const Font labelFont = t.font(t.label_font_size, true);
        switch (m_recording) {
            case RecordingState::Idle: {
                const double w = 124.0;
                const Rect button{right - w, cy - 17.0, w, 34.0};
                const ControlState s = control_state("record.toggle", m_recordEnabled);
                if (!m_recordEnabled) {
                    canvas.save();
                    canvas.set_opacity(0.45);
                }
                const Color fill = s.pressed && s.enabled ? blend_over(t.surface, t.pressed) : (s.hovered && s.enabled ? blend_over(t.surface, t.hover) : t.surface);
                canvas.set_pen(Pen{s.hovered ? t.recording : t.field_border, 1.0});
                canvas.set_brush(Brush::solid(fill));
                canvas.draw_rounded_rect(button.adjusted(0.5, 0.5, -0.5, -0.5), 17.0, 17.0);
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(t.recording));
                canvas.draw_ellipse({button.x + 22.0, cy}, 6.0, 6.0);
                painter.text(Rect{button.x + 36.0, button.y, w - 44.0, button.height}, "Record", labelFont, t.text);
                if (s.focused) {
                    painter.focus_ring(button, 17.0);
                }
                if (!m_recordEnabled) {
                    canvas.restore();
                }
                regions.add(HitRegion{button, m_recordEnabled ? "record.toggle" : "record.unavailable",
                                      m_recordEnabled ? "Start recording" : "Choose a setup and devices first", m_recordEnabled});
                right = button.x - 14.0;
                break;
            }
            case RecordingState::Armed: {
                const double w = 168.0;
                const Rect button{right - w, cy - 17.0, w, 34.0};
                const Color amber = t.alarm_medium;
                canvas.set_pen(Pen{amber, 1.5});
                canvas.set_brush(Brush::solid(with_alpha(amber, t.is_dark ? 40 : 30)));
                canvas.draw_rounded_rect(button.adjusted(0.75, 0.75, -0.75, -0.75), 17.0, 17.0);
                canvas.set_pen(Pen{amber, 2.0});
                canvas.set_brush(Brush{});
                canvas.draw_ellipse({button.x + 22.0, cy}, 6.0, 6.0);
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(amber));
                canvas.draw_ellipse({button.x + 22.0, cy}, 2.5, 2.5);
                painter.text(Rect{button.x + 36.0, button.y, w - 44.0, button.height}, m_recordDetail.empty() ? "Armed" : m_recordDetail, labelFont,
                             t.is_dark ? t.alarm_medium : t.warning);
                regions.add(HitRegion{button, "record.toggle", "Armed: recording starts with the trigger", true});
                if (control_state("record.toggle").focused) {
                    painter.focus_ring(button, 17.0);
                }
                right = button.x - 14.0;
                break;
            }
            case RecordingState::Recording:
            case RecordingState::Paused: {
                const bool paused = m_recording == RecordingState::Paused;
                const std::string time = clock_text(m_elapsedMs);
                const double timeWidth = painter.text_width(timeFont, time);
                const double w = 30.0 + 34.0 + timeWidth + 16.0 + 40.0;
                const Rect pill{right - w, cy - 18.0, w, 36.0};
                const Color base = paused ? t.alarm_medium : t.recording;
                const Color ink = paused ? t.alarm_medium_text : Color{255, 255, 255};
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(base));
                canvas.draw_rounded_rect(pill, 18.0, 18.0);
                // Left part: the state and the time; right part: stop
                const Rect main{pill.x, pill.y, w - 40.0, pill.height};
                const Rect stop{pill.right() - 40.0, pill.y, 40.0, pill.height};
                const ControlState ms = control_state("record.toggle");
                const ControlState ss = control_state("record.stop");
                if (ms.hovered) {
                    canvas.set_brush(Brush::solid(with_alpha(Color::black(), 26)));
                    canvas.draw_rounded_rect(main.adjusted(3.0, 3.0, 0.0, -3.0), 15.0, 15.0);
                }
                if (ss.hovered) {
                    canvas.set_brush(Brush::solid(with_alpha(Color::black(), 26)));
                    canvas.draw_rounded_rect(stop.adjusted(1.0, 3.0, -3.0, -3.0), 15.0, 15.0);
                }
                if (paused) {
                    painter.icon(Icon::Pause, Rect{pill.x + 13.0, cy - 8.0, 16.0, 16.0}, ink);
                } else {
                    canvas.set_brush(Brush::solid(with_alpha(ink, 70)));
                    canvas.draw_ellipse({pill.x + 21.0, cy}, 8.0, 8.0);
                    canvas.set_brush(Brush::solid(ink));
                    canvas.draw_ellipse({pill.x + 21.0, cy}, 4.5, 4.5);
                }
                painter.text(Rect{pill.x + 34.0, pill.y, 30.0, pill.height}, paused ? "PAUSE" : "REC", t.font(t.caption_font_size, true), ink);
                painter.text(Rect{pill.x + 64.0, pill.y, timeWidth + 2.0, pill.height}, time, timeFont, ink);
                canvas.set_pen(Pen{with_alpha(ink, 90), 1.0});
                canvas.draw_line({stop.x + 0.5, pill.y + 9.0}, {stop.x + 0.5, pill.bottom() - 9.0});
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(ink));
                canvas.draw_rounded_rect(Rect{stop.center().x - 6.0, cy - 6.0, 12.0, 12.0}, 2.5, 2.5);
                regions.add(HitRegion{main, "record.toggle", paused ? "Resume recording" : "Pause recording", true});
                regions.add(HitRegion{stop, "record.stop", "Stop recording", true});
                if (ms.focused) {
                    painter.focus_ring(main, 18.0);
                }
                if (ss.focused) {
                    painter.focus_ring(stop, 18.0);
                }
                right = pill.x - 14.0;
                break;
            }
        }
    }

    // The layout button has room unless the current step would lose its place in the stepper
    double currentEnd = x + identityWidth;
    for (const WorkflowStep& step : m_steps) {
        const bool current = step.state == WorkflowStep::State::Current;
        currentEnd += 22.0 + 8.0 + painter.text_width(t.font(t.font_size, current), step.label);
        if (current) {
            break;
        }
        currentEnd += 24.0;
    }
    // The panel toggles stay longer than the layout button: they bring back a closed panel in one click
    const double togglesRoom = currentEnd + kTogglesRoom + 12.0 <= right ? kTogglesRoom : 0.0;
    const double arrangeRoom = togglesRoom > 0.0 && currentEnd + kTogglesRoom + kArrangeRoom + 12.0 <= right ? kArrangeRoom : 0.0;

    // Health chips, from the right; the ones that do not fit are left out
    {
        const Font labelFont = t.font(t.caption_font_size + 0.5, true);
        for (auto it = m_health.rbegin(); it != m_health.rend(); ++it) {
            const bool numeric = !it->value.empty() && std::isdigit(static_cast<unsigned char>(it->value.front())) != 0;
            const Font valueFont = numeric ? t.mono_font(t.caption_font_size + 0.5) : t.font(t.caption_font_size + 0.5);
            const double w = std::ceil(painter.text_width(labelFont, it->label) + painter.text_width(valueFont, it->value) + 46.0);
            if (right - w - 84.0 - arrangeRoom - togglesRoom < needed) {
                break;
            }
            const Rect chip{right - w, cy - 14.0, w, 28.0};
            const std::string id = "health." + it->id;
            const ControlState s = control_state(id);
            const Color color = severity_color(t, it->severity);
            const bool alarm = it->severity == StatusSeverity::AlarmHigh || it->severity == StatusSeverity::AlarmMedium || it->severity == StatusSeverity::Negative ||
                it->severity == StatusSeverity::Warning;
            canvas.set_pen(Pen{alarm ? with_alpha(color, 120) : t.border, 1.0});
            canvas.set_brush(Brush::solid(alarm ? with_alpha(color, t.is_dark ? 36 : 24) : (s.hovered ? blend_over(t.surface_sunken, t.hover) : t.surface_sunken)));
            canvas.draw_rounded_rect(chip.adjusted(0.5, 0.5, -0.5, -0.5), 14.0, 14.0);
            painter.status_mark({chip.x + 15.0, cy}, 8.0, it->severity);
            const double lw = painter.text_width(labelFont, it->label) + 1.0;
            painter.text(Rect{chip.x + 26.0, chip.y, lw, chip.height}, it->label, labelFont, t.muted_text);
            painter.text(Rect{chip.x + 26.0 + lw + 6.0, chip.y, chip.right() - chip.x - 32.0 - lw - 6.0, chip.height}, it->value, valueFont,
                         alarm ? (t.is_dark ? color : (it->severity == StatusSeverity::AlarmMedium ? t.warning : color)) : t.text);
            if (s.focused) {
                painter.focus_ring(chip, 14.0);
            }
            regions.add(HitRegion{chip, id, it->tooltip.empty() ? it->label + ": " + it->value : it->tooltip, true});
            right = chip.x - 8.0;
        }
    }

    // The toggle of the dock at the right: open with its panels, or collapsed to the strip of their icons; a dot tells
    // that the inspector got new content while the person keeps it closed
    if (togglesRoom > 0.0) {
        const Rect dockButton{right - 32.0, cy - 16.0, 32.0, 32.0};
        ControlState s = control_state("panel.dock", !dock_panels().empty());
        s.active = !m_dock->strip() && !dock_panels().empty();
        painter.icon_button(dockButton, Icon::PanelRight, s);
        if (m_inspectorUnseen && m_inspectorTarget <= 0.0) {
            canvas.set_pen(Pen{t.chrome, 2.0});
            canvas.set_brush(Brush::solid(t.accent));
            canvas.draw_ellipse({dockButton.right() - 7.0, dockButton.y + 7.0}, 4.0, 4.0);
        }
        std::string dockTip = std::format("{} the panels ({})", s.active ? "Collapse" : "Open", shortcut_text(dock_shortcut));
        if (m_inspectorUnseen && m_inspectorTarget <= 0.0) {
            dockTip += std::format(" \xC2\xB7 the inspector has new content ({})", shortcut_text(inspector_shortcut));
        }
        regions.add(HitRegion{dockButton, "panel.dock", dockTip, !dock_panels().empty()});
        right = dockButton.x - 8.0;
    }

    // The layout button keeps its room before the stepper: hidden views and panels can always be shown again
    m_arrangeButton = Rect{};
    if (arrangeRoom > 0.0) {
        const Rect button{right - 32.0, cy - 16.0, 32.0, 32.0};
        ControlState s = control_state("arrange.open");
        s.active = m_arrangeOpen;
        const bool hidden = !m_workspace.layout().hidden().empty();
        painter.icon_button(button, Icon::Panels, s);
        if (hidden) {
            // A dot tells that views are hidden
            canvas.set_pen(Pen{t.chrome, 2.0});
            canvas.set_brush(Brush::solid(t.accent));
            canvas.draw_ellipse({button.right() - 7.0, button.y + 7.0}, 4.0, 4.0);
        }
        m_arrangeButton = button;
        regions.add(HitRegion{button, "arrange.open", hidden ? "Layout: some views are hidden" : "Layout: show or hide views and panels", true});
        right = button.x - 8.0;
    }

    // Command search: a field when there is room, otherwise a button with the shortcut that, like the layout button,
    // gives way only when the current step would lose its place (the stepper compacts first)
    {
        const double keyWidth = palette_shortcut_width(painter, t);
        const double compactWidth = 34.0 + keyWidth + 8.0;
        const bool full = right - 212.0 - 18.0 > needed;
        const bool showKeys = full || right - compactWidth - 18.0 > currentEnd;
        const double w = full ? 212.0 : (showKeys ? compactWidth : 36.0);
        if (full || right - w - 18.0 > currentEnd) {
            const Rect field{right - w - 6.0, cy - 16.0, w, 32.0};
            const ControlState s = control_state("palette.open");
            canvas.set_pen(Pen{s.hovered ? t.border_strong : t.border, 1.0});
            canvas.set_brush(Brush::solid(s.hovered ? blend_over(t.surface_sunken, t.hover) : t.surface_sunken));
            canvas.draw_rounded_rect(field.adjusted(0.5, 0.5, -0.5, -0.5), t.radius_medium + 2.0, t.radius_medium + 2.0);
            painter.icon(Icon::Search, Rect{field.x + 10.0, cy - 7.5, 15.0, 15.0}, t.muted_text);
            if (full) {
                painter.text(Rect{field.x + 32.0, field.y, w - keyWidth - 48.0, field.height}, "Search commands", t.font(t.font_size), t.subtle_text);
            }
            if (showKeys) {
                draw_palette_shortcut(painter, t, Rect{field.right() - 8.0 - keyWidth, cy - 10.0, keyWidth, 20.0});
            }
            if (s.focused) {
                painter.focus_ring(field, t.radius_medium + 2.0);
            }
            regions.add(HitRegion{field, "palette.open", std::format("{} ({})", full ? "Command palette" : "Search commands", kPaletteShortcut), true});
            right = field.x - 12.0;
        }
    }

    // Session identity
    if (!m_subject.empty()) {
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({x - 9.5, cy - 14.0}, {x - 9.5, cy + 14.0});
        const Font subjectFont = t.font(t.font_size, true);
        const Font protocolFont = t.font(t.caption_font_size + 0.5);
        const double w = std::min(230.0, std::max(painter.text_width(subjectFont, m_subject), painter.text_width(protocolFont, m_protocol)) + 30.0);
        const Rect identity{x, cy - 18.0, w, 36.0};
        const ControlState s = control_state("session.identity");
        if (s.hovered) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.hover));
            canvas.draw_rounded_rect(identity.adjusted(-6.0, 0.0, 6.0, 0.0), t.radius_medium, t.radius_medium);
        }
        painter.icon(Icon::User, Rect{identity.x, cy - 15.0, 14.0, 14.0}, t.muted_text);
        painter.text(Rect{identity.x + 20.0, cy - 17.0, w - 20.0, 18.0}, m_subject, subjectFont, t.text);
        painter.icon(Icon::Protocol, Rect{identity.x, cy + 2.0, 14.0, 14.0}, t.subtle_text);
        painter.text(Rect{identity.x + 20.0, cy + 1.0, w - 20.0, 16.0}, m_protocol, protocolFont, t.muted_text);
        if (s.focused) {
            painter.focus_ring(identity.adjusted(-6.0, 0.0, 6.0, 0.0), t.radius_medium);
        }
        regions.add(HitRegion{identity, "session.identity", "Subject and protocol", true});
        x = identity.right() + 22.0;
    }

    // Workflow stepper
    if (!m_steps.empty() && x < right - 100.0) {
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({x - 11.5, cy - 14.0}, {x - 11.5, cy + 14.0});
        const Font currentFont = t.font(t.font_size, true);
        const Font stepFont = t.font(t.font_size);
        // Shorter connectors when the steps do not fit as they are; when they do not fit so either, the steps farthest
        // from the current one lose their labels, until all fit: every step stays a target, named by its tooltip
        const bool compact = x + stepsWidth > right;
        const double connector = compact ? 8.0 : 16.0;
        const double after = compact ? 8.0 : 12.0;
        const std::size_t count = m_steps.size();
        std::vector<double> labelWidths(count);
        std::vector<bool> labelled(count, true);
        std::size_t currentIndex = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const bool current = m_steps[i].state == WorkflowStep::State::Current;
            labelWidths[i] = painter.text_width(current ? currentFont : stepFont, m_steps[i].label) + 1.0;
            currentIndex = current ? i : currentIndex;
        }
        const auto total = [&]() {
            double width = 0.0;
            for (std::size_t i = 0; i < count; ++i) {
                width += (labelled[i] ? 30.0 + labelWidths[i] : 22.0) + after + (i + 1 < count ? connector + after : 0.0);
            }
            return width;
        };
        for (std::size_t distance = count; distance > 0 && x + total() > right; --distance) {
            for (const std::size_t i : {currentIndex + distance, currentIndex >= distance ? currentIndex - distance : count}) {
                if (i < count) {
                    labelled[i] = false;
                }
            }
        }
        for (std::size_t i = 0; i < count; ++i) {
            const WorkflowStep& step = m_steps[i];
            const bool current = step.state == WorkflowStep::State::Current;
            const double labelWidth = labelled[i] ? labelWidths[i] : 0.0;
            const double w = labelled[i] ? 22.0 + 8.0 + labelWidth : 22.0;
            if (x + w > right) {
                break;
            }
            const std::string id = "step." + step.id;
            const Rect cell{x - 6.0, cy - 16.0, w + 12.0, 32.0};
            const ControlState s = control_state(id);
            if (s.hovered && !current) {
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(t.hover));
                canvas.draw_rounded_rect(cell, 16.0, 16.0);
            }
            if (current) {
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(t.accent_subtle));
                canvas.draw_rounded_rect(cell, 16.0, 16.0);
            }
            const Point c{x + 11.0, cy};
            const std::string number = std::to_string(i + 1);
            switch (step.state) {
                case WorkflowStep::State::Done:
                    canvas.set_pen(Pen::none());
                    canvas.set_brush(Brush::solid(t.is_dark ? t.lime : t.positive));
                    canvas.draw_ellipse(c, 10.0, 10.0);
                    painter.icon(Icon::Check, Rect{c.x - 6.5, c.y - 6.5, 13.0, 13.0}, t.is_dark ? Color{14, 30, 8} : Color::white());
                    break;
                case WorkflowStep::State::Current:
                    canvas.set_pen(Pen::none());
                    canvas.set_brush(Brush::solid(t.accent));
                    canvas.draw_ellipse(c, 10.0, 10.0);
                    painter.text(Rect{c.x - 10.0, c.y - 10.0, 20.0, 20.0}, number, t.font(t.caption_font_size, true), t.accent_text, Align::Center);
                    break;
                case WorkflowStep::State::Upcoming:
                    canvas.set_pen(Pen{t.field_border, 1.5});
                    canvas.set_brush(Brush::solid(t.surface));
                    canvas.draw_ellipse(c, 9.25, 9.25);
                    painter.text(Rect{c.x - 10.0, c.y - 10.0, 20.0, 20.0}, number, t.font(t.caption_font_size, true), t.muted_text, Align::Center);
                    break;
                case WorkflowStep::State::Blocked:
                    canvas.set_pen(Pen{t.warning, 1.5});
                    canvas.set_brush(Brush::solid(with_alpha(t.alarm_medium, 30)));
                    canvas.draw_ellipse(c, 9.25, 9.25);
                    painter.text(Rect{c.x - 10.0, c.y - 10.0, 20.0, 20.0}, "!", t.font(t.caption_font_size, true), t.warning, Align::Center);
                    break;
            }
            if (labelled[i]) {
                painter.text(Rect{x + 30.0, r.y, labelWidth, r.height}, step.label, current ? currentFont : stepFont,
                             current ? t.accent_foreground : (step.state == WorkflowStep::State::Upcoming ? t.muted_text : t.text));
            }
            if (s.focused) {
                painter.focus_ring(cell, 16.0);
            }
            regions.add(HitRegion{cell, id, current && m_sideRequested ? step.label + " \xC2\xB7 click to hide or show its panel" : step.label, true});
            x += w + after;
            if (i + 1 < m_steps.size()) {
                const bool done = step.state == WorkflowStep::State::Done;
                canvas.set_pen(Pen{done ? with_alpha(t.is_dark ? t.lime : t.positive, 150) : t.field_border, 1.5});
                canvas.draw_line({x, cy}, {x + connector, cy});
                x += connector + after;
            }
        }
    }
    return canvas.take();
}

//=============================================================================================================
// Tools: the palette in the rail, the context bar and the views
//=============================================================================================================

ToolRegistry& WorkbenchShell::tools()
{
    return m_tools;
}

//=============================================================================================================

const ToolRegistry& WorkbenchShell::tools() const
{
    return m_tools;
}

//=============================================================================================================

ToolTarget* WorkbenchShell::tool_target(const std::string& tile) const
{
    const WorkbenchTile* shown = m_workspace.tile(tile);
    return shown != nullptr ? shown->tools : nullptr;
}

//=============================================================================================================

std::string WorkbenchShell::tool_unavailable(const std::string& tile, const std::string& id_of_tool) const
{
    const ToolDescription* tool = m_tools.find(id_of_tool.empty() ? m_tools.active() : id_of_tool);
    if (tool == nullptr) {
        return {};
    }
    const std::string id = tile.empty() ? m_workspace.layout().focused_tile() : tile;
    const WorkbenchTile* shown = m_workspace.tile(id);
    if (shown == nullptr) {
        return "No view: open one to use " + tool->label;
    }
    if (shown->tools == nullptr) {
        // The first tool is the plain pointer: it works in every view as the view itself does
        if (tool->id == m_tools.tools().front().id) {
            return {};
        }
        return std::format("{} does not work in {}", tool->label, shown->title);
    }
    return shown->tools->tool_unavailable(tool->id);
}

//=============================================================================================================

void WorkbenchShell::sync_tools()
{
    if (m_tools.empty()) {
        return;
    }
    // Every view has the active tool and its options, also one that came or changed since
    const std::string& active = m_tools.active();
    SettingsForm* options = m_tools.options(active);
    for (const std::string& id : m_workspace.tile_ids()) {
        ToolTarget* target = tool_target(id);
        std::pair<ToolTarget*, std::uint64_t>& given = m_toolsGiven[id];
        if (target != nullptr && (given.first != target || given.second != m_toolsRevision)) {
            target->set_tool(active, options);
        }
        given = {target, m_toolsRevision};
    }
    std::erase_if(m_toolsGiven, [this](const auto& entry) { return m_workspace.tile(entry.first) == nullptr; });

    // What the context bar shows of the focused view: its readouts, and in the options what they show of it
    const std::string focused = m_workspace.layout().focused_tile();
    if (ToolTarget* target = tool_target(focused); target != nullptr && options != nullptr) {
        m_routingToolOption = true;
        target->sync_tool_options(active, *options);
        m_routingToolOption = false;
    }
    std::string reason = tool_unavailable(focused);
    std::vector<ToolReadout> readout;
    if (reason.empty()) {
        if (const ToolTarget* target = tool_target(focused)) {
            readout = target->tool_readout();
        }
    }
    if (readout != m_readout || focused != m_readoutTile || reason != m_toolReason) {
        // The palette dims a tool that does not work in the focused view
        if (focused != m_readoutTile || reason != m_toolReason) {
            invalidate("rail");
        }
        m_readout = std::move(readout);
        m_readoutTile = focused;
        m_toolReason = std::move(reason);
        invalidate("context");
    }
}

//=============================================================================================================

void WorkbenchShell::open_tool_flyout(const std::string& tool)
{
    std::vector<const ToolDescription*> slot;
    for (const std::vector<const ToolDescription*>& tools : m_tools.tool_slots()) {
        if (std::ranges::find(tools, tool, &ToolDescription::id) != tools.end()) {
            slot = tools;
        }
    }
    if (slot.size() < 2) {
        return;
    }
    std::vector<MenuItemDescription> items;
    for (const ToolDescription* entry : slot) {
        MenuItemDescription item;
        item.id = "tool." + entry->id;
        item.label = entry->label;
        item.icon = entry->icon;
        item.shortcut = entry->key != 0 ? utf8_of(entry->key) : std::string();
        item.checkable = true;
        item.checked = entry->id == m_tools.active();
        items.push_back(std::move(item));
    }
    refresh_regions();
    const HitRegion* button = m_layerRegions["rail"].find("tool." + m_tools.shown_in_slot(tool));
    const Rect cell = button != nullptr ? button->rect : Rect{0.0, areas().rail.y, kRailWidth, kToolButton};
    // Right of the palette, level with the slot; before the first frame the shell has no size yet
    const Rect bounds = m_width > 0.0 && m_height > 0.0 ? Rect{0.0, 0.0, m_width, m_height} : Rect{0.0, 0.0, 4096.0, 4096.0};
    m_menu.open(items, Rect{areas().rail.right() + 4.0, cell.y - 1.0, 1.0, 0.0}, bounds, m_theme, *m_metrics, 200.0);
    m_menuOwner = "flyout";
    m_tooltip.clear();
    ++m_overlayRevision;
    request_update();
}

//=============================================================================================================

void WorkbenchShell::use_tool_option(const std::string& region)
{
    // "<tool>/<key>[:part]"
    const std::size_t slash = region.find('/');
    if (slash == std::string::npos) {
        return;
    }
    const std::string tool = region.substr(0, slash);
    const std::size_t colon = region.find(':', slash);
    const std::string key = region.substr(slash + 1, colon == std::string::npos ? std::string::npos : colon - slash - 1);
    const std::string part = colon == std::string::npos ? std::string() : region.substr(colon + 1);
    SettingsForm* options = m_tools.options(tool);
    const SettingField* field = options != nullptr ? options->field(key) : nullptr;
    if (field == nullptr || !options->is_enabled(key)) {
        return;
    }
    const Rect anchor = region_rect("toolopt." + region).value_or(Rect{});
    switch (field->kind) {
        case SettingField::Kind::Bool:
            options->set_value(key, !options->get<bool>(key));
            break;
        case SettingField::Kind::Action:
            options->trigger(key);
            break;
        case SettingField::Kind::Int:
        case SettingField::Kind::Double: {
            const double value = options->get<double>(key);
            if (part == "dec" || part == "inc") {
                // The focused view may step on its own scale, e.g. the window of the traces by halves
                ToolTarget* target = tool_target(m_workspace.layout().focused_tile());
                m_routingToolOption = true;
                const bool stepped = target != nullptr && target->tool_action(tool, key + ":" + part);
                m_routingToolOption = false;
                if (!stepped) {
                    options->set_value(key, value + (part == "inc" ? field->step : -field->step));
                }
                invalidate("context");
            }
            break;
        }
        case SettingField::Kind::Choice:
            if (starts_with(part, "opt:")) {
                const std::size_t index = static_cast<std::size_t>(std::stoul(part.substr(4)));
                if (index < field->choices.size()) {
                    options->set_value(key, field->choices[index].value);
                }
            } else if (part == "select") {
                std::vector<MenuItemDescription> items;
                const std::string current = options->get<std::string>(key);
                for (const SettingChoice& choice : field->choices) {
                    MenuItemDescription item;
                    item.id = choice.value;
                    item.label = choice.label;
                    item.checkable = true;
                    item.checked = choice.value == current;
                    items.push_back(std::move(item));
                }
                m_menu.open(items, anchor, Rect{0.0, 0.0, m_width, m_height}, m_theme, *m_metrics, anchor.width);
                m_menuOwner = tool + "/" + key;
                ++m_overlayRevision;
                request_update();
            }
            break;
        case SettingField::Kind::Color: {
            std::vector<MenuItemDescription> items;
            const std::string current = options->get<std::string>(key);
            for (const std::string_view hex : kToolColors) {
                MenuItemDescription item;
                item.id = std::string(hex);
                item.label = std::string(hex);
                item.swatch = {color_of_hex(hex)};
                item.checkable = true;
                item.checked = hex == current;
                items.push_back(std::move(item));
            }
            m_menu.open(items, anchor, Rect{0.0, 0.0, m_width, m_height}, m_theme, *m_metrics, 140.0);
            m_menuOwner = tool + "/" + key;
            ++m_overlayRevision;
            request_update();
            break;
        }
        case SettingField::Kind::Text:
            // Typed into the box until Return, Escape or a click elsewhere
            m_toolText = tool + "/" + key;
            m_toolTextValue = options->get<std::string>(key);
            if (surface() != nullptr) {
                surface()->set_text_input(true, anchor);
            }
            invalidate("context");
            break;
        default:
            break;
    }
}

//=============================================================================================================

bool WorkbenchShell::handle_tool_text_key(const KeyEvent& event)
{
    const auto finish = [this](bool keep) {
        const std::string editing = std::exchange(m_toolText, std::string());
        if (keep) {
            if (SettingsForm* options = m_tools.options(editing.substr(0, editing.find('/')))) {
                options->set_value(editing.substr(editing.find('/') + 1), m_toolTextValue);
            }
        }
        if (surface() != nullptr) {
            surface()->set_text_input(false, {});
        }
        invalidate("context");
    };
    const bool command = has_flag(event.modifiers, Modifier::Ctrl) || has_flag(event.modifiers, Modifier::Meta);
    if (event.key == Key::Return) {
        finish(true);
        return true;
    }
    if (event.key == Key::Escape) {
        finish(false);
        return true;
    }
    if (event.key == Key::Backspace) {
        m_toolTextValue = without_last_character(m_toolTextValue);
        invalidate("context");
        return true;
    }
    if (event.key == Key::Character && !command && event.character >= 0x20) {
        m_toolTextValue += utf8_of(event.character);
        invalidate("context");
        return true;
    }
    if (event.key == Key::Tab) {
        finish(true);
        return false;
    }
    // Other keys (arrows, shortcuts) stay with the box while it is typed into
    return !command;
}

//=============================================================================================================

double WorkbenchShell::draw_tool_options(const ChromePainter& painter, HitRegions& regions, const ToolDescription& tool, double x, double right, double cy, bool enabled)
{
    const Theme& t = m_theme;
    Canvas& canvas = painter.canvas();
    const SettingsForm* options = m_tools.options(tool.id);
    if (options == nullptr) {
        return x;
    }
    const Font labelFont = t.font(t.caption_font_size + 0.5);
    const Font valueFont = t.font(t.caption_font_size + 1.0, true);
    const double h = 26.0;
    const double top = cy - h / 2.0;
    const ToolTarget* target = tool_target(m_readoutTile);
    for (const SettingField& field : options->fields()) {
        if (target != nullptr && !target->tool_option_applies(tool.id, field.key)) {
            continue;
        }
        if (field.hidden || field.kind == SettingField::Kind::Info || field.kind == SettingField::Kind::Custom || !options->is_visible(field.key)) {
            continue;
        }
        const std::string id = "toolopt." + tool.id + "/" + field.key;
        const bool usable = enabled && options->is_enabled(field.key);
        const std::string tip = !usable && !options->disabled_reason(field.key).empty() ? options->disabled_reason(field.key) : (field.tooltip.empty() ? field.label : field.tooltip);
        // The label before the control, except for a toggle and a button, which carry it
        const bool labelled = field.kind != SettingField::Kind::Bool && field.kind != SettingField::Kind::Action && !field.label.empty();
        const double labelWidth = labelled ? painter.text_width(labelFont, field.label) + 6.0 : 0.0;
        double width = 0.0;
        std::vector<std::string> choiceLabels;
        switch (field.kind) {
            case SettingField::Kind::Bool:
            case SettingField::Kind::Action:
                width = painter.text_width(valueFont, field.label) + 22.0;
                break;
            case SettingField::Kind::Int:
            case SettingField::Kind::Double:
                width = 2.0 * 22.0 + std::max({44.0, painter.text_width(t.mono_font(t.caption_font_size + 1.0), option_number_text(field, field.maximum)) + 12.0, painter.text_width(t.mono_font(t.caption_font_size + 1.0), option_number_text(field, field.minimum)) + 12.0});
                break;
            case SettingField::Kind::Choice:
                for (const SettingChoice& choice : field.choices) {
                    choiceLabels.push_back(choice.label);
                }
                if (field.style != SettingField::Style::Select && choiceLabels.size() <= 4) {
                    double cell = 0.0;
                    for (const std::string& label : choiceLabels) {
                        cell = std::max(cell, painter.text_width(valueFont, label) + 16.0);
                    }
                    width = cell * static_cast<double>(choiceLabels.size()) + 4.0;
                } else {
                    double longest = 0.0;
                    for (const std::string& label : choiceLabels) {
                        longest = std::max(longest, painter.text_width(valueFont, label));
                    }
                    width = longest + 34.0;
                }
                break;
            case SettingField::Kind::Color:
                width = 34.0;
                break;
            case SettingField::Kind::Text:
            case SettingField::Kind::Path:
            case SettingField::Kind::Directory:
                width = 150.0;
                break;
            default:
                break;
        }
        if (x + labelWidth + width > right) {
            // What does not fit is set in the palette's commands (ui.tool.options) or the window's wider
            break;
        }
        canvas.save();
        if (!usable) {
            canvas.set_opacity(0.45);
        }
        if (labelled) {
            painter.text(Rect{x, top, labelWidth, h}, field.label, labelFont, t.muted_text);
            x += labelWidth;
        }
        const Rect cell{x, top, width, h};
        const ControlState cs = control_state(id, usable);
        switch (field.kind) {
            case SettingField::Kind::Bool: {
                const bool on = options->get<bool>(field.key);
                canvas.set_pen(on ? Pen::none() : Pen{t.border, 1.0});
                canvas.set_brush(Brush::solid(on ? t.accent_subtle : (cs.hovered ? t.hover : t.surface)));
                canvas.draw_rounded_rect(cell.adjusted(0.5, 0.5, -0.5, -0.5), t.radius_medium, t.radius_medium);
                painter.text(cell, field.label, valueFont, on ? t.accent_foreground : t.text, Align::Center);
                regions.add(HitRegion{cell, id, tip, usable});
                break;
            }
            case SettingField::Kind::Action:
                canvas.set_pen(Pen{t.border, 1.0});
                canvas.set_brush(Brush::solid(cs.hovered ? t.hover : t.surface));
                canvas.draw_rounded_rect(cell.adjusted(0.5, 0.5, -0.5, -0.5), t.radius_medium, t.radius_medium);
                painter.text(cell, field.label, valueFont, t.text, Align::Center);
                regions.add(HitRegion{cell, id, tip, usable});
                break;
            case SettingField::Kind::Int:
            case SettingField::Kind::Double: {
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(t.surface_sunken));
                canvas.draw_rounded_rect(cell, t.radius_small, t.radius_small);
                const Rect dec{cell.x, cell.y, 22.0, h};
                const Rect inc{cell.right() - 22.0, cell.y, 22.0, h};
                for (const auto& [rect, suffix, glyph] : {std::tuple{dec, ":dec", Icon::Minus}, std::tuple{inc, ":inc", Icon::Plus}}) {
                    const ControlState bs = control_state(id + suffix, usable);
                    if (bs.hovered) {
                        canvas.set_brush(Brush::solid(t.hover));
                        canvas.draw_rounded_rect(rect, t.radius_small, t.radius_small);
                    }
                    painter.icon(glyph, Rect{rect.center().x - 6.0, rect.center().y - 6.0, 12.0, 12.0}, bs.hovered ? t.text : t.muted_text);
                    regions.add(HitRegion{rect, id + suffix, std::string(suffix == std::string_view(":dec") ? "Decrease " : "Increase ") + field.label, usable});
                }
                painter.text(Rect{dec.right(), cell.y, inc.x - dec.right(), h}, option_number_text(field, options->get<double>(field.key)), t.mono_font(t.caption_font_size + 1.0),
                             t.text, Align::Center);
                regions.add(HitRegion{Rect{dec.right(), cell.y, inc.x - dec.right(), h}, id + ":value", tip, false});
                break;
            }
            case SettingField::Kind::Choice: {
                const std::string current = options->get<std::string>(field.key);
                const auto selected = std::ranges::find(field.choices, current, &SettingChoice::value);
                const int index = selected == field.choices.end() ? -1 : static_cast<int>(selected - field.choices.begin());
                if (field.style != SettingField::Style::Select && choiceLabels.size() <= 4) {
                    int hover = -1;
                    const double w = (width - 4.0) / static_cast<double>(std::max<std::size_t>(1, choiceLabels.size()));
                    for (std::size_t i = 0; i < choiceLabels.size(); ++i) {
                        const std::string part = id + ":opt:" + std::to_string(i);
                        hover = m_hovered == part ? static_cast<int>(i) : hover;
                        regions.add(HitRegion{Rect{cell.x + 2.0 + w * static_cast<double>(i), cell.y, w, h}, part, field.label + ": " + choiceLabels[i], usable});
                    }
                    painter.segmented(cell, choiceLabels, index, hover, ControlState{});
                } else {
                    canvas.set_pen(Pen{t.border, 1.0});
                    canvas.set_brush(Brush::solid(cs.hovered || control_state(id + ":select").hovered ? t.hover : t.surface));
                    canvas.draw_rounded_rect(cell.adjusted(0.5, 0.5, -0.5, -0.5), t.radius_medium, t.radius_medium);
                    painter.text(Rect{cell.x + 10.0, cell.y, cell.width - 30.0, h}, index >= 0 ? choiceLabels[static_cast<std::size_t>(index)] : current, valueFont, t.text);
                    painter.icon(Icon::ChevronDown, Rect{cell.right() - 20.0, cy - 6.0, 12.0, 12.0}, t.muted_text);
                    regions.add(HitRegion{cell, id + ":select", tip, usable});
                }
                break;
            }
            case SettingField::Kind::Color: {
                const Color color = color_of_hex(options->get<std::string>(field.key));
                canvas.set_pen(Pen{cs.hovered || control_state(id + ":color").hovered ? t.text : t.border, 1.0});
                canvas.set_brush(Brush::solid(color));
                canvas.draw_rounded_rect(Rect{cell.x + 5.0, cell.y + 4.0, cell.width - 10.0, h - 8.0}, t.radius_small, t.radius_small);
                regions.add(HitRegion{cell, id + ":color", tip, usable});
                break;
            }
            case SettingField::Kind::Text:
            case SettingField::Kind::Path:
            case SettingField::Kind::Directory: {
                const bool typing = m_toolText == tool.id + "/" + field.key;
                canvas.set_pen(Pen{typing ? t.accent_foreground : t.field_border, typing ? 1.5 : 1.0});
                canvas.set_brush(Brush::solid(t.surface));
                canvas.draw_rounded_rect(cell.adjusted(0.5, 0.5, -0.5, -0.5), t.radius_small, t.radius_small);
                const std::string text = typing ? m_toolTextValue : options->get<std::string>(field.key);
                const Font font = t.font(t.caption_font_size + 1.0);
                const std::string shown = painter.elided(text, font, cell.width - 18.0);
                painter.text(Rect{cell.x + 8.0, cell.y, cell.width - 16.0, h}, shown, font, t.text);
                if (typing) {
                    const double caret = cell.x + 8.0 + painter.text_width(font, shown) + 1.0;
                    canvas.set_pen(Pen{t.accent_foreground, 1.5});
                    canvas.draw_line({caret, cell.y + 6.0}, {caret, cell.bottom() - 6.0});
                }
                regions.add(HitRegion{cell, id + ":text", tip, usable, CursorShape::Text});
                break;
            }
            default:
                break;
        }
        canvas.restore();
        x = cell.right() + 16.0;
    }
    return x;
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_context(const Rect& r)
{
    HitRegions& regions = m_layerRegions["context"];
    regions.clear();
    const Theme& t = m_theme;
    Canvas canvas(std::max(1.0, r.width), std::max(1.0, r.height), t.chrome);
    canvas.set_antialiasing(true);
    canvas.translate(-r.x, -r.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.draw_line({r.x, r.bottom() - 0.5}, {r.right(), r.bottom() - 0.5});
    const ToolDescription* tool = m_tools.find(m_tools.active());
    if (tool == nullptr) {
        return canvas.take();
    }
    const double cy = r.center().y;

    // The active tool: its icon, name and key
    double x = r.x + 18.0;
    painter.icon(tool->icon, Rect{x, cy - 9.0, 18.0, 18.0}, t.accent_foreground);
    x += 26.0;
    const Font nameFont = t.font(t.label_font_size, true);
    const double nameWidth = painter.text_width(nameFont, tool->label) + 1.0;
    painter.text(Rect{x, r.y, nameWidth, r.height}, tool->label, nameFont, t.text);
    regions.add(HitRegion{Rect{r.x + 12.0, r.y + 4.0, x + nameWidth - r.x - 8.0, r.height - 8.0}, "context.tool", tool->help, false});
    x += nameWidth + 8.0;
    if (tool->key != 0) {
        const std::string key = utf8_of(tool->key);
        const Font keyFont = t.mono_font(t.caption_font_size);
        const double w = painter.text_width(keyFont, key) + 10.0;
        const Rect chip{x, cy - 9.0, w, 18.0};
        canvas.set_pen(Pen{t.border, 1.0});
        canvas.set_brush(Brush::solid(t.surface));
        canvas.draw_rounded_rect(chip.adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);
        painter.text(chip, key, keyFont, t.muted_text, Align::Center);
        x = chip.right() + 8.0;
    }
    canvas.set_pen(Pen{t.separator, 1.0});
    canvas.draw_line({x + 6.5, r.y + 10.0}, {x + 6.5, r.bottom() - 10.0});
    x += 20.0;

    // At the right: what the tool reads in the focused view, and which view that is
    double right = r.right() - 16.0;
    if (const WorkbenchTile* focused = m_workspace.tile(m_readoutTile)) {
        const Font font = t.font(t.caption_font_size + 0.5);
        const std::string text = focused->title;
        const double w = std::min(220.0, painter.text_width(font, text) + 30.0);
        const Rect chip{right - w, cy - 11.0, w, 22.0};
        painter.icon(focused->icon, Rect{chip.x + 6.0, cy - 7.0, 14.0, 14.0}, t.muted_text);
        painter.text(Rect{chip.x + 24.0, chip.y, chip.width - 26.0, chip.height}, painter.elided(text, font, chip.width - 26.0), font, t.muted_text);
        regions.add(HitRegion{chip, "context.view", "The tool works in the focused view: " + text, false});
        right = chip.x - 14.0;
    }
    if (!m_toolReason.empty()) {
        // Why the tool does not work here, in place of its readouts
        const Font font = t.font(t.caption_font_size + 0.5);
        const double room = std::max(0.0, right - x - 160.0);
        const std::string text = painter.elided(m_toolReason, font, std::min(room, painter.text_width(font, m_toolReason) + 1.0));
        const double w = painter.text_width(font, text) + 1.0;
        painter.icon(Icon::Info, Rect{right - w - 20.0, cy - 7.0, 14.0, 14.0}, t.warning);
        painter.text(Rect{right - w, r.y, w, r.height}, text, font, t.muted_text);
        regions.add(HitRegion{Rect{right - w - 22.0, r.y + 4.0, w + 22.0, r.height - 8.0}, "context.reason", m_toolReason, false});
        right -= w + 36.0;
    } else {
        const Font labelFont = t.font(t.caption_font_size + 0.5);
        const Font valueFont = t.mono_font(t.caption_font_size + 1.0);
        for (auto it = m_readout.rbegin(); it != m_readout.rend(); ++it) {
            const double valueWidth = painter.text_width(valueFont, it->value) + 1.0;
            const double labelWidth = painter.text_width(labelFont, it->label) + 1.0;
            const double w = labelWidth + 6.0 + valueWidth;
            if (right - w < x + 120.0) {
                break;
            }
            painter.text(Rect{right - valueWidth, r.y, valueWidth, r.height}, it->value, valueFont, t.text);
            painter.text(Rect{right - w, r.y, labelWidth, r.height}, it->label, labelFont, t.muted_text);
            regions.add(HitRegion{Rect{right - w, r.y + 6.0, w, r.height - 12.0}, "context.readout." + it->label, it->tooltip.empty() ? it->label : it->tooltip, false});
            right -= w + 18.0;
        }
    }

    // The tool's options between them
    const double end = draw_tool_options(painter, regions, *tool, x, right - 8.0, cy, m_toolReason.empty());
    if (m_toolReason.empty() && m_readout.empty() && tool_target(m_readoutTile) != nullptr && right - 8.0 - end > 120.0) {
        // Before it reads anything: what the tool does in a view of tools, without the parameters agents pass
        const std::string help = tool->help.substr(0, tool->help.find(" (params"));
        const Font font = t.font(t.caption_font_size + 0.5);
        const std::string text = painter.elided(help, font, right - 8.0 - end);
        const double w = painter.text_width(font, text) + 1.0;
        painter.text(Rect{right - w, r.y, w, r.height}, text, font, t.muted_text);
    }
    return canvas.take();
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_rail(const Rect& r)
{
    HitRegions& regions = m_layerRegions["rail"];
    regions.clear();
    const Theme& t = m_theme;
    Canvas canvas(std::max(1.0, r.width), std::max(1.0, r.height), t.chrome);
    canvas.set_antialiasing(true);
    canvas.translate(-r.x, -r.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.draw_line({r.right() - 0.5, r.y}, {r.right() - 0.5, r.bottom()});
    double top = r.y + 10.0;
    double bottom = r.bottom() - 10.0;

    // The tool palette: a button per slot, showing the tool last used in it
    for (const std::vector<const ToolDescription*>& slot : m_tools.tool_slots()) {
        const ToolDescription* shown = m_tools.find(m_tools.shown_in_slot(slot.front()->id));
        const Rect cell{r.center().x - kToolButton / 2.0, top, kToolButton, kToolButton};
        const std::string id = "tool." + shown->id;
        const bool active = std::ranges::find(slot, m_tools.active(), &ToolDescription::id) != slot.end();
        const ControlState s = control_state(id);
        if (active || s.hovered) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(active ? t.accent_subtle : t.hover));
            canvas.draw_rounded_rect(cell, t.radius_medium + 2.0, t.radius_medium + 2.0);
        }
        // A tool that does not work in the focused view is dimmed; it can still be chosen
        const bool works = !active || m_toolReason.empty();
        const Color ink = active ? (works ? t.accent_foreground : t.muted_text) : (s.hovered ? t.text : t.muted_text);
        painter.icon(shown->icon, Rect{cell.center().x - 10.0, cell.center().y - 10.0, 20.0, 20.0}, works ? ink : with_alpha(ink, 140));
        std::string tip = shown->label + (shown->key != 0 ? " (" + utf8_of(shown->key) + ")" : std::string()) + (shown->help.empty() ? std::string() : ": " + shown->help);
        if (active && !m_toolReason.empty()) {
            tip += " \xE2\x80\x94 " + m_toolReason;
        }
        if (slot.size() > 1) {
            // The corner of a slot of several tools opens their flyout, as a held press or the right button does
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(active ? t.accent_foreground : t.subtle_text));
            const std::array<Point, 3> corner{Point{cell.right() - 3.0, cell.bottom() - 8.0}, Point{cell.right() - 3.0, cell.bottom() - 3.0},
                                              Point{cell.right() - 8.0, cell.bottom() - 3.0}};
            canvas.draw_polygon(corner);
            std::string others;
            for (const ToolDescription* other : slot) {
                others += (others.empty() ? "" : ", ") + other->label;
            }
            tip += " \xC2\xB7 hold or right-click for " + others;
        }
        if (s.focused) {
            painter.focus_ring(cell, t.radius_medium + 2.0);
        }
        regions.add(HitRegion{cell, id, tip, true});
        if (slot.size() > 1) {
            regions.add(HitRegion{Rect{cell.right() - 11.0, cell.bottom() - 11.0, 11.0, 11.0}, "toolflyout." + shown->id, "The tools of this slot: " + shown->label + " and more", false});
        }
        top += kToolButton + 3.0;
    }
    // At the foot: Help and the like, as icons alone with their names in the tooltips; the panels above it are in the dock
    for (const RailEntry& entry : m_rail) {
        if (!entry.bottom) {
            continue;
        }
        const double h = kToolButton;
        const double x = r.center().x - kToolButton / 2.0;
        const Rect cell{x, bottom - h, kToolButton, h};
        const std::string id = "rail." + entry.id;
        const bool active = m_panels.contains(entry.id) && panel_shown(entry.id);
        const ControlState s = control_state(id);
        if (active || s.hovered) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(active ? t.accent_subtle : t.hover));
            canvas.draw_rounded_rect(cell, t.radius_medium + 2.0, t.radius_medium + 2.0);
        }
        if (active) {
            canvas.set_brush(Brush::solid(t.accent_foreground));
            canvas.draw_rounded_rect(Rect{r.x + 1.0, cell.y + 9.0, 2.5, cell.height - 18.0}, 1.25, 1.25);
        }
        const Color ink = active ? t.accent_foreground : (s.hovered ? t.text : t.muted_text);
        painter.icon(entry.icon, Rect{cell.center().x - 10.0, cell.center().y - 10.0, 20.0, 20.0}, ink);
        if (entry.badge > 0) {
            const std::string count = entry.badge > 99 ? "99+" : std::to_string(entry.badge);
            const double bw = std::max(14.0, painter.text_width(t.font(8.5, true), count) + 6.0);
            const Rect badge{cell.right() - bw + 2.0, cell.y - 1.0, bw, 14.0};
            canvas.set_pen(Pen{t.chrome, 2.0});
            canvas.set_brush(Brush::solid(t.accent));
            canvas.draw_rounded_rect(badge, 7.0, 7.0);
            painter.text(badge, count, t.font(8.5, true), t.accent_text, Align::Center);
        }
        if (s.focused) {
            painter.focus_ring(cell, t.radius_medium + 2.0);
        }
        regions.add(HitRegion{cell, id, entry.label, true});
        bottom -= h + 4.0;
    }
    return canvas.take();
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_side(const Rect& r)
{
    // The step's panel in the dock: its tab names it, its content fills it
    m_layerRegions["side"].clear();
    Canvas canvas(std::max(1.0, r.width), std::max(1.0, r.height), m_theme.surface);
    return canvas.take();
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_inspector(const Rect& r)
{
    HitRegions& regions = m_layerRegions["inspector"];
    regions.clear();
    const Theme& t = m_theme;
    Canvas canvas(std::max(1.0, r.width), std::max(1.0, r.height), t.surface);
    canvas.set_antialiasing(true);
    canvas.translate(-r.x, -r.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    const double x0 = r.x;
    const double w = r.width;
    const Rect header{x0, r.y, w, kPanelHeader};
    // What it shows; its tab in the dock closes it
    painter.text(Rect{header.x + 18.0, header.y, w - 36.0, header.height}, painter.elided(m_inspectorTitle, t.font(t.title_font_size - 1.0, true), w - 36.0),
                 t.font(t.title_font_size - 1.0, true), t.text);

    canvas.save();
    canvas.clip_rect(Rect{x0, header.bottom(), w, r.height - kPanelHeader});
    double y = header.bottom() - m_inspectorScroll;
    const Font titleFont = t.font(t.font_size, true);
    const Font labelFont = t.font(t.font_size);
    const Font monoFont = t.mono_font(t.font_size - 0.5);
    for (const InspectorSection& section : m_sections) {
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({x0 + 1.0, y + 0.5}, {x0 + w, y + 0.5});
        const Rect head{x0 + 8.0, y + 4.0, w - 16.0, kSectionHeader - 8.0};
        const std::string id = "inspector.toggle." + section.id;
        const ControlState s = control_state(id);
        if (s.hovered) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.hover));
            canvas.draw_rounded_rect(head, t.radius_medium, t.radius_medium);
        }
        painter.icon(section.expanded ? Icon::ChevronDown : Icon::ChevronRight, Rect{head.x + 6.0, head.center().y - 7.0, 14.0, 14.0}, t.muted_text);
        double chipWidth = 0.0;
        if (!section.chip.empty()) {
            chipWidth = painter.chip_width(section.chip);
            painter.chip(Rect{head.right() - chipWidth - 4.0, head.center().y - 10.0, chipWidth, 20.0}, section.chip, section.chip_severity);
        }
        painter.text(Rect{head.x + 26.0, head.y, head.width - 36.0 - chipWidth, head.height}, section.title, titleFont, t.text);
        if (s.focused) {
            painter.focus_ring(head, t.radius_medium);
        }
        if (head.bottom() > header.bottom() && head.y < r.bottom()) {
            regions.add(HitRegion{head, id, section.expanded ? "Collapse" : "Expand", true});
        }
        y += kSectionHeader;
        if (!section.expanded) {
            continue;
        }
        for (const InspectorRow& row : section.rows) {
            const double h = row.level >= 0.0 ? kRowHeight + 8.0 : kRowHeight;
            const Rect line{x0 + 20.0, y, w - 40.0, kRowHeight};
            const Font& valueFont = row.mono ? monoFont : labelFont;
            const double valueWidth = std::min(painter.text_width(valueFont, row.value) + 1.0, line.width * 0.6);
            painter.text(Rect{line.x + 14.0, line.y, line.width - valueWidth - 30.0, line.height}, row.label, labelFont, t.muted_text);
            const Color ink = row.severity == StatusSeverity::Neutral ? t.text
                                                                      : (row.severity == StatusSeverity::AlarmMedium && !t.is_dark ? t.warning : severity_color(t, row.severity));
            painter.text(Rect{line.right() - valueWidth, line.y, valueWidth, line.height}, row.value, valueFont, ink, Align::Right | Align::VCenter);
            if (row.severity != StatusSeverity::Neutral) {
                painter.status_mark({line.right() - valueWidth - 10.0, line.center().y}, 7.0, row.severity);
            }
            if (row.level >= 0.0) {
                painter.level_bar(Rect{line.x + 14.0, line.bottom() - 1.0, line.width - 14.0, 4.0}, row.level,
                                  row.severity == StatusSeverity::Neutral ? t.accent : severity_color(t, row.severity));
            }
            y += h;
        }
        y += (section.client ? section.client_height : 0.0) + 10.0;
    }
    canvas.restore();
    canvas.set_pen(Pen{t.separator, 1.0});
    canvas.draw_line({header.x, header.bottom() - 0.5}, {header.right(), header.bottom() - 0.5});
    return canvas.take();
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_strip(const Rect& r)
{
    HitRegions& regions = m_layerRegions["strip"];
    regions.clear();
    const Theme& t = m_theme;
    Canvas canvas(std::max(1.0, r.width), std::max(1.0, r.height), t.chrome);
    if (!m_strip || r.height < 1.0) {
        return canvas.take();
    }
    canvas.set_antialiasing(true);
    canvas.translate(-r.x, -r.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.draw_line({r.x, r.y + 0.5}, {r.right(), r.y + 0.5});
    const EventStripContent& strip = *m_strip;
    const double cy = r.center().y;

    // Marker keys, then the timeline; a narrow strip first hides the summary (its tooltip then), then the key labels
    const Font keyFont = t.font(t.caption_font_size + 1.0);
    const Font summaryFont = t.font(t.caption_font_size + 0.5);
    const auto keys_width = [&](bool withLabels) {
        double w = 0.0;
        for (const MarkerKey& key : strip.keys) {
            w += painter.keycap_width(key.key) + (withLabels ? painter.text_width(keyFont, key.label) + 1.0 + 26.0 : 18.0) + 4.0;
        }
        return w;
    };
    const double keysStart = r.x + 16.0 + 24.0;
    const double fullSummary = strip.summary.empty() ? 0.0 : painter.text_width(summaryFont, strip.summary) + 24.0;
    const auto axis_width = [&](bool withLabels, double summary) {
        return r.right() - (keysStart + keys_width(withLabels)) - 28.0 - summary - 12.0;
    };
    constexpr double kComfortableAxis = 260.0;
    const bool showSummary = fullSummary > 0.0 && axis_width(true, fullSummary) >= kComfortableAxis;
    const double summaryWidth = showSummary ? fullSummary : 0.0;
    const bool labelled = axis_width(true, summaryWidth) >= kComfortableAxis;

    double x = r.x + 16.0;
    painter.icon(Icon::Flag, Rect{x, cy - 8.0, 16.0, 16.0}, t.muted_text);
    x = keysStart;
    for (const MarkerKey& key : strip.keys) {
        const std::string id = "marker.add." + key.key;
        const double lw = labelled ? painter.text_width(keyFont, key.label) + 1.0 : 0.0;
        const double kw = painter.keycap_width(key.key);
        const Rect cell{x - 4.0, cy - 14.0, kw + (labelled ? lw + 26.0 : 18.0), 28.0};
        const ControlState s = control_state(id);
        if (s.hovered) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.hover));
            canvas.draw_rounded_rect(cell, t.radius_medium, t.radius_medium);
        }
        painter.keycap(Rect{x, cy - 10.0, kw, 20.0}, key.key);
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(key.color));
        canvas.draw_rounded_rect(Rect{x + kw + 6.0, cy - 5.0, 4.0, 10.0}, 2.0, 2.0);
        if (labelled) {
            painter.text(Rect{x + kw + 14.0, r.y, lw, r.height}, key.label, keyFont, t.text);
        }
        if (s.focused) {
            painter.focus_ring(cell, t.radius_medium);
        }
        regions.add(HitRegion{cell, id, "Add a \"" + key.label + "\" event (" + key.key + ")", true});
        x = cell.right() + 8.0;
    }

    // Timeline
    const Rect axis{x + 12.0, r.y + 8.0, r.right() - x - 28.0 - summaryWidth, r.height - 16.0};
    if (axis.width > 80.0 && strip.end > strip.start) {
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(t.surface_sunken));
        canvas.draw_rounded_rect(axis, t.radius_medium, t.radius_medium);
        const auto at = [&](double time) {
            return axis.x + (time - strip.start) / (strip.end - strip.start) * axis.width;
        };
        const Font tickFont = t.mono_font(9.5);
        const double labelBand = 12.0;
        const double top = axis.y + 5.0;
        const double bottom = axis.bottom() - labelBand - 3.0;
        canvas.save();
        canvas.clip_rect(axis);
        // Events with a length (task blocks) as boxes below the ticks
        for (const TimelineMarker& marker : strip.markers) {
            if (marker.duration <= 0.0 || marker.time + marker.duration < strip.start || marker.time > strip.end) {
                continue;
            }
            const double left = std::round(at(std::max(marker.time, strip.start)));
            const double right = std::round(at(std::min(marker.time + marker.duration, strip.end)));
            const Rect box{left, top + 2.0, std::max(1.0, right - left), bottom - top + 1.0};
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(with_alpha(marker.color, t.is_dark ? 64 : 44)));
            canvas.draw_rounded_rect(box, 2.0, 2.0);
            if (!marker.label.empty() && painter.text_width(tickFont, marker.label) + 12.0 <= box.width) {
                painter.text(Rect{box.x + 6.0, box.y, box.width - 8.0, box.height}, marker.label, tickFont, t.muted_text);
            }
        }
        for (const EventStripTick& tick : event_strip_ticks(strip, axis.width, [&](const std::string& label) { return painter.text_width(tickFont, label) + 1.0; })) {
            const double px = std::round(axis.x + tick.x) + 0.5;
            canvas.set_pen(Pen{t.border, 1.0});
            canvas.draw_line({px, axis.y}, {px, axis.bottom()});
            if (!tick.label.empty()) {
                painter.text(Rect{px + 4.0, axis.bottom() - labelBand - 1.0, painter.text_width(tickFont, tick.label) + 1.0, labelBand}, tick.label, tickFont,
                             t.subtle_text);
            }
        }
        // Events above the labels: triggers as ticks, operator markers as flags
        for (const TimelineMarker& marker : strip.markers) {
            if (marker.time < strip.start || marker.time > strip.end) {
                continue;
            }
            const double px = std::round(at(marker.time));
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(with_alpha(marker.color, marker.manual ? 255 : 210)));
            if (marker.manual) {
                canvas.draw_rect(Rect{px - 0.75, top, 1.5, bottom - top + 3.0});
                const std::array<Point, 4> flag = {Point{px, top}, Point{px + 10.0, top + 3.5}, Point{px, top + 7.0}, Point{px, top}};
                canvas.draw_polygon(flag);
            } else {
                canvas.draw_rounded_rect(Rect{px - 1.0, top + 6.0, 2.0, bottom - top - 6.0}, 1.0, 1.0);
            }
        }
        canvas.restore();
        // The current time
        const double now = std::round(at(std::clamp(strip.now, strip.start, strip.end))) - 1.0;
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(m_recording == RecordingState::Recording ? t.recording : t.accent_foreground));
        canvas.draw_rounded_rect(Rect{now - 1.0, axis.y - 2.0, 2.5, axis.height + 4.0}, 1.0, 1.0);
        if (!showSummary && !strip.summary.empty()) {
            regions.add(HitRegion{axis, "strip.summary", strip.summary, false});
        }
    }
    if (showSummary) {
        painter.text(Rect{r.right() - summaryWidth - 4.0, r.y, summaryWidth - 12.0, r.height}, strip.summary, summaryFont, t.muted_text,
                     Align::Right | Align::VCenter);
    }
    return canvas.take();
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_banner(const Rect& r)
{
    HitRegions& regions = m_layerRegions["banner"];
    regions.clear();
    const Theme& t = m_theme;
    Canvas canvas(std::max(1.0, r.width), std::max(1.0, r.height), t.chrome);
    canvas.set_antialiasing(true);
    canvas.translate(-r.x, -r.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    double y = r.y;
    for (const ShellBanner& banner : m_banners) {
        const Rect row{r.x, y, r.width, kBannerHeight};
        const Color tone = severity_color(t, banner.severity);
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(tone, t.is_dark ? 60 : 36)));
        canvas.draw_rect(row);
        canvas.set_brush(Brush::solid(tone));
        canvas.draw_rect(Rect{row.x, row.y, 4.0, row.height});
        canvas.set_pen(Pen{t.border, 1.0});
        canvas.draw_line({row.x, row.bottom() - 0.5}, {row.right(), row.bottom() - 0.5});
        const double cy = row.center().y;
        painter.icon(severity_icon(banner.severity), Rect{row.x + 16.0, cy - 8.0, 16.0, 16.0}, banner.severity == StatusSeverity::AlarmMedium && !t.is_dark ? t.warning : tone);
        double right = row.right() - 12.0;
        if (!banner.action_label.empty()) {
            const std::string id = "banner.action." + banner.id;
            const double bw = std::max(88.0, painter.button_width(banner.action_label, banner.destructive));
            const Rect button{right - bw, row.y + 6.0, bw, row.height - 12.0};
            painter.button(button, banner.action_label, banner.destructive ? ButtonKind::Danger : ButtonKind::Primary, control_state(id),
                           banner.destructive ? std::optional<Icon>(Icon::Stop) : std::nullopt);
            regions.add(HitRegion{button, id, banner.action_label, true});
            right = button.x - 12.0;
        }
        const Font bold = t.font(t.label_font_size, true);
        const double tw = std::min(painter.text_width(bold, banner.title) + 2.0, std::max(0.0, right - row.x - 44.0));
        painter.text(Rect{row.x + 42.0, row.y, tw, row.height}, banner.title, bold, t.text);
        const double dx = row.x + 42.0 + tw + 12.0;
        if (!banner.detail.empty() && right - dx > 24.0) {
            painter.text(Rect{dx, row.y, right - dx, row.height}, banner.detail, t.font(t.font_size), t.muted_text);
        }
        y += kBannerHeight;
    }
    return canvas.take();
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_status(const Rect& r)
{
    HitRegions& regions = m_layerRegions["status"];
    regions.clear();
    const Theme& t = m_theme;
    Canvas canvas(std::max(1.0, r.width), std::max(1.0, r.height), t.chrome);
    canvas.set_antialiasing(true);
    canvas.translate(-r.x, -r.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.draw_line({r.x, r.y + 0.5}, {r.right(), r.y + 0.5});
    const double cy = r.center().y + 0.5;

    // Alert bell at the far right
    double right = r.right() - 8.0;
    {
        int open = 0;
        StatusSeverity worst = StatusSeverity::Neutral;
        for (const AlertEntry& alert : m_alerts) {
            if (!alert.acknowledged) {
                ++open;
                worst = static_cast<int>(alert.priority) > static_cast<int>(worst) ? alert.priority : worst;
            }
        }
        const std::string label = open > 0 ? std::to_string(open) + (open == 1 ? " alert" : " alerts") : "No alerts";
        const Font font = t.font(t.caption_font_size + 0.5, open > 0);
        const double w = painter.text_width(font, label) + 38.0;
        const Rect bell{right - w, r.y + 3.0, w, r.height - 5.0};
        const ControlState s = control_state("alerts.toggle");
        if (s.hovered || m_alertsOpen || open > 0) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(open > 0 ? with_alpha(severity_color(t, worst), t.is_dark ? 46 : 30) : t.hover));
            canvas.draw_rounded_rect(bell, t.radius_small, t.radius_small);
        }
        const Color ink = open > 0 ? (worst == StatusSeverity::AlarmMedium && !t.is_dark ? t.warning : severity_color(t, worst)) : t.muted_text;
        painter.icon(open > 0 ? severity_icon(worst) : Icon::Bell, Rect{bell.x + 8.0, cy - 7.0, 14.0, 14.0}, ink);
        painter.text(Rect{bell.x + 28.0, bell.y, w - 32.0, bell.height}, label, font, ink);
        if (s.focused) {
            painter.focus_ring(bell, t.radius_small);
        }
        regions.add(HitRegion{bell, "alerts.toggle", "Alert centre", true});
        right = bell.x - 10.0;
    }
    double left = r.x + 12.0;
    const Font font = t.font(t.caption_font_size + 0.5);
    const Font mono = t.mono_font(t.caption_font_size);
    // The frame's fields first on the right, beside the alert centre: they stay when the bar is narrow
    std::vector<StatusItem> items = m_frameStatus;
    items.insert(items.end(), m_status.begin(), m_status.end());
    for (const StatusItem& item : items) {
        const Font& f = item.mono ? mono : font;
        const double tw = painter.text_width(f, item.text) + 1.0;
        const double w = tw + (item.icon ? 20.0 : 0.0) + (item.severity != StatusSeverity::Neutral ? 14.0 : 0.0) + 12.0;
        Rect cell = item.right ? Rect{right - w, r.y + 3.0, w, r.height - 5.0} : Rect{left, r.y + 3.0, w, r.height - 5.0};
        if (item.right ? cell.x < left + 40.0 : cell.right() > right - 40.0) {
            continue;
        }
        const std::string id = "status." + item.id;
        if (control_state(id).hovered) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.hover));
            canvas.draw_rounded_rect(cell, t.radius_small, t.radius_small);
        }
        double x = cell.x + 6.0;
        if (item.severity != StatusSeverity::Neutral) {
            painter.status_mark({x + 4.0, cy}, 7.0, item.severity);
            x += 14.0;
        }
        if (item.icon) {
            painter.icon(*item.icon, Rect{x, cy - 7.0, 14.0, 14.0}, t.muted_text);
            x += 20.0;
        }
        painter.text(Rect{x, cell.y, tw, cell.height}, item.text, f, t.muted_text);
        regions.add(HitRegion{cell, id, item.tooltip, false});
        if (item.right) {
            right = cell.x - 6.0;
            canvas.set_pen(Pen{t.separator, 1.0});
            canvas.draw_line({right + 2.5, cy - 7.0}, {right + 2.5, cy + 7.0});
            right -= 4.0;
        } else {
            left = cell.right() + 6.0;
        }
    }
    return canvas.take();
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_welcome(const Rect& r)
{
    HitRegions& regions = m_layerRegions["welcome"];
    regions.clear();
    const Theme& t = m_theme;
    Canvas canvas(std::max(1.0, r.width), std::max(1.0, r.height), t.background);
    if (!m_welcome) {
        return canvas.take();
    }
    canvas.set_antialiasing(true);
    canvas.translate(-r.x, -r.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    const WelcomeContent& w = *m_welcome;

    // Brand waves along the bottom of the hero
    const double columnWidth = std::min(1120.0, r.width - 96.0);
    const double x0 = std::round(r.x + (r.width - columnWidth) / 2.0);
    const double cardHeight = 200.0;
    const double cardGap = 16.0;
    const double rows = std::ceil(static_cast<double>(w.presets.size()) / 2.0);
    // Below the title: the section headings, the cards and the recent setups, then the footer. The hero between the
    // subtitle and the headings gives way first, so the footer stays above the bottom of a short window
    const double listHeight = std::max(1.0, static_cast<double>(w.recent.size())) * 68.0 + 8.0;
    const double footerTop = 28.0 + std::max(rows * (cardHeight + cardGap) + 18.0, listHeight + 34.0);
    const double footerHeight = w.footer.empty() ? 0.0 : 22.0;
    const double hero = std::clamp(r.height - 48.0 - (40.0 + footerTop + footerHeight), 56.0, 100.0);
    const double contentHeight = 40.0 + hero + footerTop + footerHeight;
    double y = r.y + std::max(24.0, std::round((r.height - contentHeight) * 0.42));
    {
        canvas.save();
        canvas.clip_rect(r);
        for (int k = 0; k < 3; ++k) {
            Pen pen{with_alpha(k == 1 ? t.lime : t.ice, static_cast<std::uint8_t>(t.is_dark ? 40 - k * 8 : 110 - k * 30)), 1.6};
            pen.cap = LineCap::Round;
            canvas.set_pen(pen);
            canvas.set_brush(Brush{});
            std::vector<Point> curve;
            const double amp = 9.0 + 4.0 * k;
            const double base = y + (62.0 + 40.0 + hero) / 2.0 - 1.0 + 6.0 * k;
            const double width = r.width + 200.0;
            const int waves = 3;
            const double seg = width / (2.0 * waves);
            double cx = r.x - 100.0;
            curve.push_back({cx, base});
            for (int i = 0; i < 2 * waves; ++i) {
                const double sign = (i + k) % 2 == 0 ? -1.0 : 1.0;
                curve.push_back({cx + seg * 0.35, base + sign * amp});
                curve.push_back({cx + seg * 0.65, base + sign * amp});
                curve.push_back({cx + seg, base});
                cx += seg;
            }
            canvas.draw_bezier(curve);
        }
        canvas.restore();
    }
    painter.text(Rect{x0, y, columnWidth, 36.0}, w.title, t.font(t.display_font_size + 4.0, true), t.text);
    y += 40.0;
    painter.text(Rect{x0, y, columnWidth, 22.0}, w.subtitle, t.font(t.font_size + 2.0), t.muted_text);
    y += hero;

    // Left: presets as cards; right: recent setups
    const double gap = 24.0;
    const double rightWidth = std::round(columnWidth * 0.38);
    const double leftWidth = columnWidth - rightWidth - gap;
    painter.text(Rect{x0, y, leftWidth, 20.0}, "Start", t.font(t.caption_font_size + 1.0, true), t.muted_text);
    painter.text(Rect{x0 + leftWidth + gap, y, rightWidth, 20.0}, w.recent_title, t.font(t.caption_font_size + 1.0, true), t.muted_text);
    y += 28.0;
    const double cardWidth = (leftWidth - cardGap) / 2.0;
    for (std::size_t i = 0; i < w.presets.size(); ++i) {
        const PresetCard& preset = w.presets[i];
        const std::size_t column = i % 2;
        const std::size_t row = i / 2;
        const double cx = x0 + static_cast<double>(column) * (cardWidth + cardGap);
        const double cyy = y + static_cast<double>(row) * (cardHeight + cardGap);
        const Rect card{cx, cyy, cardWidth, cardHeight};
        const std::string id = "welcome.preset." + preset.id;
        const ControlState s = control_state(id);
        painter.surface(card, t.radius_large, t.surface, preset.primary ? with_alpha(t.accent_foreground, 150) : (s.hovered ? t.border_strong : t.border),
                        s.hovered ? Theme::Elevation::Overlay : Theme::Elevation::Raised);
        const Rect badge{card.x + 20.0, card.y + 22.0, 40.0, 40.0};
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(preset.primary ? t.accent : t.accent_subtle));
        canvas.draw_rounded_rect(badge, 10.0, 10.0);
        painter.icon(preset.icon, badge.adjusted(10.0, 10.0, -10.0, -10.0), preset.primary ? t.accent_text : t.accent_foreground);
        painter.text(Rect{card.x + 20.0, card.y + 74.0, card.width - 40.0, 22.0}, preset.title, t.font(t.title_font_size, true), t.text);
        painter.text_block(Rect{card.x + 20.0, card.y + 98.0, card.width - 40.0, 40.0}, preset.description, t.font(t.font_size), t.muted_text, 18.0, 2);
        if (!preset.action_label.empty()) {
            const double bw = painter.button_width(preset.action_label, false);
            const Rect button{card.x + 20.0, card.bottom() - 48.0, bw, 30.0};
            ControlState bs = s;
            bs.focused = false;
            painter.button(button, preset.action_label, preset.primary ? ButtonKind::Primary : ButtonKind::Secondary, bs);
            painter.icon(Icon::ChevronRight, Rect{card.right() - 34.0, card.bottom() - 41.0, 16.0, 16.0}, s.hovered ? t.accent_foreground : t.subtle_text);
        }
        if (s.focused) {
            painter.focus_ring(card, t.radius_large);
        }
        regions.add(HitRegion{card, id, preset.description, true});
    }

    // Recent setups as one card of rows
    const double rx = x0 + leftWidth + gap;
    const double rowHeight = 68.0;
    const Rect list{rx, y, rightWidth, listHeight};
    painter.surface(list, t.radius_large, t.surface, t.border, Theme::Elevation::Raised);
    if (w.recent.empty()) {
        painter.text(list, w.recent_empty, t.font(t.font_size), t.subtle_text, Align::Center);
    }
    double ry = list.y + 4.0;
    for (std::size_t i = 0; i < w.recent.size(); ++i) {
        const RecentSetup& recent = w.recent[i];
        const Rect row{list.x + 4.0, ry, list.width - 8.0, rowHeight};
        const std::string id = "welcome.recent." + recent.id;
        const ControlState s = control_state(id);
        if (s.hovered) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.hover));
            canvas.draw_rounded_rect(row, t.radius_medium + 2.0, t.radius_medium + 2.0);
        }
        if (i > 0) {
            canvas.set_pen(Pen{t.separator, 1.0});
            canvas.draw_line({row.x + 60.0, row.y + 0.5}, {row.right() - 12.0, row.y + 0.5});
        }
        const Rect icon{row.x + 14.0, row.center().y - 18.0, 36.0, 36.0};
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(t.surface_sunken));
        canvas.draw_rounded_rect(icon, 9.0, 9.0);
        painter.icon(recent.icon, icon.adjusted(9.0, 9.0, -9.0, -9.0), t.muted_text);
        const Font whenFont = t.font(t.caption_font_size + 0.5);
        const double whenWidth = painter.text_width(whenFont, recent.when) + 1.0;
        painter.text(Rect{row.right() - whenWidth - 14.0, row.y + 12.0, whenWidth, 18.0}, recent.when, whenFont, t.subtle_text);
        painter.text(Rect{icon.right() + 14.0, row.y + 11.0, row.width - whenWidth - 100.0, 20.0}, recent.title, t.font(t.font_size + 0.5, true), t.text);
        double tx = icon.right() + 14.0;
        for (const std::string& tag : recent.tags) {
            const Font tagFont = t.font(t.caption_font_size, true);
            const double tw = painter.text_width(tagFont, tag) + 12.0;
            const Rect tagRect{tx, row.y + 36.0, tw, 18.0};
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.accent_subtle));
            canvas.draw_rounded_rect(tagRect, t.radius_small, t.radius_small);
            painter.text(tagRect, tag, tagFont, t.accent_foreground, Align::Center);
            tx += tw + 6.0;
        }
        painter.text(Rect{tx + 4.0, row.y + 35.0, row.right() - tx - 18.0, 20.0}, recent.subtitle, t.font(t.caption_font_size + 0.5), t.muted_text);
        if (s.focused) {
            painter.focus_ring(row, t.radius_medium + 2.0);
        }
        regions.add(HitRegion{row, id, recent.subtitle, true});
        ry += rowHeight;
    }

    if (!w.footer.empty()) {
        const double fy = std::max(y + rows * (cardHeight + cardGap) + 18.0, list.bottom() + 34.0);
        const Font footerFont = t.font(t.font_size);
        const double kw = palette_shortcut_width(painter, t);
        const double tw = painter.text_width(footerFont, w.footer);
        const double total = tw + kw + 10.0;
        double fx = x0 + (columnWidth - total) / 2.0;
        painter.text(Rect{fx, fy, tw + 1.0, 22.0}, w.footer, footerFont, t.muted_text);
        fx += tw + 10.0;
        draw_palette_shortcut(painter, t, Rect{fx, fy + 1.0, kw, 20.0});
    }
    return canvas.take();
}

//=============================================================================================================

Rect WorkbenchShell::toast_rect(std::size_t index) const
{
    const Areas a = areas();
    double bottom = (m_strip ? a.strip.y : a.status.y) - 16.0;
    for (std::size_t i = m_toasts.size(); i-- > index + 1;) {
        const ToastMessage& toast = m_toasts[i].toast;
        bottom -= (toast.action_label.empty() ? 76.0 : 100.0) + 10.0;
    }
    const ToastMessage& toast = m_toasts[index].toast;
    const double h = toast.action_label.empty() ? 76.0 : 100.0;
    return Rect{a.inspector.x - kToastWidth - 16.0, bottom - h, kToastWidth, h};
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_toast(const ShownToast& shown, const Rect& layer, const Rect& card)
{
    const Theme& t = m_theme;
    Canvas canvas(layer.width, layer.height);
    canvas.set_antialiasing(true);
    canvas.translate(-layer.x, -layer.y);
    canvas.set_opacity(std::clamp(ease_out(shown.appear), 0.0, 1.0));
    const ChromePainter painter(canvas, t, *m_metrics);
    const ToastMessage& toast = shown.toast;
    const Color color = severity_color(t, toast.severity);
    painter.surface(card, t.radius_large - 2.0, t.surface_raised, t.border, Theme::Elevation::Overlay);
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(color));
    canvas.draw_rounded_rect(Rect{card.x + 6.0, card.y + 12.0, 3.0, card.height - 24.0}, 1.5, 1.5);
    const Rect badge{card.x + 20.0, card.y + 16.0, 28.0, 28.0};
    canvas.set_brush(Brush::solid(with_alpha(color, t.is_dark ? 46 : 30)));
    canvas.draw_ellipse(badge.center(), 14.0, 14.0);
    painter.icon(severity_icon(toast.severity), badge.adjusted(6.0, 6.0, -6.0, -6.0), toast.severity == StatusSeverity::AlarmMedium && !t.is_dark ? t.warning : color);
    painter.text(Rect{card.x + 60.0, card.y + 14.0, card.width - 100.0, 20.0}, toast.title, t.font(t.font_size + 0.5, true), t.text);
    painter.text_block(Rect{card.x + 60.0, card.y + 36.0, card.width - 84.0, 36.0}, toast.message, t.font(t.font_size - 0.5), t.muted_text, 17.0,
                       toast.action_label.empty() ? 2 : 1);
    const Rect close{card.right() - 34.0, card.y + 10.0, 24.0, 24.0};
    painter.icon_button(close, Icon::Close, control_state("toast.close." + toast.id));
    if (!toast.action_label.empty()) {
        const double w = painter.button_width(toast.action_label);
        const Rect action{card.x + 48.0, card.bottom() - 38.0, w, 26.0};
        ControlState s = control_state("toast.action." + toast.id);
        s.active = true;
        painter.button(action, toast.action_label, ButtonKind::Ghost, s);
    }
    return canvas.take();
}

//=============================================================================================================

Rect WorkbenchShell::alerts_rect() const
{
    const Areas a = areas();
    double h = 64.0;
    for (const AlertEntry& alert : m_alerts) {
        h += alert.detail.empty() ? 64.0 : 96.0;
    }
    h = std::min(std::max(h, 140.0), a.status.y - kTopHeight - 32.0);
    return Rect{m_width - 440.0 - 12.0, a.status.y - h - 8.0, 440.0, h};
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_alerts(const Rect& layer, const Rect& card)
{
    const Theme& t = m_theme;
    Canvas canvas(layer.width, layer.height);
    canvas.set_antialiasing(true);
    canvas.translate(-layer.x, -layer.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    m_alertRegions.clear();
    // The card lies below its controls and swallows clicks on its body
    m_alertRegions.add(HitRegion{card, "alert.card", {}, false});
    painter.surface(card, t.radius_large, t.surface_raised, t.border, Theme::Elevation::Overlay);
    painter.text(Rect{card.x + 20.0, card.y + 14.0, 200.0, 24.0}, "Alerts", t.font(t.title_font_size, true), t.text);
    // Counts per priority, shape and colour
    double cx = card.right() - 20.0;
    for (const StatusSeverity level : {StatusSeverity::AlarmLow, StatusSeverity::AlarmMedium, StatusSeverity::AlarmHigh}) {
        int count = 0;
        for (const AlertEntry& alert : m_alerts) {
            count += alert.priority == level && !alert.acknowledged ? 1 : 0;
        }
        const std::string label = std::to_string(count) + (level == StatusSeverity::AlarmHigh ? " high" : level == StatusSeverity::AlarmMedium ? " medium"
                                                                                                                                               : " low");
        const double w = painter.chip_width(label);
        painter.chip(Rect{cx - w, card.y + 16.0, w, 22.0}, label, count > 0 ? level : StatusSeverity::Neutral);
        cx -= w + 6.0;
    }
    double y = card.y + 56.0;
    canvas.set_pen(Pen{t.separator, 1.0});
    canvas.draw_line({card.x, y - 0.5}, {card.right(), y - 0.5});
    canvas.save();
    canvas.clip_rect(Rect{card.x, y, card.width, card.bottom() - y - 4.0});
    for (const AlertEntry& alert : m_alerts) {
        const double h = alert.detail.empty() ? 64.0 : 96.0;
        const Rect row{card.x + 8.0, y + 4.0, card.width - 16.0, h - 8.0};
        canvas.save();
        if (alert.acknowledged) {
            canvas.set_opacity(0.6);
        }
        const Color color = severity_color(t, alert.priority);
        if (!alert.acknowledged && (alert.priority == StatusSeverity::AlarmHigh || alert.priority == StatusSeverity::AlarmMedium)) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(with_alpha(color, t.is_dark ? 34 : 22)));
            canvas.draw_rounded_rect(row, t.radius_medium + 2.0, t.radius_medium + 2.0);
        }
        // Priority badge: filled shape with its icon
        const Rect badge{row.x + 10.0, row.y + 12.0, 28.0, 28.0};
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(color));
        canvas.draw_rounded_rect(badge, 8.0, 8.0);
        const Color ink = alert.priority == StatusSeverity::AlarmHigh ? t.alarm_high_text
            : alert.priority == StatusSeverity::AlarmMedium           ? t.alarm_medium_text
            : alert.priority == StatusSeverity::AlarmLow              ? t.alarm_low_text
                                                                      : t.accent_text;
        painter.icon(alert.acknowledged ? Icon::Check : severity_icon(alert.priority), badge.adjusted(6.0, 6.0, -6.0, -6.0), ink);
        const Font timeFont = t.mono_font(t.caption_font_size);
        const double tw = painter.text_width(timeFont, alert.time) + 1.0;
        painter.text(Rect{row.right() - tw - 12.0, row.y + 12.0, tw, 18.0}, alert.time, timeFont, t.subtle_text);
        painter.text(Rect{badge.right() + 12.0, row.y + 10.0, row.width - tw - 80.0, 20.0}, alert.title, t.font(t.font_size + 0.5, true), t.text);
        if (!alert.detail.empty()) {
            painter.text_block(Rect{badge.right() + 12.0, row.y + 32.0, row.width - 76.0, 36.0}, alert.detail, t.font(t.font_size - 0.5), t.muted_text, 17.0, 2);
        }
        canvas.restore();
        if (!alert.acknowledged) {
            const std::string id = "alert.acknowledge." + alert.id;
            const double bw = painter.button_width("Acknowledge");
            const Rect button{row.right() - bw - 8.0, row.bottom() - 34.0, bw, 26.0};
            painter.button(button, "Acknowledge", ButtonKind::Ghost, control_state(id));
            m_alertRegions.add(HitRegion{button, id, "Acknowledge", true});
        }
        y += h;
    }
    canvas.restore();
    return canvas.take();
}

//=============================================================================================================

Rect WorkbenchShell::dialog_rect() const
{
    if (!m_dialog) {
        return Rect{};
    }
    double h = 172.0;
    h += static_cast<double>(m_dialog->details.size()) * 28.0 + (m_dialog->details.empty() ? 0.0 : 20.0);
    h += m_dialog->acknowledgement.empty() ? 0.0 : 52.0;
    const double w = 500.0;
    return Rect{std::round((m_width - w) / 2.0), std::round((m_height - h) / 2.0 - 30.0), w, h};
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_dialog(const Rect& layer, const Rect& card)
{
    const Theme& t = m_theme;
    Canvas canvas(layer.width, layer.height);
    canvas.set_antialiasing(true);
    canvas.translate(-layer.x, -layer.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    const ConfirmationDialog& d = *m_dialog;
    m_dialogRegions.clear();
    // The card lies below its controls and swallows clicks on its body
    m_dialogRegions.add(HitRegion{card, "dialog.card", {}, false});
    const Color color = severity_color(t, d.severity);
    painter.surface(card, t.radius_large + 2.0, t.surface_raised, t.border, Theme::Elevation::Modal);
    const Rect badge{card.x + 24.0, card.y + 24.0, 40.0, 40.0};
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(with_alpha(color, t.is_dark ? 46 : 30)));
    canvas.draw_ellipse(badge.center(), 20.0, 20.0);
    painter.icon(severity_icon(d.severity), badge.adjusted(10.0, 10.0, -10.0, -10.0), d.severity == StatusSeverity::AlarmMedium && !t.is_dark ? t.warning : color);
    const double tx = badge.right() + 16.0;
    painter.text(Rect{tx, card.y + 24.0, card.right() - tx - 24.0, 24.0}, d.title, t.font(t.title_font_size + 2.0, true), t.text);
    double y = card.y + 52.0;
    y += painter.text_block(Rect{tx, y, card.right() - tx - 24.0, 40.0}, d.message, t.font(t.font_size), t.muted_text, 19.0, 3) + 12.0;
    if (!d.details.empty()) {
        const Rect box{tx, y, card.right() - tx - 24.0, static_cast<double>(d.details.size()) * 28.0 + 8.0};
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.set_brush(Brush::solid(t.surface_sunken));
        canvas.draw_rounded_rect(box.adjusted(0.5, 0.5, -0.5, -0.5), t.radius_medium, t.radius_medium);
        double ry = box.y + 4.0;
        for (const InspectorRow& row : d.details) {
            painter.text(Rect{box.x + 12.0, ry, box.width / 2.0, 28.0}, row.label, t.font(t.font_size - 0.5), t.muted_text);
            painter.text(Rect{box.x + box.width / 2.0, ry, box.width / 2.0 - 12.0, 28.0}, row.value, row.mono ? t.mono_font(t.font_size - 1.0) : t.font(t.font_size - 0.5),
                         t.text, Align::Right | Align::VCenter);
            ry += 28.0;
        }
        y = box.bottom() + 12.0;
    }
    if (!d.acknowledgement.empty()) {
        const std::string id = "dialog.acknowledge." + d.id;
        const Rect row{tx - 6.0, y, card.right() - tx - 18.0, 40.0};
        const ControlState s = control_state(id);
        if (s.hovered) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.hover));
            canvas.draw_rounded_rect(row, t.radius_medium, t.radius_medium);
        }
        const Rect box{tx, row.center().y - 9.0, 18.0, 18.0};
        if (m_dialogAcknowledged) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.accent));
            canvas.draw_rounded_rect(box, t.radius_small, t.radius_small);
            painter.icon(Icon::Check, box.adjusted(2.0, 2.0, -2.0, -2.0), t.accent_text);
        } else {
            canvas.set_pen(Pen{t.field_border, 1.5});
            canvas.set_brush(Brush::solid(t.field));
            canvas.draw_rounded_rect(box.adjusted(0.75, 0.75, -0.75, -0.75), t.radius_small, t.radius_small);
        }
        painter.text(Rect{box.right() + 10.0, row.y, row.right() - box.right() - 16.0, row.height}, d.acknowledgement, t.font(t.font_size), t.text);
        if (s.focused) {
            painter.focus_ring(row, t.radius_medium);
        }
        m_dialogRegions.add(HitRegion{row, id, {}, true});
    }
    const std::string cancel = "dialog.cancel." + d.id;
    const std::string confirm = "dialog.confirm." + d.id;
    // A destructive confirmation carries an icon: its width keeps the label whole
    const double cw = std::max(96.0, painter.button_width(d.confirm_label, d.destructive));
    const double kw = std::max(88.0, painter.button_width(d.cancel_label));
    const Rect confirmRect{card.right() - 24.0 - cw, card.bottom() - 24.0 - 34.0, cw, 34.0};
    const Rect cancelRect{confirmRect.x - 10.0 - kw, confirmRect.y, kw, 34.0};
    canvas.set_pen(Pen{t.separator, 1.0});
    canvas.draw_line({card.x + 1.0, confirmRect.y - 16.5}, {card.right() - 1.0, confirmRect.y - 16.5});
    const bool enabled = d.acknowledgement.empty() || m_dialogAcknowledged;
    if (!d.alternative_label.empty()) {
        const std::string alternative = "dialog.alternative." + d.id;
        const Rect alternativeRect{card.x + 24.0, confirmRect.y, std::max(88.0, painter.button_width(d.alternative_label)), 34.0};
        painter.button(alternativeRect, d.alternative_label, ButtonKind::Secondary, control_state(alternative));
        m_dialogRegions.add(HitRegion{alternativeRect, alternative, {}, true});
    }
    painter.button(cancelRect, d.cancel_label, ButtonKind::Secondary, control_state(cancel));
    painter.button(confirmRect, d.confirm_label, d.destructive ? ButtonKind::Danger : ButtonKind::Primary, control_state(confirm, enabled),
                   d.destructive ? std::optional<Icon>(Icon::Stop) : std::nullopt);
    m_dialogRegions.add(HitRegion{cancelRect, cancel, {}, true});
    if (enabled) {
        m_dialogRegions.add(HitRegion{confirmRect, confirm, {}, true});
    }
    return canvas.take();
}

//=============================================================================================================

namespace
{

constexpr double kArrangeWidth = 348.0;
constexpr double kArrangeHeader = 64.0;
constexpr double kArrangeSection = 30.0;
constexpr double kArrangeTileRow = 36.0;
constexpr double kArrangePanelRow = 46.0;
constexpr double kArrangeModes = 62.0;
constexpr double kArrangeFooter = 66.0;

/** @return What an inspector mode does, for people. */
std::string_view inspector_mode_hint(InspectorMode mode)
{
    switch (mode) {
        case InspectorMode::Always:
            return "Stays open while it has something to show.";
        case InspectorMode::Hidden:
            return "Stays closed; the eye opens it again.";
        case InspectorMode::Automatic:
            break;
    }
    return "Opens when you pick something or a step has details.";
}

} // namespace

Rect WorkbenchShell::arrange_rect() const
{
    const double h = kArrangeHeader + kArrangeSection + static_cast<double>(m_workspace.tile_ids().size()) * kArrangeTileRow + 8.0 + kArrangeSection +
        2.0 * kArrangePanelRow + kArrangeModes + kArrangeFooter;
    const double right = m_arrangeButton.width > 0.0 ? m_arrangeButton.right() + 6.0 : m_width - 16.0;
    const double x = std::clamp(right - kArrangeWidth, 8.0, std::max(8.0, m_width - kArrangeWidth - 8.0));
    const double top = kTopHeight + 4.0;
    return Rect{std::round(x), top, kArrangeWidth, std::min(h, std::max(160.0, m_height - top - kStatusHeight - 8.0))};
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_arrange(const Rect& layer, const Rect& card)
{
    const Theme& t = m_theme;
    Canvas canvas(layer.width, layer.height);
    canvas.set_antialiasing(true);
    canvas.translate(-layer.x, -layer.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    m_arrangeRegions.clear();
    // The card lies below its controls and swallows clicks on its body
    m_arrangeRegions.add(HitRegion{card, "arrange.card", {}, false});
    painter.surface(card, t.radius_large, t.surface_raised, t.border, Theme::Elevation::Overlay);
    canvas.save();
    canvas.clip_rect(card);

    // Heading: what the popover is about and for which step
    std::string step;
    for (const WorkflowStep& s : m_steps) {
        if (s.state == WorkflowStep::State::Current) {
            step = s.label;
        }
    }
    const double inset = 18.0;
    painter.text(Rect{card.x + inset, card.y + 14.0, card.width - 2.0 * inset - 32.0, 22.0}, "Layout", t.font(t.title_font_size, true), t.text);
    painter.text(Rect{card.x + inset, card.y + 36.0, card.width - 2.0 * inset - 32.0, 18.0},
                 step.empty() ? std::string("Show what you need, hide the rest") : std::format("What the {} step shows", step), t.font(t.caption_font_size + 0.5),
                 t.muted_text);
    const Rect close{card.right() - 12.0 - 28.0, card.y + 12.0, 28.0, 28.0};
    painter.icon_button(close, Icon::Close, control_state("arrange.close"));
    m_arrangeRegions.add(HitRegion{close, "arrange.close", "Close", true});
    double y = card.y + kArrangeHeader;
    canvas.set_pen(Pen{t.separator, 1.0});
    canvas.draw_line({card.x + 1.0, y - 0.5}, {card.right() - 1.0, y - 0.5});

    const Font sectionFont = t.font(t.caption_font_size, true);
    const Font rowFont = t.font(t.font_size, true);
    const Font detailFont = t.font(t.caption_font_size + 0.5);
    const auto section = [&](std::string_view title) {
        painter.text(Rect{card.x + inset, y + 8.0, card.width - 2.0 * inset, kArrangeSection - 8.0}, title, sectionFont, t.subtle_text);
        y += kArrangeSection;
    };
    // A row with an icon, a name, a line under it and an eye that shows or hides what it names
    const auto row = [&](const std::string& id, Icon icon, const std::string& name, const std::string& detail, bool shown, bool enabled, double height) {
        const Rect r{card.x + 8.0, y, card.width - 16.0, height};
        const ControlState s = control_state(id, enabled);
        if (s.hovered && enabled) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.hover));
            canvas.draw_rounded_rect(r.adjusted(0.0, 2.0, 0.0, -2.0), t.radius_medium, t.radius_medium);
        }
        const Color ink = shown ? t.text : t.muted_text;
        painter.icon(icon, Rect{r.x + 10.0, r.center().y - 9.0, 18.0, 18.0}, shown ? t.muted_text : t.subtle_text);
        const double textX = r.x + 38.0;
        const double textW = r.width - 38.0 - 44.0;
        if (detail.empty()) {
            painter.text(Rect{textX, r.y, textW, r.height}, name, rowFont, ink);
        } else {
            painter.text(Rect{textX, r.y + 5.0, textW, 20.0}, name, rowFont, ink);
            painter.text(Rect{textX, r.y + 24.0, textW, 16.0}, painter.elided(detail, detailFont, textW), detailFont, t.subtle_text);
        }
        // The eye: open in the accent while shown, struck through while hidden
        const Rect eye{r.right() - 6.0 - 30.0, r.center().y - 15.0, 30.0, 30.0};
        canvas.save();
        if (!enabled) {
            canvas.set_opacity(0.4);
        }
        if (shown) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.accent_subtle));
            canvas.draw_rounded_rect(eye, t.radius_medium, t.radius_medium);
        }
        painter.icon(shown ? Icon::Eye : Icon::EyeOff, eye.adjusted(6.0, 6.0, -6.0, -6.0), shown ? t.accent_foreground : t.subtle_text);
        canvas.restore();
        if (s.focused) {
            painter.focus_ring(r, t.radius_medium);
        }
        if (enabled) {
            m_arrangeRegions.add(HitRegion{r, id, (shown ? "Hide " : "Show ") + name, true});
        }
        y += height;
    };

    section("VIEWS");
    for (const std::string& id : m_workspace.tile_ids()) {
        const WorkbenchTile* tile = m_workspace.tile(id);
        if (tile == nullptr) {
            continue;
        }
        const bool undocked = std::ranges::any_of(m_workspace.layout().detached(), [&id](const TileLayout::ParkedTile& d) { return d.tile == id; });
        if (!undocked) {
            row("arrange.tile." + id, tile->icon, tile->title, std::string(), !m_workspace.is_hidden(id), true, kArrangeTileRow);
            continue;
        }
        // An undocked tile: its own window, with a button that docks it
        const Rect r{card.x + 8.0, y, card.width - 16.0, kArrangeTileRow};
        const std::string dockId = "arrange.dock." + id;
        const ControlState s = control_state(dockId);
        const Rect dock{r.right() - 6.0 - 86.0, r.center().y - 13.0, 86.0, 26.0};
        painter.icon(tile->icon, Rect{r.x + 10.0, r.center().y - 9.0, 18.0, 18.0}, t.muted_text);
        const double textW = dock.x - 8.0 - (r.x + 38.0);
        painter.text(Rect{r.x + 38.0, r.y + 1.0, textW, 18.0}, painter.elided(tile->title, rowFont, textW), rowFont, t.text);
        painter.text(Rect{r.x + 38.0, r.y + 18.0, textW, 15.0}, "Undocked \xC2\xB7 own window", detailFont, t.subtle_text);
        painter.button(dock, "Dock", ButtonKind::Secondary, s, Icon::Dock);
        m_arrangeRegions.add(HitRegion{dock, dockId, "Dock " + tile->title + " into the main window where it was", true});
        y += kArrangeTileRow;
    }
    y += 8.0;
    section("SIDE PANELS");
    row("arrange.side_panel", Icon::PanelLeft, "Side panel", m_sideRequested ? m_sideTitle : std::string("None in this step"), m_sideRequested && !m_sideCollapsed,
        m_sideRequested, kArrangePanelRow);
    std::string inspector = m_inspectorTitle;
    if (m_inspectorClosed) {
        inspector = std::format("Closed until you open it ({})", shortcut_text(inspector_shortcut));
    } else if (m_sections.empty()) {
        inspector = "Nothing to show yet";
    } else if (m_inspectorTarget <= 0.0) {
        inspector = m_inspectorMode == InspectorMode::Hidden ? "Hidden in every step" : "Closed until you pick something";
    }
    row("arrange.inspector", Icon::PanelRight, "Inspector", inspector, m_inspectorTarget > 0.0, true, kArrangePanelRow);
    // When the inspector opens
    {
        const std::array<InspectorMode, 3> modes{InspectorMode::Automatic, InspectorMode::Always, InspectorMode::Hidden};
        const std::vector<std::string> labels{"Automatic", "Always", "Hidden"};
        const Rect control{card.x + inset + 30.0, y + 4.0, card.width - 2.0 * inset - 30.0, 30.0};
        int selected = 0;
        int hovered = -1;
        const double w = control.width / 3.0;
        for (std::size_t i = 0; i < modes.size(); ++i) {
            const std::string id = "arrange.inspector_mode." + std::string(inspector_mode_name(modes[i]));
            if (modes[i] == m_inspectorMode) {
                selected = static_cast<int>(i);
            }
            if (m_hovered == id) {
                hovered = static_cast<int>(i);
            }
            m_arrangeRegions.add(HitRegion{Rect{control.x + w * static_cast<double>(i), control.y, w, control.height}, id,
                                           std::format("Inspector: {}", inspector_mode_hint(modes[i])), true});
        }
        ControlState s;
        s.focused = starts_with(m_focus, "arrange.inspector_mode.");
        painter.segmented(control, labels, selected, hovered, s);
        painter.text(Rect{control.x + 2.0, control.bottom() + 4.0, control.width, 18.0}, inspector_mode_hint(m_inspectorMode), detailFont, t.muted_text);
        y += kArrangeModes;
    }

    // Reset: the layout the step had at first
    canvas.set_pen(Pen{t.separator, 1.0});
    canvas.draw_line({card.x + 1.0, y + 0.5}, {card.right() - 1.0, y + 0.5});
    const Rect reset{card.x + inset, y + 16.0, card.width - 2.0 * inset, 34.0};
    painter.button(reset, "Reset layout", ButtonKind::Secondary, control_state("arrange.reset"), Icon::Refresh);
    m_arrangeRegions.add(HitRegion{reset, "arrange.reset", step.empty() ? std::string("Show the views as at first") : std::format("Show the views of {} as at first", step), true});
    canvas.restore();
    return canvas.take();
}

//=============================================================================================================

namespace
{

constexpr double kVersionWidth = 372.0;
constexpr double kVersionHeader = 70.0;
constexpr double kVersionNotice = 40.0;
constexpr double kVersionSection = 30.0;
constexpr double kVersionRow = 24.0;
constexpr double kVersionButtons = 50.0;

} // namespace

Rect WorkbenchShell::version_rect() const
{
    double h = kVersionHeader + (m_version.notice.empty() ? 0.0 : kVersionNotice);
    if (!m_version.rows.empty()) {
        h += kVersionSection + static_cast<double>(m_version.rows.size()) * kVersionRow + 8.0;
    }
    if (!m_version.notes.empty() || !m_version.notes_actions.empty()) {
        h += kVersionSection + (m_version.notes.empty() ? 0.0 : 22.0) + (m_version.notes_actions.empty() ? 0.0 : kVersionButtons - 8.0);
    }
    h += m_version.actions.empty() ? 12.0 : kVersionButtons + 16.0;
    const double left = m_versionButton.width > 0.0 ? m_versionButton.x : 16.0;
    const double x = std::clamp(left, 8.0, std::max(8.0, m_width - kVersionWidth - 8.0));
    const double top = kTopHeight + 4.0;
    return Rect{std::round(x), top, kVersionWidth, std::min(h, std::max(160.0, m_height - top - kStatusHeight - 8.0))};
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_version(const Rect& layer, const Rect& card)
{
    const Theme& t = m_theme;
    Canvas canvas(layer.width, layer.height);
    canvas.set_antialiasing(true);
    canvas.translate(-layer.x, -layer.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    m_versionRegions.clear();
    m_versionRegions.add(HitRegion{card, "version.card", {}, false});
    painter.surface(card, t.radius_large, t.surface_raised, t.border, Theme::Elevation::Overlay);
    canvas.save();
    canvas.clip_rect(card);

    const double inset = 18.0;
    const Font titleFont = t.font(t.title_font_size, true);
    const Font captionFont = t.font(t.caption_font_size + 0.5);
    const Font sectionFont = t.font(t.caption_font_size, true);
    const Font rowFont = t.font(t.font_size);
    // Heading: the version and the channel's badge, the channel and the last check under it
    const double titleWidth = std::min(painter.text_width(titleFont, m_version.title) + 1.0, card.width - 2.0 * inset - 40.0);
    painter.text(Rect{card.x + inset, card.y + 14.0, titleWidth, 24.0}, painter.elided(m_version.title, titleFont, titleWidth), titleFont, t.text);
    if (!m_version.channel.empty()) {
        const double badge = painter.chip_width(m_version.channel);
        painter.chip(Rect{card.x + inset + titleWidth + 10.0, card.y + 15.0, badge, 22.0}, m_version.channel, m_version.channel_severity);
    }
    painter.text(Rect{card.x + inset, card.y + 40.0, card.width - 2.0 * inset - 32.0, 18.0}, painter.elided(m_version.subtitle, captionFont, card.width - 2.0 * inset - 32.0),
                 captionFont, t.muted_text);
    const Rect close{card.right() - 12.0 - 28.0, card.y + 12.0, 28.0, 28.0};
    painter.icon_button(close, Icon::Close, control_state("version.close"));
    m_versionRegions.add(HitRegion{close, "version.close", "Close", true});
    double y = card.y + kVersionHeader;
    canvas.set_pen(Pen{t.separator, 1.0});
    canvas.draw_line({card.x + 1.0, y - 0.5}, {card.right() - 1.0, y - 0.5});

    if (!m_version.notice.empty()) {
        painter.status_mark(Point{card.x + inset + 6.0, y + kVersionNotice / 2.0}, 10.0, m_version.notice_severity);
        painter.text(Rect{card.x + inset + 20.0, y, card.width - 2.0 * inset - 20.0, kVersionNotice},
                     painter.elided(m_version.notice, t.font(t.font_size, true), card.width - 2.0 * inset - 20.0), t.font(t.font_size, true), t.text);
        y += kVersionNotice;
    }
    const auto section = [&](std::string_view title) {
        painter.text(Rect{card.x + inset, y + 10.0, card.width - 2.0 * inset, kVersionSection - 10.0}, title, sectionFont, t.subtle_text);
        y += kVersionSection;
    };
    // A row of buttons; an external one ends in "↗"
    const auto buttons = [&](const std::vector<VersionAction>& actions) {
        double x = card.x + inset;
        for (const VersionAction& action : actions) {
            const std::string label = action.external ? action.label + " \xE2\x86\x97" : action.label;
            const double w = std::min(painter.button_width(label) + 4.0, card.right() - inset - x);
            if (w < 40.0) {
                break;
            }
            const Rect button{x, y + 8.0, w, 34.0};
            painter.button(button, label, action.primary ? ButtonKind::Primary : ButtonKind::Secondary, control_state(action.command));
            m_versionRegions.add(HitRegion{button, action.command, action.label, true});
            x = button.right() + 8.0;
        }
        y += kVersionButtons - 8.0;
    };
    if (!m_version.rows.empty()) {
        section("BUILD");
        const double labelWidth = 92.0;
        for (const InspectorRow& row : m_version.rows) {
            painter.text(Rect{card.x + inset, y, labelWidth, kVersionRow}, row.label, rowFont, t.muted_text);
            const Font valueFont = row.mono ? t.mono_font(t.font_size - 0.5) : rowFont;
            const double valueWidth = card.width - 2.0 * inset - labelWidth;
            painter.text(Rect{card.x + inset + labelWidth, y, valueWidth, kVersionRow}, painter.elided(row.value, valueFont, valueWidth), valueFont, t.text);
            y += kVersionRow;
        }
        y += 8.0;
    }
    if (!m_version.notes.empty() || !m_version.notes_actions.empty()) {
        section("WHAT'S NEW");
        if (!m_version.notes.empty()) {
            painter.text(Rect{card.x + inset, y, card.width - 2.0 * inset, 20.0}, painter.elided(m_version.notes, rowFont, card.width - 2.0 * inset), rowFont, t.text);
            y += 22.0;
        }
        if (!m_version.notes_actions.empty()) {
            buttons(m_version.notes_actions);
        }
    }
    if (!m_version.actions.empty()) {
        y += 8.0;
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({card.x + 1.0, y + 0.5}, {card.right() - 1.0, y + 0.5});
        y += 4.0;
        buttons(m_version.actions);
    }
    canvas.restore();
    return canvas.take();
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_tooltip(const Rect& layer, const std::string& text) const
{
    const Theme& t = m_theme;
    Canvas canvas(layer.width, layer.height);
    canvas.set_antialiasing(true);
    const ChromePainter painter(canvas, t, *m_metrics);
    const Rect tip{12.0, 12.0, layer.width - 24.0, layer.height - 24.0};
    const Color fill = t.is_dark ? Color{226, 232, 240} : Color{24, 36, 52};
    painter.shadow(tip, t.radius_medium, t.shadow_raised);
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(fill));
    canvas.draw_rounded_rect(tip, t.radius_medium, t.radius_medium);
    painter.text(tip.adjusted(10.0, 0.0, -10.0, 0.0), text, t.font(t.caption_font_size + 0.5), t.is_dark ? Color{20, 26, 33} : Color{236, 242, 248});
    return canvas.take();
}

//=============================================================================================================

TileWorkspace& WorkbenchShell::workspace() const
{
    return m_workspace;
}

//=============================================================================================================

const Theme& WorkbenchShell::theme() const
{
    return m_theme;
}

//=============================================================================================================

RecordingState WorkbenchShell::recording() const
{
    return m_recording;
}

//=============================================================================================================

const std::vector<InspectorSection>& WorkbenchShell::inspector_sections() const
{
    return m_sections;
}

//=============================================================================================================

bool WorkbenchShell::alert_centre_open() const
{
    return m_alertsOpen;
}

//=============================================================================================================

const ConfirmationDialog* WorkbenchShell::dialog() const
{
    return m_dialog ? &*m_dialog : nullptr;
}

//=============================================================================================================

const std::string& WorkbenchShell::focused_control() const
{
    return m_focus;
}

//=============================================================================================================

const std::shared_ptr<const Image>& WorkbenchShell::brand_image() const
{
    return m_brandImage;
}

//=============================================================================================================

const std::string& WorkbenchShell::inspector_title() const
{
    return m_inspectorTitle;
}

//=============================================================================================================

InspectorMode WorkbenchShell::inspector_mode() const
{
    return m_inspectorMode;
}

//=============================================================================================================

bool WorkbenchShell::inspector_shown() const
{
    return m_inspectorTarget > 0.0;
}

//=============================================================================================================

bool WorkbenchShell::inspector_closed() const
{
    return m_inspectorClosed;
}

//=============================================================================================================

bool WorkbenchShell::inspector_has_unseen_content() const
{
    return m_inspectorUnseen;
}

//=============================================================================================================

bool WorkbenchShell::side_collapsed() const
{
    return m_sideCollapsed;
}

//=============================================================================================================

bool WorkbenchShell::has_side_panel() const
{
    return m_sideRequested;
}

//=============================================================================================================

bool WorkbenchShell::side_panel_shown() const
{
    return m_sideTarget > 0.0;
}

//=============================================================================================================

const std::string& WorkbenchShell::side_panel_title() const
{
    return m_sideTitle;
}

//=============================================================================================================

RenderSurfaceClient* WorkbenchShell::side_panel_client() const
{
    return m_sideClient;
}

//=============================================================================================================

void WorkbenchShell::mark_panel_menu_items(std::vector<MenuItemDescription>& menus) const
{
    for (MenuItemDescription& item : menus) {
        if (item.id == "ui.sidebar.toggle" || item.id == "panel.side_panel") {
            item.checkable = true;
            item.checked = side_panel_shown();
            item.enabled = item.enabled && has_side_panel();
        } else if (item.id == "ui.inspector.toggle" || item.id == "panel.inspector") {
            item.checkable = true;
            item.checked = inspector_shown();
        }
        mark_panel_menu_items(item.children);
    }
}

//=============================================================================================================

unsigned WorkbenchShell::panel_menu_state() const
{
    return (side_panel_shown() ? 1U : 0U) | (has_side_panel() ? 2U : 0U) | (inspector_shown() ? 4U : 0U);
}

//=============================================================================================================

bool WorkbenchShell::layout_popover_open() const
{
    return m_arrangeOpen;
}

//=============================================================================================================

CommandPalette& WorkbenchShell::palette()
{
    return m_palette;
}
