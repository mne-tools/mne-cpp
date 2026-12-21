//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     form_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of the FormView.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "form_view.h"
#include "panel.h"
#include "../models/item_list.h"
#include "../models/item_tree.h"
#include "../figures/canvas.h"
#include <mne/base/string_utils.h>
#include <mne/viz/workbench/chrome_painter.h>
#include <mne/viz/workbench/icons.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATIC FUNCTIONS
//=============================================================================================================

namespace
{

// Full-target quad as a strip: (x, y) in clip space, (u, v) with v = 0 at the top of the texture
constexpr std::array<float, 16> kQuad = {-1.f, 1.f, 0.f, 0.f, -1.f, -1.f, 0.f, 1.f, 1.f, 1.f, 1.f, 0.f, 1.f, -1.f, 1.f, 1.f};

constexpr double kDisabledOpacity = 0.4;
constexpr double kWheelNotch = 120.0;
constexpr double kScrollPerNotch = 48.0;

bool is_text_kind(SettingField::Kind kind)
{
    return kind == SettingField::Kind::Text || kind == SettingField::Kind::Path || kind == SettingField::Kind::Directory;
}

bool is_number_kind(SettingField::Kind kind)
{
    return kind == SettingField::Kind::Int || kind == SettingField::Kind::Double;
}

std::string utf8(char32_t c)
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

void pop_code_point(std::string& text)
{
    while (!text.empty()) {
        const auto byte = static_cast<unsigned char>(text.back());
        text.pop_back();
        if ((byte & 0xC0) != 0x80) {
            break;
        }
    }
}

constexpr double kCheckBoxSize = 18.0;
constexpr double kSwitchWidth = 36.0;
constexpr double kSwitchHeight = 20.0;
constexpr double kControlRadius = 4.0;
constexpr double kRowInset = 16.0;
constexpr double kTreeIndent = 16.0;

std::string upper(std::string text)
{
    for (char& c : text) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return text;
}

Color tone_color(const Theme& theme, SettingField::Tone tone)
{
    switch (tone) {
        case SettingField::Tone::Positive:
            return theme.positive;
        case SettingField::Tone::Warning:
            return theme.warning;
        case SettingField::Tone::Negative:
            return theme.negative;
        case SettingField::Tone::Normal:
            break;
    }
    return theme.muted_text;
}

Pen line_pen(Color color, double width)
{
    Pen pen;
    pen.color = color;
    pen.width = width;
    pen.cap = LineCap::Round;
    pen.join = LineJoin::Round;
    return pen;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FormView::FormView(SettingsForm& form, Theme theme)
: m_form(form)
, m_theme(std::move(theme))
{
    m_listener = m_form.add_listener([this](const std::string&, const std::optional<SettingValue>&) {
        // Values may show or enable other fields
        invalidate();
    });
    m_structureListener = m_form.add_structure_listener([this](const std::string& key) {
        if (key == m_focus && !m_form.field(key)) {
            m_focus.clear();
        }
        invalidate();
    });

    GPUPipeline overlay;
    overlay.shader = "screen_overlay";
    overlay.bindings = {{4 * sizeof(float), false}};
    overlay.attributes = {{0, 0, GPUVertexFormat::Float2, 0}, {1, 0, GPUVertexFormat::Float2, 2 * sizeof(float)}};
    overlay.topology = GPUTopology::TriangleStrip;
    overlay.blend = GPUBlend::Alpha;
    m_pipeline = m_resources.create_pipeline(std::move(overlay));
    m_quad = m_resources.create_buffer(GPUBufferUsage::Vertex);
    m_resources.set_buffer_values(m_quad, std::span<const float>(kQuad));
}

//=============================================================================================================

FormView::FormView(Panel& panel, Theme theme)
: FormView(panel.form(), std::move(theme))
{
    m_panel = &panel;
    for (const auto& [key, list] : panel.lists()) {
        const int id = list->add_listener([this](ItemList::Change change) {
            if (change == ItemList::Change::Items) {
                invalidate();
            } else {
                update();
            }
        });
        m_listListeners.emplace_back(list.get(), id);
    }
    for (const auto& [key, tree] : panel.trees()) {
        const int id = tree->add_listener([this, name = key](ItemTree::Change change) {
            // Fewer visible nodes scroll less; the box keeps its size
            if (change != ItemTree::Change::Selection && m_listScroll.contains(name)) {
                scroll_list(name, m_listScroll[name]);
            }
            update();
        });
        m_treeListeners.emplace_back(tree.get(), id);
    }
}

//=============================================================================================================

FormView::~FormView()
{
    for (const auto& [list, id] : m_listListeners) {
        list->remove_listener(id);
    }
    for (const auto& [tree, id] : m_treeListeners) {
        tree->remove_listener(id);
    }
    m_form.remove_listener(m_listener);
    m_form.remove_listener(m_structureListener);
}

//=============================================================================================================

void FormView::set_theme(Theme theme)
{
    m_theme = std::move(theme);
    invalidate();
}

//=============================================================================================================

void FormView::set_text_metrics(const TextMetrics* metrics)
{
    m_metrics = metrics ? metrics : &m_approximateMetrics;
    invalidate();
}

//=============================================================================================================

void FormView::set_view_size(double width, double height)
{
    m_width = std::max(0.0, width);
    m_height = std::max(0.0, height);
    invalidate();
}

//=============================================================================================================

double FormView::content_height() const
{
    layout();
    return m_contentHeight;
}

//=============================================================================================================

void FormView::set_scroll_offset(double offset)
{
    const double clamped = clamped_scroll(offset);
    if (clamped != m_scroll) {
        m_scroll = clamped;
        update();
    }
}

//=============================================================================================================

double FormView::clamped_scroll(double offset) const
{
    return std::clamp(offset, 0.0, std::max(0.0, content_height() - m_height));
}

//=============================================================================================================

std::optional<Rect> FormView::editor_rect(const std::string& key, Part part) const
{
    const Row* found = row(key);
    if (!found) {
        return std::nullopt;
    }
    Rect rect = found->editor;
    switch (part) {
        case Part::Decrement:
            rect = found->decrement;
            break;
        case Part::Increment:
            rect = found->increment;
            break;
        case Part::Track:
            rect = found->track;
            break;
        case Part::Field:
            rect = found->field;
            break;
        case Part::Browse:
            rect = found->browse;
            break;
        case Part::Editor:
            break;
    }
    if (rect.empty()) {
        return std::nullopt;
    }
    return Rect{rect.x, rect.y - m_scroll, rect.width, rect.height};
}

//=============================================================================================================

void FormView::invalidate()
{
    m_dirty = true;
    m_scroll = std::clamp(m_scroll, 0.0, std::max(0.0, content_height() - m_height));
    update();
}

//=============================================================================================================

void FormView::layout() const
{
    if (!m_dirty) {
        return;
    }
    m_dirty = false;
    m_rows.clear();

    const Theme& t = m_theme;
    const double width = std::max(m_width - 2.0 * t.padding, 1.0);
    const double inset = kRowInset;
    const double editorHeight = t.control_height;
    double y = t.padding;

    if (!m_form.title().empty()) {
        Row title;
        title.type = Row::Type::Title;
        title.key = m_form.title();
        title.rect = Rect{t.padding, y, width, std::round(t.title_font_size * 1.6)};
        m_rows.push_back(title);
        y += title.rect.height + t.spacing;
    }

    bool anyCard = false;
    for (const std::string& group : m_form.groups()) {
        std::vector<const SettingField*> fields;
        for (const SettingField& f : m_form.fields()) {
            if (f.group == group && m_form.is_visible(f.key)) {
                fields.push_back(&f);
            }
        }
        if (fields.empty()) {
            continue;
        }
        if (anyCard) {
            y += 2.0 * t.spacing;
        }
        anyCard = true;
        if (!group.empty()) {
            Row header;
            header.type = Row::Type::Group;
            header.key = group;
            header.rect = Rect{t.padding + 2.0, y, width - 2.0, std::round(t.small_font_size * 2.3)};
            m_rows.push_back(header);
            y += header.rect.height;
        }
        Row card;
        card.type = Row::Type::Card;
        card.rect = Rect{t.padding, y, width, 0.0};
        const std::size_t cardIndex = m_rows.size();
        m_rows.push_back(card);

        // Links follow each other in a row that wraps: where the next one goes, and the top of its line
        double linkX = -1.0;
        double linkTop = 0.0;
        for (const SettingField* f : fields) {
            const bool link = f->kind == SettingField::Kind::Action && f->link;
            if (!link && linkX >= 0.0) {
                y = linkTop + t.row_height;
                linkX = -1.0;
            }
            Row r;
            r.key = f->key;
            r.rect = Rect{t.padding, y, width, t.row_height};
            if (link) {
                const double left = r.rect.x + inset;
                const double right = r.rect.right() - inset;
                const double w = std::min(right - left, m_metrics->advance(t.font(t.font_size), f->label + " \xE2\x86\x97") + 3.0 * t.spacing);
                if (linkX < 0.0) {
                    linkX = left;
                    linkTop = y;
                } else if (linkX + w > right) {
                    linkX = left;
                    linkTop += editorHeight + t.spacing;
                }
                r.editor = Rect{linkX, linkTop + std::round((t.row_height - editorHeight) / 2.0), w, editorHeight};
                r.rect = r.editor;
                linkX += w + t.spacing;
                m_rows.push_back(r);
                continue;
            }
            // An item list or tree: its label above a box of its visible rows
            if (f->kind == SettingField::Kind::Custom && is_list(f->key)) {
                const ItemList* items = list_of(f->key);
                const int visibleRows = items ? items->visible_rows() : tree_of(f->key)->visible_rows();
                const double labelHeight = f->label.empty() ? inset : std::round(t.row_height * 0.75);
                const double box = visibleRows * list_row_height() + 2.0;
                r.rect.height = labelHeight + box + inset;
                r.editor = Rect{r.rect.x + inset, y + labelHeight, width - 2.0 * inset, box};
                m_rows.push_back(r);
                y += r.rect.height;
                continue;
            }
            const double right = r.rect.right() - inset;
            const double inner = width - 2.0 * inset;
            const double editorWidth = std::min(t.editor_width, std::round(inner * 0.55));
            const double top = y + (t.row_height - editorHeight) / 2.0;
            switch (f->kind) {
                case SettingField::Kind::Bool: {
                    if (f->style == SettingField::Style::Switch) {
                        r.editor = Rect{right - kSwitchWidth, y + std::round((t.row_height - kSwitchHeight) / 2.0), kSwitchWidth, kSwitchHeight};
                        break;
                    }
                    const double h = kCheckBoxSize;
                    r.editor = Rect{right - h, y + std::round((t.row_height - h) / 2.0), h, h};
                    break;
                }
                case SettingField::Kind::Int:
                case SettingField::Kind::Double:
                    if (f->style == SettingField::Style::Slider) {
                        // A slider with a numeric field and the unit
                        const double w = std::min(t.editor_width + 70.0, std::round(inner * 0.64));
                        r.editor = Rect{right - w, top, w, editorHeight};
                        const double fieldWidth = std::clamp(m_metrics->advance(t.mono_font(t.font_size), value_text(*f)) + 22.0, 64.0, 104.0);
                        r.field = Rect{right - fieldWidth, top, fieldWidth, editorHeight};
                        r.track = Rect{r.editor.x, top, r.field.x - 10.0 - r.editor.x, editorHeight};
                        break;
                    }
                    r.editor = Rect{right - editorWidth, top, editorWidth, editorHeight};
                    r.decrement = Rect{r.editor.x, top, editorHeight, editorHeight};
                    r.increment = Rect{r.editor.right() - editorHeight, top, editorHeight, editorHeight};
                    break;
                case SettingField::Kind::Choice:
                    if (f->style == SettingField::Style::Segmented && !f->choices.empty()) {
                        double cell = 0.0;
                        for (const SettingChoice& choice : f->choices) {
                            cell = std::max(cell, m_metrics->advance(t.font(t.font_size, true), choice.label) + 20.0);
                        }
                        const double needed = cell * static_cast<double>(f->choices.size()) + 4.0;
                        // Segments too narrow for their labels become a select box
                        if (needed <= std::round(inner * 0.64)) {
                            const double w = std::max(editorWidth, needed);
                            r.editor = Rect{right - w, top, w, editorHeight};
                            break;
                        }
                    }
                    if (f->style == SettingField::Style::Select || (f->style == SettingField::Style::Segmented && !f->choices.empty())) {
                        r.select = true;
                        r.editor = Rect{right - editorWidth, top, editorWidth, editorHeight};
                        break;
                    }
                    r.editor = Rect{right - editorWidth, top, editorWidth, editorHeight};
                    r.decrement = Rect{r.editor.x, top, editorHeight, editorHeight};
                    r.increment = Rect{r.editor.right() - editorHeight, top, editorHeight, editorHeight};
                    break;
                case SettingField::Kind::Text:
                case SettingField::Kind::Path:
                case SettingField::Kind::Directory:
                    r.editor = Rect{right - editorWidth, top, editorWidth, editorHeight};
                    if (f->kind != SettingField::Kind::Text) {
                        // A browse button at the end of the field opens the host's file dialog
                        r.browse = Rect{r.editor.right() - editorHeight, top, editorHeight, editorHeight};
                    }
                    break;
                case SettingField::Kind::Action: {
                    // As wide as its text, like a native button; a secondary one as wide as the row, like a list entry
                    const double w = f->secondary ? inner : std::clamp(m_metrics->advance(t.font(t.font_size, true), f->label) + 4.0 * t.spacing, 96.0, inner);
                    r.editor = Rect{right - w, top, w, editorHeight};
                    break;
                }
                case SettingField::Kind::Color:
                    r.editor = Rect{right - 36.0, y + std::round((t.row_height - 20.0) / 2.0), 36.0, 20.0};
                    break;
                case SettingField::Kind::Info: {
                    const double labelWidth = f->label.empty() ? 0.0 : m_metrics->advance(t.font(t.font_size), f->label) + 2.0 * t.spacing;
                    const double w = std::max(editorWidth, inner - labelWidth);
                    r.editor = Rect{right - w, top, w, editorHeight};
                    // A text without a label, e.g. what an application does, wraps instead of ending in "..."
                    if (f->label.empty() && f->tone == SettingField::Tone::Normal) {
                        Canvas scratch(1.0, 1.0);
                        const ChromePainter painter(scratch, t, *m_metrics);
                        if (std::vector<std::string> wrapped = painter.wrapped(m_form.get<std::string>(f->key), t.font(t.font_size), inner, 5); wrapped.size() > 1) {
                            r.lines = std::move(wrapped);
                        }
                    }
                    break;
                }
                case SettingField::Kind::Custom:
                    break;
            }
            y += t.row_height;
            if (!r.lines.empty()) {
                const double extra = std::round(static_cast<double>(r.lines.size() - 1) * t.font_size * 1.45);
                r.rect.height += extra;
                r.editor.height += extra;
                y += extra;
            }
            // A disabled field says why and what makes it available, under its label and editor
            if (!f->enabled && !f->reason.empty()) {
                Canvas scratch(1.0, 1.0);
                const ChromePainter painter(scratch, t, *m_metrics);
                r.reason = painter.wrapped(f->reason, t.font(t.small_font_size), inner, 3);
                const double extra = std::round(static_cast<double>(r.reason.size()) * t.small_font_size * 1.4) + inset / 2.0;
                r.rect.height += extra;
                y += extra;
            }
            m_rows.push_back(r);
        }
        if (linkX >= 0.0) {
            y = linkTop + t.row_height;
        }
        m_rows.back().last = true;
        m_rows[cardIndex].rect.height = y - m_rows[cardIndex].rect.y;
    }
    m_contentHeight = y + t.padding;
}

//=============================================================================================================

const FormView::Row* FormView::row(const std::string& key) const
{
    layout();
    for (const Row& r : m_rows) {
        if (r.type == Row::Type::Field && r.key == key) {
            return &r;
        }
    }
    return nullptr;
}

//=============================================================================================================

const FormView::Row* FormView::hit(double x, double y, Part* part) const
{
    layout();
    const Point p{x, y + m_scroll};
    for (const Row& r : m_rows) {
        if (r.type != Row::Type::Field || !r.rect.contains(p)) {
            continue;
        }
        const SettingField* f = m_form.field(r.key);
        if (!f) {
            return nullptr;
        }
        *part = Part::Editor;
        if (!r.track.empty() && r.track.adjusted(-4.0, -4.0, 4.0, 4.0).contains(p)) {
            *part = Part::Track;
            return &r;
        }
        if (!r.field.empty() && r.field.contains(p)) {
            *part = Part::Field;
            return &r;
        }
        if (!r.browse.empty() && r.browse.contains(p)) {
            *part = Part::Browse;
            return &r;
        }
        if (!r.decrement.empty() && r.decrement.contains(p)) {
            *part = Part::Decrement;
            return &r;
        }
        if (!r.increment.empty() && r.increment.contains(p)) {
            *part = Part::Increment;
            return &r;
        }
        // A switch also toggles from its label
        if (f->kind == SettingField::Kind::Bool || (!r.editor.empty() && r.editor.contains(p))) {
            return &r;
        }
        return nullptr;
    }
    return nullptr;
}

//=============================================================================================================

void FormView::resize(const RenderSurfaceSize& size)
{
    set_view_size(size.width, size.height);
}

//=============================================================================================================

bool FormView::handle_pointer(const PointerEvent& event)
{
    // An open select list takes the pointer
    if (m_select.is_open()) {
        const std::string chosen = m_select.handle_pointer(event);
        if (!chosen.empty()) {
            m_form.set_value(m_selectKey, chosen);
        }
        if (!m_select.is_open()) {
            m_selectKey.clear();
        }
        update();
        return true;
    }
    // A slider follows the pointer while it is held
    if (!m_sliderKey.empty()) {
        if (const Row* r = row(m_sliderKey)) {
            const Row target = *r;
            set_from_track(target, event.x);
        }
        if (event.type == PointerEvent::Type::Release) {
            m_sliderKey.clear();
        }
        return true;
    }
    if (event.button != MouseButton::Left) {
        return false;
    }
    if (event.type == PointerEvent::Type::Press || event.type == PointerEvent::Type::DoubleClick) {
        Part part = Part::Editor;
        const Row* r = hit(event.x, event.y, &part);
        const SettingField* f = r ? m_form.field(r->key) : nullptr;
        if (!f || !m_form.is_enabled(f->key)) {
            commit();
            m_pressedKey.clear();
            m_listFocus.clear();
            return f != nullptr;
        }
        if (ItemList* items = f->kind == SettingField::Kind::Custom ? list_of(f->key) : nullptr) {
            commit();
            m_pressedKey.clear();
            m_listFocus = f->key;
            int clicked = -1;
            for (int i = 0; i < items->count(); ++i) {
                if (const std::optional<Rect> item = item_rect(f->key, i); item && item->contains({event.x, event.y})) {
                    clicked = i;
                }
            }
            if (clicked >= 0) {
                items->click(clicked, has_flag(event.modifiers, Modifier::Ctrl) || has_flag(event.modifiers, Modifier::Meta));
            }
            return true;
        }
        if (ItemTree* tree = f->kind == SettingField::Kind::Custom ? tree_of(f->key) : nullptr) {
            commit();
            m_pressedKey.clear();
            m_listFocus = f->key;
            click_tree(f->key, *tree, event);
            return true;
        }
        m_listFocus.clear();
        m_keyFocus.clear();
        if (part == Part::Browse) {
            commit();
            m_pressedKey = r->key;
            m_pressedPart = part;
            return true;
        }
        if (is_text_kind(f->kind) || part == Part::Field) {
            focus(f->key);
            m_pressedKey.clear();
            return true;
        }
        if (part == Part::Track) {
            commit();
            m_pressedKey.clear();
            m_sliderKey = f->key;
            const Row target = *r;
            set_from_track(target, event.x);
            return true;
        }
        commit();
        m_pressedKey = r->key;
        m_pressedPart = part;
        // Steppers repeat on fast clicks
        if (event.type == PointerEvent::Type::DoubleClick && part != Part::Editor) {
            const Row target = *r;
            click(target, part);
            m_pressedKey.clear();
        }
        return true;
    }
    if (event.type == PointerEvent::Type::Release && !m_pressedKey.empty()) {
        Part part = Part::Editor;
        const Row* r = hit(event.x, event.y, &part);
        const std::string pressed = std::exchange(m_pressedKey, std::string());
        if (r && r->key == pressed && part == m_pressedPart && m_form.is_enabled(pressed)) {
            const Row target = *r;
            click(target, part, event.x);
        }
        return true;
    }
    return false;
}

//=============================================================================================================

void FormView::click(const Row& r, Part part, double x)
{
    const SettingField* f = m_form.field(r.key);
    if (!f) {
        return;
    }
    if (f->kind == SettingField::Kind::Choice && !r.select && f->style == SettingField::Style::Segmented && !f->choices.empty()) {
        const double cell = (r.editor.width - 4.0) / static_cast<double>(f->choices.size());
        const auto index = static_cast<std::size_t>(std::clamp(static_cast<int>((x - r.editor.x - 2.0) / cell), 0, static_cast<int>(f->choices.size()) - 1));
        m_form.set_value(f->key, f->choices[index].value);
        return;
    }
    if (f->kind == SettingField::Kind::Choice && r.select) {
        open_select_list(r);
        return;
    }
    if (part == Part::Browse) {
        browse(*f);
        return;
    }
    const int direction = part == Part::Decrement ? -1 : 1;
    switch (f->kind) {
        case SettingField::Kind::Bool:
            m_form.set_value(f->key, !m_form.get<bool>(f->key));
            break;
        case SettingField::Kind::Int:
        case SettingField::Kind::Double:
            if (part != Part::Editor) {
                step(*f, direction);
            }
            break;
        case SettingField::Kind::Choice:
            step(*f, direction);
            break;
        case SettingField::Kind::Action:
            m_form.trigger(f->key);
            break;
        default:
            break;
    }
}

//=============================================================================================================

void FormView::set_from_track(const Row& r, double x)
{
    const SettingField* f = m_form.field(r.key);
    if (!f || r.track.empty() || f->maximum <= f->minimum) {
        return;
    }
    // The thumb's centre travels between the ends of the track, inset by its radius
    const double inset = 7.0;
    const double fraction = std::clamp((x - r.track.x - inset) / std::max(1.0, r.track.width - 2.0 * inset), 0.0, 1.0);
    double value = f->minimum + fraction * (f->maximum - f->minimum);
    if (f->step > 0.0) {
        value = f->minimum + std::round((value - f->minimum) / f->step) * f->step;
    }
    if (f->kind == SettingField::Kind::Int) {
        m_form.set_value(f->key, static_cast<int>(std::lround(value)));
    } else {
        const double scale = std::pow(10.0, std::clamp(f->decimals, 0, 12));
        m_form.set_value(f->key, std::round(value * scale) / scale);
    }
}

//=============================================================================================================

const std::string& FormView::open_select() const
{
    return m_selectKey;
}

//=============================================================================================================

const PopupMenu& FormView::select_list() const
{
    return m_select;
}

//=============================================================================================================

Rect FormView::select_bounds() const
{
    // The part of the view that is seen, e.g. of a form taller than the inspector that shows it
    Rect bounds{0.0, 0.0, m_width, m_height};
    const double top = std::max(bounds.y, m_visible.y);
    const double bottom = std::min(bounds.bottom(), m_visible.bottom());
    if (!m_visible.empty() && bottom > top) {
        bounds = Rect{bounds.x, top, bounds.width, bottom - top};
    }
    return bounds;
}

//=============================================================================================================

void FormView::set_visible_rect(const Rect& visible)
{
    m_visible = visible;
}

//=============================================================================================================

bool FormView::show_select_list(const std::string& key)
{
    layout();
    const auto row = std::ranges::find_if(m_rows, [&key](const Row& r) { return r.type == Row::Type::Field && r.key == key && r.select; });
    if (row == m_rows.end() || !m_form.is_enabled(key)) {
        return false;
    }
    const Row target = *row;
    open_select_list(target);
    return m_selectKey == key;
}

//=============================================================================================================

void FormView::open_select_list(const Row& r)
{
    const SettingField* f = m_form.field(r.key);
    if (!f) {
        return;
    }
    std::vector<MenuItemDescription> items;
    items.reserve(f->choices.size());
    const std::string current = m_form.get<std::string>(f->key);
    for (const SettingChoice& choice : f->choices) {
        MenuItemDescription item;
        item.id = choice.value;
        item.label = choice.label;
        item.checkable = true;
        item.checked = choice.value == current;
        if (const auto swatch = f->swatches.find(choice.value); swatch != f->swatches.end()) {
            item.swatch = swatch->second;
        }
        items.push_back(std::move(item));
    }
    const Rect anchor{r.editor.x, r.editor.y - m_scroll, r.editor.width, r.editor.height};
    m_selectBounds = select_bounds();
    m_select.open(items, anchor, m_selectBounds, m_theme, *m_metrics, r.editor.width);
    m_selectKey = f->key;
    update();
}

//=============================================================================================================

void FormView::move_key_focus(bool backward)
{
    layout();
    std::vector<std::string> order;
    for (const Row& r : m_rows) {
        if (r.type != Row::Type::Field) {
            continue;
        }
        const SettingField* f = m_form.field(r.key);
        if (f && m_form.is_enabled(f->key) && f->kind != SettingField::Kind::Info && !(f->kind == SettingField::Kind::Custom && !is_list(f->key))) {
            order.push_back(r.key);
        }
    }
    if (order.empty()) {
        m_keyFocus.clear();
        return;
    }
    const auto it = std::ranges::find(order, m_keyFocus);
    const auto n = static_cast<int>(order.size());
    int index = backward ? n - 1 : 0;
    if (it != order.end()) {
        const auto at = static_cast<int>(it - order.begin());
        index = ((backward ? at - 1 : at + 1) % n + n) % n;
    }
    m_keyFocus = order[static_cast<std::size_t>(index)];
    if (is_list(m_keyFocus)) {
        m_listFocus = m_keyFocus;
    } else {
        m_listFocus.clear();
    }
    // Keep the focused row in view
    if (const Row* r = row(m_keyFocus)) {
        if (r->rect.y < m_scroll) {
            set_scroll_offset(r->rect.y - m_theme.spacing);
        } else if (r->rect.bottom() > m_scroll + m_height) {
            set_scroll_offset(r->rect.bottom() - m_height + m_theme.spacing);
        }
    }
    update();
}

//=============================================================================================================

bool FormView::activate_key_focus(const KeyEvent& event)
{
    const Row* found = row(m_keyFocus);
    const SettingField* f = found ? m_form.field(m_keyFocus) : nullptr;
    if (!f || !m_form.is_enabled(f->key)) {
        return false;
    }
    const Row r = *found;
    const bool activate = event.key == Key::Return || event.is_character(U' ');
    const int direction = (event.key == Key::Left || event.key == Key::Down) ? -1 : (event.key == Key::Right || event.key == Key::Up) ? 1
                                                                                                                                      : 0;
    switch (f->kind) {
        case SettingField::Kind::Bool:
        case SettingField::Kind::Action:
            if (activate) {
                click(r, Part::Editor);
                return true;
            }
            return false;
        case SettingField::Kind::Int:
        case SettingField::Kind::Double:
            if (direction != 0) {
                step(*f, direction);
                return true;
            }
            if (activate) {
                focus(f->key);
                return true;
            }
            return false;
        case SettingField::Kind::Choice:
            if (direction != 0) {
                step(*f, direction);
                return true;
            }
            if (activate && r.select) {
                open_select_list(r);
                return true;
            }
            return false;
        case SettingField::Kind::Text:
        case SettingField::Kind::Path:
        case SettingField::Kind::Directory:
            if (activate) {
                focus(f->key);
                return true;
            }
            return false;
        default:
            return false;
    }
}

//=============================================================================================================

void FormView::step(const SettingField& field, int steps)
{
    if (field.kind == SettingField::Kind::Int) {
        const int stride = std::max(1, static_cast<int>(std::lround(field.step)));
        m_form.set_value(field.key, m_form.get<int>(field.key) + steps * stride);
    } else if (field.kind == SettingField::Kind::Double) {
        const double scale = std::pow(10.0, std::clamp(field.decimals, 0, 12));
        const double value = m_form.get<double>(field.key) + steps * field.step;
        m_form.set_value(field.key, std::round(value * scale) / scale);
    } else if (field.kind == SettingField::Kind::Choice && !field.choices.empty()) {
        const std::string current = m_form.get<std::string>(field.key);
        const auto count = static_cast<int>(field.choices.size());
        if (count <= 0) {
            return;
        }
        int index = 0;
        for (int i = 0; i < count; ++i) {
            if (field.choices[static_cast<std::size_t>(i)].value == current) {
                index = i;
            }
        }
        index = ((index + steps) % count + count) % count;
        m_form.set_value(field.key, field.choices[static_cast<std::size_t>(index)].value);
    }
}

//=============================================================================================================

bool FormView::handle_wheel(const WheelEvent& event)
{
    if (m_select.is_open()) {
        // An open list takes the wheel over it; elsewhere the wheel does not move the select box from under it
        if (m_select.handle_wheel(event)) {
            update();
        }
        return true;
    }
    Part part = Part::Editor;
    const Row* r = hit(event.x, event.y, &part);
    const SettingField* f = r ? m_form.field(r->key) : nullptr;
    if (f && f->kind == SettingField::Kind::Custom && is_list(f->key)) {
        const double before = m_listScroll[f->key];
        scroll_list(f->key, before - event.angle_delta_y / kWheelNotch * 3.0 * list_row_height());
        if (m_listScroll[f->key] != before) {
            update();
            return true;
        }
        // At either end the wheel scrolls the form
    } else if (f && is_number_kind(f->kind) && m_form.is_enabled(f->key)) {
        const auto steps = static_cast<int>(event.angle_delta_y / kWheelNotch);
        const int direction = event.angle_delta_y > 0.0 ? 1 : event.angle_delta_y < 0.0 ? -1
                                                                                        : 0;
        step(*f, steps != 0 ? steps : direction);
        return direction != 0;
    }
    const double before = m_scroll;
    set_scroll_offset(m_scroll - event.angle_delta_y / kWheelNotch * kScrollPerNotch);
    return m_scroll != before;
}

//=============================================================================================================

bool FormView::handle_key(const KeyEvent& event)
{
    if (m_select.is_open()) {
        const std::string chosen = m_select.handle_key(event);
        if (!chosen.empty()) {
            m_form.set_value(m_selectKey, chosen);
        }
        if (!m_select.is_open()) {
            m_selectKey.clear();
        }
        update();
        return true;
    }
    if (m_focus.empty() && event.key == Key::Tab && !has_flag(event.modifiers, Modifier::Ctrl)) {
        move_key_focus(has_flag(event.modifiers, Modifier::Shift));
        return true;
    }
    if (m_focus.empty() && !m_keyFocus.empty() && !is_list(m_keyFocus)) {
        if (event.key == Key::Escape) {
            m_keyFocus.clear();
            update();
            return true;
        }
        if (activate_key_focus(event)) {
            update();
            return true;
        }
    }
    if (ItemTree* tree = m_focus.empty() ? tree_of(m_listFocus) : nullptr) {
        bool handled = true;
        switch (event.key) {
            case Key::Delete:
            case Key::Backspace:
                return tree->request_remove();
            case Key::Up:
            case Key::Down:
                tree->move_current(event.key == Key::Up ? -1 : 1);
                break;
            case Key::Left:
                tree->collapse_or_ascend();
                break;
            case Key::Right:
                tree->expand_or_descend();
                break;
            default:
                handled = false;
                break;
        }
        if (handled) {
            const std::vector<int> visible = tree->visible_nodes();
            if (const auto it = std::ranges::find(visible, tree->current()); it != visible.end()) {
                reveal_list_row(m_listFocus, static_cast<int>(it - visible.begin()));
            }
            update();
            return true;
        }
    }
    if (ItemList* items = m_focus.empty() ? list_of(m_listFocus) : nullptr) {
        switch (event.key) {
            case Key::Delete:
            case Key::Backspace:
                return items->remove_selected();
            case Key::Up:
            case Key::Down: {
                const int step = event.key == Key::Up ? -1 : 1;
                const int next = std::clamp(items->current() < 0 ? 0 : items->current() + step, 0, items->count() - 1);
                items->click(next);
                reveal_list_row(m_listFocus, next);
                update();
                return true;
            }
            default:
                break;
        }
    }
    if (!m_focus.empty()) {
        const bool command = has_flag(event.modifiers, Modifier::Ctrl) || has_flag(event.modifiers, Modifier::Meta);
        switch (event.key) {
            case Key::Character:
                if (command && event.is_character(U'V') && surface() != nullptr) {
                    // Paste the first line of the clipboard
                    std::string text = surface()->clipboard_text();
                    text = text.substr(0, text.find_first_of("\r\n"));
                    type_text(text);
                } else if (command && (event.is_character(U'C') || event.is_character(U'X')) && surface() != nullptr) {
                    surface()->set_clipboard_text(m_editText);
                    if (event.is_character(U'X')) {
                        m_editText.clear();
                        type_text({});
                    }
                } else if (!command && event.character >= 0x20) {
                    type_text(utf8(event.character));
                }
                break;
            case Key::Backspace: {
                pop_code_point(m_editText);
                type_text({});
                break;
            }
            case Key::Return:
                commit();
                break;
            case Key::Tab:
                m_keyFocus = m_focus;
                commit();
                move_key_focus(has_flag(event.modifiers, Modifier::Shift));
                break;
            case Key::Escape:
                cancel();
                break;
            default:
                break;
        }
        return true;
    }
    const double before = m_scroll;
    switch (event.key) {
        case Key::Up:
            set_scroll_offset(m_scroll - kScrollPerNotch);
            break;
        case Key::Down:
            set_scroll_offset(m_scroll + kScrollPerNotch);
            break;
        case Key::PageUp:
            set_scroll_offset(m_scroll - std::max(m_height - kScrollPerNotch, kScrollPerNotch));
            break;
        case Key::PageDown:
            set_scroll_offset(m_scroll + std::max(m_height - kScrollPerNotch, kScrollPerNotch));
            break;
        case Key::Home:
            set_scroll_offset(0.0);
            break;
        case Key::End:
            set_scroll_offset(content_height());
            break;
        default:
            break;
    }
    return m_scroll != before;
}

//=============================================================================================================

void FormView::focus(const std::string& key)
{
    if (m_focus == key) {
        return;
    }
    commit();
    m_focus = key;
    m_keyFocus = key;
    const SettingField* f = m_form.field(key);
    if (f && is_number_kind(f->kind)) {
        // The number without prefix and unit
        std::string text = value_text(*f);
        text = text.substr(f->prefix.size(), text.size() - f->prefix.size() - f->unit.size());
        m_editText = text;
    } else {
        m_editText = m_form.get<std::string>(key);
    }
    m_editOriginal = m_editText;
    m_composition.clear();
    update_text_input();
    update();
}

//=============================================================================================================

void FormView::commit()
{
    if (m_focus.empty()) {
        return;
    }
    const std::string key = std::exchange(m_focus, std::string());
    const SettingField* f = m_form.field(key);
    if (f && is_number_kind(f->kind)) {
        char* end = nullptr;
        const double number = std::strtod(m_editText.c_str(), &end);
        if (end != m_editText.c_str()) {
            const double clamped = std::clamp(number, f->minimum, f->maximum);
            if (f->kind == SettingField::Kind::Int) {
                m_form.set_value(key, static_cast<int>(std::lround(clamped)));
            } else {
                m_form.set_value(key, clamped);
            }
        }
        update_text_input();
        update();
        return;
    }
    m_form.set_value(key, m_editText);
    update_text_input();
    update();
}

//=============================================================================================================

void FormView::cancel()
{
    if (m_focus.empty()) {
        return;
    }
    const std::string key = std::exchange(m_focus, std::string());
    const SettingField* f = m_form.field(key);
    if (f && is_number_kind(f->kind)) {
        update_text_input();
        update();
        return;
    }
    // Fields that commit immediately already hold the typed text
    m_form.set_value(key, m_editOriginal);
    update_text_input();
    update();
}

//=============================================================================================================

void FormView::type_text(const std::string& text)
{
    m_editText += text;
    if (!text.empty()) {
        m_composition.clear();
    }
    const SettingField* f = m_form.field(m_focus);
    if (f && f->commit == SettingField::Commit::Immediately && !is_number_kind(f->kind)) {
        m_form.set_value(m_focus, m_editText);
    }
    update_text_input();
    update();
}

//=============================================================================================================

bool FormView::handle_text_editing(const TextEditingEvent& event)
{
    if (m_focus.empty()) {
        return false;
    }
    // The composition of an input method is shown after the text until it is committed as characters
    m_composition = event.text;
    update();
    return true;
}

//=============================================================================================================

Rect FormView::caret_rect() const
{
    const Row* r = row(m_focus);
    if (r == nullptr) {
        return {};
    }
    const Font font = m_theme.font(m_theme.font_size);
    const double x = std::min(r->editor.right() - 10.0, r->editor.x + 10.0 + m_metrics->advance(font, m_editText));
    return Rect{x, r->editor.y - m_scroll, 1.0, r->editor.height};
}

//=============================================================================================================

void FormView::update_text_input()
{
    RenderSurface* host = surface();
    if (host == nullptr) {
        return;
    }
    // Input methods (and their candidate window at the caret) while a text field is edited
    const SettingField* f = m_focus.empty() ? nullptr : m_form.field(m_focus);
    host->set_text_input(f != nullptr && is_text_kind(f->kind), f != nullptr ? caret_rect() : Rect{});
}

//=============================================================================================================

void FormView::browse(const SettingField& field)
{
    RenderSurface* host = surface();
    if (host == nullptr) {
        return;
    }
    FileDialogRequest request;
    request.kind = field.kind == SettingField::Kind::Directory ? FileDialogRequest::Kind::Folder : (field.save_path ? FileDialogRequest::Kind::Save : FileDialogRequest::Kind::Open);
    request.title = field.label;
    request.location = m_form.get<std::string>(field.key);
    // The filter "FIFF files (*.fif *.fiff);;All files (*)" becomes the filters FIFF files (fif;fiff) and All files (*)
    std::string_view filters(field.file_filter);
    while (!filters.empty()) {
        const std::size_t end = filters.find(";;");
        const std::string_view item = filters.substr(0, end);
        filters = end == std::string_view::npos ? std::string_view() : filters.substr(end + 2);
        const std::size_t open = item.find('(');
        const std::size_t close = item.find(')', open == std::string_view::npos ? 0 : open);
        if (open == std::string_view::npos || close == std::string_view::npos) {
            continue;
        }
        FileDialogFilter filter;
        filter.name = std::string(mne::trimmed(item.substr(0, open)));
        std::string_view patterns = item.substr(open + 1, close - open - 1);
        while (!patterns.empty()) {
            const std::size_t space = patterns.find(' ');
            std::string_view pattern = patterns.substr(0, space);
            patterns = space == std::string_view::npos ? std::string_view() : patterns.substr(space + 1);
            if (pattern.starts_with("*.")) {
                pattern.remove_prefix(2);
            }
            if (!pattern.empty()) {
                filter.pattern += (filter.pattern.empty() ? "" : ";") + std::string(pattern);
            }
        }
        request.filters.push_back(std::move(filter));
    }
    const std::string key = field.key;
    host->show_file_dialog(request, [this, key, alive = std::weak_ptr<bool>(m_alive)](const std::vector<std::string>& paths) {
        if (alive.expired() || paths.empty()) {
            return;
        }
        m_form.set_value(key, paths.front());
        update();
    });
}

//=============================================================================================================

std::string FormView::value_text(const SettingField& field) const
{
    switch (field.kind) {
        case SettingField::Kind::Int:
            return field.prefix + std::to_string(m_form.get<int>(field.key)) + field.unit;
        case SettingField::Kind::Double: {
            std::array<char, 64> buffer{};
            std::snprintf(buffer.data(), buffer.size(), "%.*f", std::clamp(field.decimals, 0, 12), m_form.get<double>(field.key));
            return field.prefix + buffer.data() + field.unit;
        }
        case SettingField::Kind::Choice: {
            std::string current = m_form.get<std::string>(field.key);
            for (const SettingChoice& choice : field.choices) {
                if (choice.value == current) {
                    return choice.label;
                }
            }
            return current;
        }
        default:
            return m_form.get<std::string>(field.key);
    }
}

//=============================================================================================================

std::string FormView::elided(const std::string& text, const Font& font, double width) const
{
    if (m_metrics->advance(font, text) <= width) {
        return text;
    }
    std::string result = text;
    while (!result.empty() && m_metrics->advance(font, result + "...") > width) {
        pop_code_point(result);
    }
    return result + "...";
}

//=============================================================================================================

DisplayList FormView::draw() const
{
    layout();
    Canvas canvas(m_width, m_height, m_theme.background);
    canvas.set_antialiasing(true);
    canvas.translate(0.0, -m_scroll);
    for (const Row& r : m_rows) {
        if (r.rect.bottom() < m_scroll || r.rect.top() > m_scroll + m_height) {
            continue;
        }
        draw_row(canvas, r);
    }
    if (m_select.is_open()) {
        canvas.translate(0.0, m_scroll);
        m_select.paint(canvas, m_theme, *m_metrics);
    }
    return canvas.take();
}

//=============================================================================================================

void FormView::draw_row(Canvas& canvas, const Row& r) const
{
    const Theme& t = m_theme;
    switch (r.type) {
        case Row::Type::Title:
            canvas.set_font(t.font(t.title_font_size, true));
            canvas.set_pen(t.text);
            canvas.draw_text(r.rect, Align::Left | Align::VCenter, elided(r.key, canvas.font(), r.rect.width));
            return;
        case Row::Type::Group:
            canvas.set_font(t.font(t.small_font_size, true));
            canvas.set_pen(t.muted_text);
            canvas.draw_text(r.rect, Align::Left | Align::VCenter, elided(r.key, canvas.font(), r.rect.width));
            return;
        case Row::Type::Card:
            canvas.set_pen(Pen{t.border, 1.0});
            canvas.set_brush(Brush::solid(t.surface));
            canvas.draw_rounded_rect(r.rect.adjusted(0.5, 0.5, -0.5, -0.5), t.corner_radius, t.corner_radius);
            return;
        case Row::Type::Field:
            break;
    }

    const SettingField* f = m_form.field(r.key);
    if (!f) {
        return;
    }
    const double inset = kRowInset;
    if (!r.last && !f->link) {
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({r.rect.x + inset, r.rect.bottom() - 0.5}, {r.rect.right() - inset, r.rect.bottom() - 0.5});
    }

    canvas.save();
    if (!m_form.is_enabled(f->key)) {
        canvas.set_opacity(kDisabledOpacity);
    }
    if (f->kind == SettingField::Kind::Custom && is_list(f->key)) {
        canvas.set_font(t.font(t.font_size));
        canvas.set_pen(t.text);
        const double left = r.rect.x + inset;
        canvas.draw_text(Rect{left, r.rect.y, r.rect.width - 2.0 * inset, r.editor.y - r.rect.y}, Align::Left | Align::VCenter,
                         elided(f->label, canvas.font(), r.rect.width - 2.0 * inset));
        if (const ItemList* items = list_of(f->key)) {
            draw_list(canvas, r, *items);
        } else {
            draw_tree(canvas, r, *tree_of(f->key));
        }
        canvas.restore();
        return;
    }
    if (f->kind != SettingField::Kind::Action) {
        const double left = r.rect.x + inset;
        const double right = r.editor.empty() ? r.rect.right() - inset : r.editor.x - t.spacing;
        canvas.set_font(t.font(t.font_size));
        canvas.set_pen(t.text);
        // The label beside the editor, above a reason
        canvas.draw_text(Rect{left, r.rect.y, right - left, r.reason.empty() ? r.rect.height : t.row_height}, Align::Left | Align::VCenter,
                         elided(f->label, canvas.font(), right - left));
    }
    draw_editor(canvas, r, *f);
    canvas.restore();
    if (!r.reason.empty()) {
        const double lineHeight = std::round(t.small_font_size * 1.4);
        canvas.set_font(t.font(t.small_font_size));
        canvas.set_pen(t.muted_text);
        double top = r.rect.y + t.row_height - inset / 2.0;
        for (const std::string& line : r.reason) {
            canvas.draw_text(Rect{r.rect.x + inset, top, r.rect.width - 2.0 * inset, lineHeight}, Align::Left | Align::VCenter, line);
            top += lineHeight;
        }
    }
}

//=============================================================================================================

void FormView::draw_editor(Canvas& canvas, const Row& r, const SettingField& f) const
{
    const Theme& t = m_theme;
    const Rect& e = r.editor;
    const Font font = t.font(t.font_size);
    canvas.set_font(font);

    const ChromePainter painter(canvas, t, *m_metrics);
    ControlState state;
    state.focused = m_keyFocus == f.key && m_focus != f.key;
    state.enabled = true;
    if (f.kind == SettingField::Kind::Bool && f.style == SettingField::Style::Switch) {
        painter.switch_control(e, m_form.get<bool>(f.key), state);
        return;
    }
    if (is_number_kind(f.kind) && f.style == SettingField::Style::Slider && !r.track.empty()) {
        const double value = m_form.get<double>(f.key);
        const double fraction = f.maximum > f.minimum ? (value - f.minimum) / (f.maximum - f.minimum) : 0.0;
        ControlState sliderState;
        sliderState.pressed = m_sliderKey == f.key;
        sliderState.focused = state.focused;
        painter.slider(r.track, fraction, sliderState);
        const bool editing = m_focus == f.key;
        canvas.set_pen(Pen{editing ? t.accent_foreground : t.field_border, 1.0});
        canvas.set_brush(Brush::solid(t.field));
        canvas.draw_rounded_rect(r.field.adjusted(0.5, 0.5, -0.5, -0.5), t.radius_medium, t.radius_medium);
        if (editing) {
            painter.focus_ring(r.field, t.radius_medium);
        }
        const Font mono = t.mono_font(t.font_size - 0.5);
        const std::string unit = f.unit.size() > 1 && f.unit.front() == ' ' ? f.unit.substr(1) : f.unit;
        const Font unitFont = t.font(t.caption_font_size + 0.5);
        const double unitWidth = unit.empty() ? 0.0 : m_metrics->advance(unitFont, unit) + 4.0;
        std::string number = editing ? m_editText : value_text(f);
        if (!editing) {
            number = number.substr(f.prefix.size(), number.size() - f.prefix.size() - f.unit.size());
            number = f.prefix + number;
        }
        const Rect numberBox{r.field.x + 8.0, r.field.y, r.field.width - 16.0 - unitWidth, r.field.height};
        painter.text(numberBox, number, mono, t.text, Align::Right | Align::VCenter);
        if (editing) {
            const double caret = std::round(numberBox.right()) + 1.5;
            canvas.set_pen(line_pen(t.accent_foreground, 1.5));
            canvas.draw_line({caret, r.field.y + 7.0}, {caret, r.field.bottom() - 7.0});
        }
        if (!unit.empty()) {
            painter.text(Rect{r.field.right() - 8.0 - unitWidth + 4.0, r.field.y, unitWidth, r.field.height}, unit, unitFont, t.muted_text);
        }
        return;
    }
    if (f.kind == SettingField::Kind::Choice && !r.select && f.style == SettingField::Style::Segmented && !f.choices.empty()) {
        std::vector<std::string> labels;
        labels.reserve(f.choices.size());
        int selected = -1;
        const std::string current = m_form.get<std::string>(f.key);
        for (std::size_t i = 0; i < f.choices.size(); ++i) {
            labels.push_back(f.choices[i].label);
            if (f.choices[i].value == current) {
                selected = static_cast<int>(i);
            }
        }
        painter.segmented(e, labels, selected, -1, state);
        return;
    }
    if (f.kind == SettingField::Kind::Choice && r.select) {
        ControlState selectState = state;
        selectState.active = m_selectKey == f.key;
        const auto swatch = f.swatches.find(m_form.get<std::string>(f.key));
        painter.select_box(e, value_text(f), selectState, swatch != f.swatches.end() ? std::span<const Color>(swatch->second) : std::span<const Color>());
        return;
    }
    if (state.focused && !is_text_kind(f.kind) && f.kind != SettingField::Kind::Info && f.kind != SettingField::Kind::Custom) {
        painter.focus_ring(e, kControlRadius);
    }

    switch (f.kind) {
        case SettingField::Kind::Bool: {
            // A check box, as clinical applications use: square, quiet when off, a white tick on the accent when on
            const bool on = m_form.get<bool>(f.key);
            if (on) {
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(t.accent));
                canvas.draw_rounded_rect(e, kControlRadius, kControlRadius);
                canvas.set_pen(line_pen(t.accent_text, 2.0));
                const std::array<Point, 3> tick = {Point{e.x + 0.25 * e.width, e.y + 0.52 * e.height}, Point{e.x + 0.43 * e.width, e.y + 0.70 * e.height},
                                                   Point{e.x + 0.76 * e.width, e.y + 0.32 * e.height}};
                canvas.draw_polyline(tick);
            } else {
                canvas.set_pen(Pen{t.field_border, 1.5});
                canvas.set_brush(Brush::solid(t.field));
                canvas.draw_rounded_rect(e.adjusted(0.75, 0.75, -0.75, -0.75), kControlRadius, kControlRadius);
            }
            return;
        }
        case SettingField::Kind::Int:
        case SettingField::Kind::Double:
        case SettingField::Kind::Choice: {
            canvas.set_pen(Pen{t.field_border, 1.0});
            canvas.set_brush(Brush::solid(t.field));
            canvas.draw_rounded_rect(e.adjusted(0.5, 0.5, -0.5, -0.5), kControlRadius, kControlRadius);
            canvas.set_pen(Pen{t.separator, 1.0});
            canvas.draw_line({r.decrement.right() - 0.5, e.y + 1.0}, {r.decrement.right() - 0.5, e.bottom() - 1.0});
            canvas.draw_line({r.increment.x + 0.5, e.y + 1.0}, {r.increment.x + 0.5, e.bottom() - 1.0});

            const Point minus = r.decrement.center();
            const Point plus = r.increment.center();
            const double arm = 4.0;
            if (f.kind == SettingField::Kind::Choice) {
                canvas.set_pen(line_pen(t.muted_text, 1.5));
                const std::array<Point, 3> previous = {Point{minus.x + 2.0, minus.y - arm}, Point{minus.x - 2.0, minus.y}, Point{minus.x + 2.0, minus.y + arm}};
                const std::array<Point, 3> next = {Point{plus.x - 2.0, plus.y - arm}, Point{plus.x + 2.0, plus.y}, Point{plus.x - 2.0, plus.y + arm}};
                canvas.draw_polyline(previous);
                canvas.draw_polyline(next);
            } else {
                const double value = m_form.get<double>(f.key);
                canvas.set_pen(line_pen(value <= f.minimum ? t.field_border : t.muted_text, 1.5));
                canvas.draw_line({minus.x - arm, minus.y}, {minus.x + arm, minus.y});
                canvas.set_pen(line_pen(value >= f.maximum ? t.field_border : t.muted_text, 1.5));
                canvas.draw_line({plus.x - arm, plus.y}, {plus.x + arm, plus.y});
                canvas.draw_line({plus.x, plus.y - arm}, {plus.x, plus.y + arm});
            }
            const Rect middle{r.decrement.right(), e.y, r.increment.x - r.decrement.right(), e.height};
            canvas.set_pen(t.text);
            canvas.draw_text(middle, Align::Center, elided(value_text(f), font, middle.width - t.spacing));
            return;
        }
        case SettingField::Kind::Text:
        case SettingField::Kind::Path:
        case SettingField::Kind::Directory: {
            const bool focused = m_focus == f.key;
            if (focused) {
                // A soft focus ring around the accent outline
                Color ring = t.accent;
                ring.a = 48;
                canvas.set_pen(Pen{ring, 3.0});
                canvas.set_brush(Brush{});
                canvas.draw_rounded_rect(e.adjusted(-1.5, -1.5, 1.5, 1.5), kControlRadius + 1.5, kControlRadius + 1.5);
            }
            canvas.set_pen(Pen{focused ? t.accent : t.field_border, 1.0});
            canvas.set_brush(Brush::solid(t.field));
            canvas.draw_rounded_rect(e.adjusted(0.5, 0.5, -0.5, -0.5), kControlRadius, kControlRadius);
            if (!r.browse.empty()) {
                // The browse button: a folder behind a divider at the end of the field
                canvas.set_pen(Pen{t.field_border, 1.0});
                canvas.draw_line({r.browse.x + 0.5, e.y + 6.0}, {r.browse.x + 0.5, e.bottom() - 6.0});
                const double size = std::min(16.0, r.browse.height - 12.0);
                draw_icon(canvas, Icon::Folder, Rect{r.browse.center().x - size / 2.0, r.browse.center().y - size / 2.0, size, size},
                          m_form.is_enabled(f.key) ? t.muted_text : t.subtle_text);
            }
            const Rect box = e.adjusted(10.0, 0.0, r.browse.empty() ? -10.0 : -(r.browse.width + 8.0), 0.0);
            std::string text = focused ? m_editText + m_composition : value_text(f);
            if (focused) {
                // The end of the text stays in view while typing
                while (!text.empty() && m_metrics->advance(font, text) > box.width - 2.0) {
                    text.erase(0, 1);
                    while (!text.empty() && (static_cast<unsigned char>(text.front()) & 0xC0) == 0x80) {
                        text.erase(0, 1);
                    }
                }
                const double caret = std::round(box.x + m_metrics->advance(font, text)) + 1.5;
                if (!m_composition.empty()) {
                    // The composition of the input method, underlined until it is committed
                    const double width = std::min(m_metrics->advance(font, m_composition), caret - box.x);
                    canvas.set_pen(line_pen(t.accent, 1.0));
                    canvas.draw_line({caret - width, e.bottom() - 8.0}, {caret, e.bottom() - 8.0});
                }
                canvas.set_pen(line_pen(t.accent, 1.5));
                canvas.draw_line({caret, e.y + 7.0}, {caret, e.bottom() - 7.0});
            } else {
                text = elided(text, font, box.width);
            }
            canvas.set_pen(f.kind == SettingField::Kind::Text || focused ? t.text : t.muted_text);
            canvas.draw_text(box, Align::Left | Align::VCenter, text);
            return;
        }
        case SettingField::Kind::Action: {
            if (f.link) {
                // A web page: outlined, its label and the arrow out of the window in the accent
                canvas.set_pen(Pen{t.field_border, 1.0});
                canvas.set_brush(Brush::solid(t.field));
                canvas.draw_rounded_rect(e.adjusted(0.5, 0.5, -0.5, -0.5), kControlRadius, kControlRadius);
                canvas.set_font(font);
                canvas.set_pen(t.accent_foreground);
                canvas.draw_text(e, Align::Center, elided(f.label + " \xE2\x86\x97", font, e.width - t.spacing));
                return;
            }
            if (f.secondary) {
                canvas.set_pen(Pen{t.field_border, 1.0});
                canvas.set_brush(Brush::solid(t.field));
                canvas.draw_rounded_rect(e.adjusted(0.5, 0.5, -0.5, -0.5), kControlRadius, kControlRadius);
            } else {
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(t.accent));
                canvas.draw_rounded_rect(e, kControlRadius, kControlRadius);
            }
            const Font bold = t.font(t.font_size, !f.secondary);
            canvas.set_font(bold);
            canvas.set_pen(f.secondary ? t.text : t.accent_text);
            if (f.secondary) {
                const Rect text = e.adjusted(1.5 * t.spacing, 0.0, -1.5 * t.spacing, 0.0);
                canvas.draw_text(text, Align::Left | Align::VCenter, elided(f.label, bold, text.width));
                return;
            }
            canvas.draw_text(e, Align::Center, elided(f.label, bold, e.width - t.spacing));
            return;
        }
        case SettingField::Kind::Color: {
            const std::string text = m_form.get<std::string>(f.key);
            canvas.set_pen(Pen{t.field_border, 1.0});
            canvas.set_brush(Brush::solid(parse_setting_color(text).value_or(Color::transparent())));
            canvas.draw_rounded_rect(e.adjusted(0.5, 0.5, -0.5, -0.5), kControlRadius, kControlRadius);
            const Font mono = t.mono_font(t.small_font_size);
            canvas.set_font(mono);
            canvas.set_pen(t.muted_text);
            canvas.draw_text(Rect{e.x - 120.0, r.rect.y, 120.0 - t.spacing, r.rect.height}, Align::Right | Align::VCenter, upper(text));
            return;
        }
        case SettingField::Kind::Info: {
            const std::string text = m_form.get<std::string>(f.key);
            if (!r.lines.empty()) {
                const double lineHeight = std::round(t.font_size * 1.45);
                double top = r.rect.y + std::round((r.rect.height - lineHeight * static_cast<double>(r.lines.size())) / 2.0);
                canvas.set_pen(t.muted_text);
                for (const std::string& line : r.lines) {
                    canvas.draw_text(Rect{e.x, top, e.width, lineHeight}, Align::Left | Align::VCenter, line);
                    top += lineHeight;
                }
                return;
            }
            if (f.tone == SettingField::Tone::Normal) {
                canvas.set_pen(t.muted_text);
                canvas.draw_text(e, (f.label.empty() ? Align::Left : Align::Right) | Align::VCenter, elided(text, font, e.width));
                return;
            }
            // A status chip: tinted pill with a dot in the tone's colour
            const Color color = tone_color(t, f.tone);
            const Font chipFont = t.font(t.small_font_size, true);
            const double dot = 6.0;
            const double textWidth = std::min(m_metrics->advance(chipFont, text), e.width - 3.0 * t.spacing - dot);
            const double chipWidth = textWidth + 3.0 * t.spacing + dot;
            const double chipHeight = std::round(t.small_font_size * 1.9);
            const Rect chip{f.label.empty() ? e.x : e.right() - chipWidth, std::round(e.center().y - chipHeight / 2.0), chipWidth, chipHeight};
            Color tint = color;
            tint.a = 26;
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(tint));
            canvas.draw_rounded_rect(chip, chipHeight / 2.0, chipHeight / 2.0);
            canvas.set_brush(Brush::solid(color));
            canvas.draw_ellipse({chip.x + t.spacing + dot / 2.0, chip.center().y}, dot / 2.0, dot / 2.0);
            canvas.set_font(chipFont);
            canvas.set_pen(color);
            canvas.draw_text(Rect{chip.x + 1.5 * t.spacing + dot, chip.y, textWidth + 1.0, chip.height}, Align::Left | Align::VCenter,
                             elided(text, chipFont, textWidth + 1.0));
            return;
        }
        case SettingField::Kind::Custom:
            return;
    }
}

//=============================================================================================================

GPUFrame FormView::frame(const GPUFrameTarget& target)
{
    const double ratio = target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0;
    if (m_width <= 0.0 || m_height <= 0.0) {
        set_view_size(target.pixel_width / ratio, target.pixel_height / ratio);
    }
    // An open list fits the part of the view that is seen now, e.g. after the inspector scrolled or the window was
    // drawn first after the list opened
    if (m_select.is_open() && select_bounds() != m_selectBounds) {
        layout();
        if (const auto open = std::ranges::find_if(m_rows, [this](const Row& r) { return r.type == Row::Type::Field && r.key == m_selectKey && r.select; }); open != m_rows.end()) {
            const Row openRow = *open;
            open_select_list(openRow);
        }
    }

    GPUFrame frame;
    frame.pixel_width = target.pixel_width;
    frame.pixel_height = target.pixel_height;
    frame.device_pixel_ratio = ratio;
    GPUPass pass;
    pass.clear_color = m_theme.background;

    DisplayList list = draw();
    if (m_texture == 0) {
        GPUTexture texture;
        texture.content = std::move(list);
        texture.scale = ratio;
        texture.linear_filter = false;
        m_texture = m_resources.create_texture(std::move(texture));
    } else {
        m_resources.set_texture(m_texture, std::move(list), ratio);
    }
    GPUDraw quad;
    quad.pipeline = m_pipeline;
    quad.vertex_buffers = {m_quad};
    quad.count = 4;
    quad.textures = {{0, m_texture}};
    pass.draws.push_back(std::move(quad));
    frame.passes.push_back(std::move(pass));
    return frame;
}

//=============================================================================================================

const GPUResources& FormView::resources() const
{
    return m_resources;
}

//=============================================================================================================

SettingsForm* FormView::settings_form()
{
    return &m_form;
}

//=============================================================================================================

double FormView::preferred_height(double width)
{
    // Its rows and group titles laid out at that width
    if (std::abs(width - m_width) > 0.25) {
        m_width = std::max(0.0, width);
        m_dirty = true;
    }
    return std::ceil(content_height());
}

//=============================================================================================================

ItemList* FormView::list_of(const std::string& key) const
{
    return m_panel && !key.empty() ? m_panel->list(key) : nullptr;
}

//=============================================================================================================

ItemTree* FormView::tree_of(const std::string& key) const
{
    return m_panel && !key.empty() ? m_panel->tree(key) : nullptr;
}

//=============================================================================================================

bool FormView::is_list(const std::string& key) const
{
    return list_of(key) || tree_of(key);
}

//=============================================================================================================

int FormView::list_count(const std::string& key) const
{
    if (const ItemList* items = list_of(key)) {
        return items->count();
    }
    const ItemTree* tree = tree_of(key);
    return tree ? static_cast<int>(tree->visible_nodes().size()) : 0;
}

//=============================================================================================================

const FormView::Row* FormView::row_of_list(const std::string& key) const
{
    return is_list(key) ? row(key) : nullptr;
}

//=============================================================================================================

void FormView::reveal_list_row(const std::string& key, int index)
{
    // Keep the current item in the box
    if (const Row* r = row_of_list(key)) {
        const double top = index * list_row_height();
        const double scroll = m_listScroll[key];
        if (top < scroll) {
            scroll_list(key, top);
        } else if (top + list_row_height() > scroll + r->editor.height - 2.0) {
            scroll_list(key, top + list_row_height() - (r->editor.height - 2.0));
        }
    }
}

//=============================================================================================================

bool FormView::click_tree(const std::string& key, ItemTree& tree, const PointerEvent& event)
{
    const std::vector<int> visible = tree.visible_nodes();
    for (int index = 0; index < static_cast<int>(visible.size()); ++index) {
        const std::optional<Rect> item = item_rect(key, index);
        if (!item || !item->contains({event.x, event.y})) {
            continue;
        }
        const int node = visible[static_cast<std::size_t>(index)];
        if (const std::optional<Rect> marker = expander_rect(key, node); marker && marker->contains({event.x, event.y})) {
            return tree.toggle(node);
        }
        tree.select(node);
        if (event.type == PointerEvent::Type::DoubleClick) {
            tree.toggle(node);
        }
        return true;
    }
    return false;
}

//=============================================================================================================

double FormView::list_row_height() const
{
    return std::round(m_theme.font_size * 1.8);
}

//=============================================================================================================

void FormView::scroll_list(const std::string& key, double offset) const
{
    const Row* r = row_of_list(key);
    if (!r) {
        return;
    }
    const double overflow = std::max(0.0, list_count(key) * list_row_height() - (r->editor.height - 2.0));
    m_listScroll[key] = std::clamp(offset, 0.0, overflow);
}

//=============================================================================================================

std::optional<Rect> FormView::item_rect(const std::string& key, int index) const
{
    const Row* r = row_of_list(key);
    if (!r || index < 0 || index >= list_count(key)) {
        return std::nullopt;
    }
    const Rect box = r->editor.adjusted(1.0, 1.0, -1.0, -1.0);
    const double scroll = m_listScroll.contains(key) ? m_listScroll.at(key) : 0.0;
    const Rect item{box.x, box.y + index * list_row_height() - scroll, box.width, list_row_height()};
    if (item.bottom() <= box.y || item.y >= box.bottom()) {
        return std::nullopt;
    }
    return Rect{item.x, item.y - m_scroll, item.width, item.height};
}

//=============================================================================================================

std::optional<Rect> FormView::expander_rect(const std::string& key, int node) const
{
    const ItemTree* tree = tree_of(key);
    if (!tree || !tree->contains(node) || tree->node(node).children.empty()) {
        return std::nullopt;
    }
    const std::vector<int> visible = tree->visible_nodes();
    const auto it = std::ranges::find(visible, node);
    const std::optional<Rect> item = it == visible.end() ? std::nullopt : item_rect(key, static_cast<int>(it - visible.begin()));
    if (!item) {
        return std::nullopt;
    }
    return Rect{item->x + m_theme.spacing + tree->depth(node) * kTreeIndent, item->y, kTreeIndent, item->height};
}

//=============================================================================================================

void FormView::draw_list(Canvas& canvas, const Row& r, const ItemList& list) const
{
    const Theme& t = m_theme;
    const Rect& e = r.editor;
    canvas.set_pen(Pen{r.key == m_listFocus ? t.accent : t.field_border, 1.0});
    canvas.set_brush(Brush::solid(t.field));
    canvas.draw_rounded_rect(e.adjusted(0.5, 0.5, -0.5, -0.5), kControlRadius, kControlRadius);

    const Rect box = e.adjusted(1.0, 1.0, -1.0, -1.0);
    const double rowHeight = list_row_height();
    const double scroll = m_listScroll.contains(r.key) ? m_listScroll.at(r.key) : 0.0;
    const Font font = t.font(t.font_size);
    canvas.save();
    canvas.clip_rect(box);
    canvas.set_font(font);
    const int first = std::max(0, static_cast<int>(scroll / rowHeight));
    for (int index = first; index < list.count(); ++index) {
        const Rect item{box.x, box.y + index * rowHeight - scroll, box.width, rowHeight};
        if (item.y >= box.bottom()) {
            break;
        }
        const bool selected = list.is_selected(index);
        if (selected) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.accent));
            canvas.draw_rect(item);
        }
        canvas.set_pen(selected ? t.accent_text : t.text);
        const Rect text = item.adjusted(t.spacing, 0.0, -t.spacing, 0.0);
        canvas.draw_text(text, Align::Left | Align::VCenter, elided(list.items()[static_cast<std::size_t>(index)], font, text.width));
    }
    canvas.restore();
}

//=============================================================================================================

void FormView::draw_tree(Canvas& canvas, const Row& r, const ItemTree& tree) const
{
    const Theme& t = m_theme;
    const Rect& e = r.editor;
    canvas.set_pen(Pen{r.key == m_listFocus ? t.accent : t.field_border, 1.0});
    canvas.set_brush(Brush::solid(t.field));
    canvas.draw_rounded_rect(e.adjusted(0.5, 0.5, -0.5, -0.5), kControlRadius, kControlRadius);

    const Rect box = e.adjusted(1.0, 1.0, -1.0, -1.0);
    const double rowHeight = list_row_height();
    const double scroll = m_listScroll.contains(r.key) ? m_listScroll.at(r.key) : 0.0;
    const Font font = t.font(t.font_size);
    const std::vector<int> visible = tree.visible_nodes();
    canvas.save();
    canvas.clip_rect(box);
    canvas.set_font(font);
    const int first = std::max(0, static_cast<int>(scroll / rowHeight));
    for (int index = first; index < static_cast<int>(visible.size()); ++index) {
        const Rect item{box.x, box.y + index * rowHeight - scroll, box.width, rowHeight};
        if (item.y >= box.bottom()) {
            break;
        }
        const int node = visible[static_cast<std::size_t>(index)];
        const ItemTree::Node& current = tree.node(node);
        const bool selected = tree.is_selected(node);
        if (selected) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.accent));
            canvas.draw_rect(item);
        }
        const double marker = item.x + t.spacing + tree.depth(node) * kTreeIndent;
        if (!current.children.empty()) {
            // A chevron: right when collapsed, down when expanded
            const Point c{marker + kTreeIndent / 2.0, item.center().y};
            const double arm = 3.5;
            canvas.set_pen(line_pen(selected ? t.accent_text : t.muted_text, 1.5));
            if (current.expanded) {
                const std::array<Point, 3> down = {Point{c.x - arm, c.y - arm / 2.0}, Point{c.x, c.y + arm / 2.0}, Point{c.x + arm, c.y - arm / 2.0}};
                canvas.draw_polyline(down);
            } else {
                const std::array<Point, 3> right = {Point{c.x - arm / 2.0, c.y - arm}, Point{c.x + arm / 2.0, c.y}, Point{c.x - arm / 2.0, c.y + arm}};
                canvas.draw_polyline(right);
            }
        }
        canvas.set_pen(selected ? t.accent_text : t.text);
        const Rect text{marker + kTreeIndent, item.y, std::max(0.0, item.right() - t.spacing - marker - kTreeIndent), item.height};
        canvas.draw_text(text, Align::Left | Align::VCenter, elided(current.text, font, text.width));
    }
    canvas.restore();
}

//=============================================================================================================

void FormView::update() const
{
    if (surface()) {
        surface()->request_update();
    }
}
