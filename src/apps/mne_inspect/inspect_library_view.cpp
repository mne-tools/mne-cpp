//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inspect_library_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The library of MNE Inspect on the shared frame: grid, list, comparison, filter bar and inspector.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inspect_library_view.h"

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <numeric>
#include <set>
#include <variant>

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

/** The middle dot between parts of a line. */
constexpr std::string_view kDot = " \xC2\xB7 ";

/** The bar over the files. */
constexpr double kBar = 38.0;

/** A card of the grid: its width at least, the gap, the height of its text below the preview. */
constexpr double kCardWidth = 214.0;
constexpr double kGap = 12.0;
constexpr double kCardText = kInspectBrowser ? 56.0 : 74.0;

/** A row of the list. */
constexpr double kRow = 26.0;

/** The columns of the list after the file: title, width and the order they give way in a narrow window (0 never). */
struct Column
{
    const char* title;
    double width;
    int drop;
};
constexpr std::array<Column, 13> kColumns{{{"", 22.0, 0},
                                           {"Rating", 70.0, 0},
                                           {"Subject", 64.0, 6},
                                           {"Session", 64.0, 3},
                                           {"Task", 80.0, 5},
                                           {"Run", 40.0, 4},
                                           {"Kind", 112.0, 0},
                                           {"Duration", 80.0, 7},
                                           {"Channels", 80.0, 9},
                                           {"Bads", 48.0, 0},
                                           {"Rate", 80.0, 8},
                                           {"Line", 52.0, 1},
                                           {"Events", 64.0, 2}}};

/** @return A number with its unit, or a dash. */
std::string number_text(const std::optional<double>& value, std::string_view unit, int decimals = 1)
{
    if (!value) {
        return "\xE2\x80\x94";
    }
    return std::format("{:.{}f}{}", *value, decimals, unit);
}

/** @return @p text in upper case (ASCII). */
std::string upper_of(std::string_view text)
{
    std::string upper(text);
    std::ranges::transform(upper, upper.begin(), [](unsigned char c) { return static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c); });
    return upper;
}

/** @return A value of a filter as the text of its chip. */
std::string chip_text(const JSONValue& value)
{
    if (value.is_bool()) {
        return value.to_bool() ? "yes" : "no";
    }
    if (value.is_number()) {
        return std::format("{:g}", value.to_double());
    }
    return value.to_std_string();
}

/** @return The image of a PNG preview; nullptr if it cannot be read. */
std::shared_ptr<const Image> image_of(const std::filesystem::path& file)
{
    const Expected<RasterImage> raster = RasterImage::load_png(file);
    if (!raster) {
        return nullptr;
    }
    auto image = std::make_shared<Image>(Image::transparent(raster->width(), raster->height()));
    for (int y = 0; y < raster->height(); ++y) {
        for (int x = 0; x < raster->width(); ++x) {
            const RGB c = raster->pixel(x, y);
            image->set_pixel(x, y, Color{c.r, c.g, c.b, 255});
        }
    }
    return image;
}

/** @return The points of a five-pointed star in a box. */
std::vector<Point> star_points(Point center, double radius)
{
    std::vector<Point> points;
    for (int i = 0; i < 10; ++i) {
        const double r = i % 2 == 0 ? radius : radius * 0.45;
        const double angle = -std::numbers::pi / 2.0 + static_cast<double>(i) * std::numbers::pi / 5.0;
        points.push_back(Point{center.x + r * std::cos(angle), center.y + r * std::sin(angle)});
    }
    return points;
}

/** @return The colour of a flag. */
Color flag_color(const Theme& theme, InspectFlag flag)
{
    return flag == InspectFlag::Pick ? theme.positive : (flag == InspectFlag::Reject ? theme.negative : theme.subtle_text);
}

/** @return A row of the inspector. */
InspectorRow row_of(std::string label, std::string value, StatusSeverity severity = StatusSeverity::Neutral, bool mono = true)
{
    InspectorRow row;
    row.label = std::move(label);
    row.value = std::move(value);
    row.severity = severity;
    row.mono = mono;
    return row;
}

/** @return The theme of the inspector's and the side panel's forms. */
Theme panel_theme(const Theme& theme)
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

InspectLibraryFigure::InspectLibraryFigure(const InspectLibrarySession& library, Runner run)
: m_library(library)
, m_run(std::move(run))
, m_theme(Theme::light())
{
}

//=============================================================================================================

void InspectLibraryFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    changed(Change::Appearance);
}

//=============================================================================================================

void InspectLibraryFigure::refresh()
{
    // The previews that became ready since, read once each
    const InspectLibrary* library = m_library.library();
    if (m_generation != m_library.generation()) {
        m_generation = m_library.generation();
        m_images.clear();
        m_thumbnails = 0;
    }
    if (library != nullptr) {
        for (const InspectLibraryItem& item : library->items()) {
            if (m_images.contains(item.id)) {
                continue;
            }
            const std::optional<InspectPreviewOutcome> preview = m_library.preview(item.id);
            if (preview && preview->ok()) {
                m_images.emplace(item.id, image_of(preview->file));
            }
        }
        m_thumbnails = static_cast<int>(std::ranges::count_if(m_images, [](const auto& entry) { return entry.second != nullptr; }));
    }
    changed(Change::Bounds);
}

//=============================================================================================================

Rect InspectLibraryFigure::bounds() const
{
    return {0.0, 0.0, m_width, std::max(m_height, content_height())};
}

//=============================================================================================================

bool InspectLibraryFigure::zoomable() const
{
    // Laid out to the view, scrolled when it is longer
    return false;
}

//=============================================================================================================

void InspectLibraryFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

int InspectLibraryFigure::columns() const
{
    return std::max(1, static_cast<int>((m_width - kGap) / (kCardWidth + kGap)));
}

//=============================================================================================================

double InspectLibraryFigure::content_height() const
{
    const std::size_t count = m_library.listed().size();
    if (m_library.list_mode()) {
        return kBar + kRow * static_cast<double>(count + 1) + kGap;
    }
    const double cardWidth = (m_width - kGap * static_cast<double>(columns() + 1)) / static_cast<double>(columns());
    const double cardHeight = cardWidth * 0.625 + kCardText;
    const auto rows = static_cast<double>((count + static_cast<std::size_t>(columns()) - 1) / static_cast<std::size_t>(columns()));
    return kBar + kGap + rows * (cardHeight + kGap);
}

//=============================================================================================================

void InspectLibraryFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    canvas.set_antialiasing(true);
    canvas.fill_rect(Rect{0.0, 0.0, m_width, std::max(m_height, content_height())}, Brush::solid(m_theme.background));
    m_hits.clear();
    m_drawn.clear();
    const ChromePainter painter(canvas, m_theme, metrics);
    if (m_library.library() == nullptr) {
        painter.empty_state(Rect{0.0, 0.0, m_width, m_height}, Icon::Database, "No library open", "Open a folder or a BIDS dataset (File \xE2\x80\xBA Open Library, Ctrl+Shift+L)");
        return;
    }
    draw_bar(canvas, metrics);
    if (m_library.listed().empty()) {
        painter.empty_state(Rect{0.0, kBar, m_width, m_height - kBar}, Icon::Filter, "No file matches the filters", "Change or clear them in the Library panel of the rail");
        return;
    }
    if (m_library.list_mode()) {
        draw_list(canvas, metrics);
    } else {
        draw_grid(canvas, metrics);
    }
}

//=============================================================================================================

void InspectLibraryFigure::draw_bar(Canvas& canvas, const TextMetrics& metrics) const
{
    const ChromePainter painter(canvas, m_theme, metrics);
    const InspectLibrary& library = *m_library.library();
    canvas.fill_rect(Rect{0.0, 0.0, m_width, kBar}, Brush::solid(m_theme.surface));
    canvas.set_pen(m_theme.separator);
    canvas.draw_line(Point{0.0, kBar - 0.5}, Point{m_width, kBar - 0.5});
    painter.icon(Icon::Database, Rect{12.0, 11.0, 16.0, 16.0}, m_theme.accent_foreground);
    const Font title = m_theme.font(m_theme.font_size, true);
    const std::string name = library.name() + (library.bids() ? "  BIDS" : "");
    const double nameWidth = std::min(painter.text_width(title, name), m_width * 0.35);
    painter.text(Rect{34.0, 0.0, nameWidth + 2.0, kBar}, name, title, m_theme.text);
    std::string count = std::format("{} of {} file{}", m_library.listed().size(), library.items().size(), library.items().size() == 1 ? "" : "s");
    // The metadata being read: how far, until the job ends (cancelled from the jobs of the window)
    const JSONValue scan = m_library.scan_json();
    if (!scan.is_null()) {
        count += std::format("{}reading metadata {} of {}", kDot, scan["read"].to_integer(), scan["total"].to_integer());
    }
    double x = 34.0 + nameWidth + 12.0;
    const Font small = m_theme.font(m_theme.small_font_size);
    const double countWidth = painter.text_width(small, count);
    painter.text(Rect{x, 0.0, countWidth + 2.0, kBar}, count, small, scan.is_null() ? m_theme.muted_text : m_theme.accent_foreground);
    x += countWidth + 10.0;
    // The filters set, as chips
    const JSONObject filter = m_library.filter().to_json();
    for (const auto& member : filter) {
        const std::string label = std::format("{}: {}", member.key(), chip_text(member.value()));
        const double width = painter.chip_width(label, false);
        if (x + width > m_width - 150.0) {
            break;
        }
        painter.chip(Rect{x, 9.0, width, 20.0}, label, StatusSeverity::Info, false);
        x += width + 6.0;
    }
    // Grid or list
    const std::array<std::string, 2> modes{"Grid", "List"};
    const Rect segmented{m_width - 130.0, 7.0, 118.0, 24.0};
    ControlState state;
    painter.segmented(segmented, modes, m_library.list_mode() ? 1 : 0, -1, state);
    m_hits.push_back(Hit{Rect{segmented.x, segmented.y, segmented.width / 2.0, segmented.height}, "layout", "grid", 0});
    m_hits.push_back(Hit{Rect{segmented.x + segmented.width / 2.0, segmented.y, segmented.width / 2.0, segmented.height}, "layout", "list", 0});
}

//=============================================================================================================

void InspectLibraryFigure::draw_grid(Canvas& canvas, const TextMetrics& metrics) const
{
    const int count = columns();
    const double cardWidth = (m_width - kGap * static_cast<double>(count + 1)) / static_cast<double>(count);
    const double cardHeight = cardWidth * 0.625 + kCardText;
    for (std::size_t i = 0; i < m_library.listed().size(); ++i) {
        const auto column = static_cast<double>(i % static_cast<std::size_t>(count));
        const auto row = static_cast<double>(i / static_cast<std::size_t>(count));
        const Rect card{kGap + column * (cardWidth + kGap), kBar + kGap + row * (cardHeight + kGap), cardWidth, cardHeight};
        draw_card(canvas, metrics, *m_library.listed()[i], card);
    }
}

//=============================================================================================================

void InspectLibraryFigure::draw_card(Canvas& canvas, const TextMetrics& metrics, const InspectLibraryItem& item, const Rect& card) const
{
    const ChromePainter painter(canvas, m_theme, metrics);
    const bool selected = m_library.selected() == item.id;
    const std::optional<std::pair<std::string, std::string>>& compared = m_library.compared();
    painter.surface(card, m_theme.corner_radius, m_theme.surface, selected ? m_theme.accent : m_theme.border, Theme::Elevation::Raised);
    if (selected) {
        Pen outline;
        outline.color = m_theme.accent;
        outline.width = 2.0;
        canvas.set_pen(outline);
        canvas.set_brush(Brush());
        canvas.draw_rounded_rect(card, m_theme.corner_radius, m_theme.corner_radius);
    }
    m_drawn.emplace_back(item.id, card);
    m_hits.push_back(Hit{card, "select", item.id, 0});
    const Rect preview{card.x + 6.0, card.y + 6.0, card.width - 12.0, (card.width - 12.0) * 0.625};
    draw_preview(canvas, item, preview);
    // The badges over the preview: A or B of the comparison, the bad channels
    if (compared && (compared->first == item.id || compared->second == item.id)) {
        const std::string side = compared->first == item.id ? "A" : "B";
        const Rect chip{preview.x + 4.0, preview.y + 4.0, 24.0, 18.0};
        painter.surface(chip, chip.height / 2.0, m_theme.surface, m_theme.surface, Theme::Elevation::Flat);
        painter.chip(chip, side, StatusSeverity::Info, false);
    }
    if (!item.info.bads.empty()) {
        const std::string bads = std::format("{} bad", item.info.bads.size());
        const double width = painter.chip_width(bads);
        // On the surface, as the chip's tint alone is lost on the traces
        const Rect chip{preview.x + preview.width - width - 4.0, preview.y + 4.0, width, 18.0};
        painter.surface(chip, chip.height / 2.0, m_theme.surface, m_theme.surface, Theme::Elevation::Flat);
        painter.chip(chip, bads, StatusSeverity::Warning);
    }
    // Title, what it is, flag and stars
    double y = preview.y + preview.height + 6.0;
    painter.text(Rect{card.x + 8.0, y, card.width - 16.0, 18.0}, item.title(), m_theme.font(m_theme.font_size, true), m_theme.text);
    y += 18.0;
    // Files of the same name in different folders tell apart by theirs
    painter.text(Rect{card.x + 8.0, y, card.width - 16.0, 16.0}, item.folder().empty() ? std::string("/") : item.folder() + "/", m_theme.font(m_theme.small_font_size),
                 m_theme.subtle_text);
    y += 16.0;
    std::string what = item.datatype.empty() ? std::string(analyze_file_kind_label(item.kind)) : to_lower(item.datatype);
    if (item.info.sfreq) {
        what += std::string(kDot) + number_text(item.info.sfreq, " Hz", 0);
    }
    if (item.info.duration) {
        what += std::string(kDot) + number_text(item.info.duration, " s", 1);
    }
    if (!item.info.channel_types.empty()) {
        what += std::string(kDot) + std::format("{} ch", item.info.channel_count());
    }
    painter.text(Rect{card.x + 8.0, y, card.width - 16.0, 16.0}, what, m_theme.font(m_theme.small_font_size), m_theme.muted_text);
    if (kInspectBrowser) {
        return;
    }
    y += 18.0;
    const InspectAnnotation annotation = m_library.library()->annotations().of(item.id);
    const Rect flag{card.x + 6.0, y, 18.0, 16.0};
    painter.icon(Icon::Flag, Rect{flag.x + 1.0, flag.y, 14.0, 14.0}, flag_color(m_theme, annotation.flag));
    m_hits.push_back(Hit{flag, "flag", item.id, static_cast<int>(annotation.flag)});
    draw_stars(canvas, item.id, annotation.rating, Point{card.x + 30.0, y + 7.0}, 6.0, true);
    if (!annotation.note.empty()) {
        painter.icon(Icon::Notes, Rect{card.x + card.width - 22.0, y, 14.0, 14.0}, m_theme.muted_text);
    }
}

//=============================================================================================================

void InspectLibraryFigure::draw_stars(Canvas& canvas, const std::string& id, int rating, Point origin, double size, bool hits) const
{
    for (int star = 1; star <= 5; ++star) {
        const Point center{origin.x + (static_cast<double>(star) - 0.5) * (2.0 * size + 2.0), origin.y};
        canvas.set_pen(star <= rating ? m_theme.alarm_medium : m_theme.border_strong);
        canvas.set_brush(star <= rating ? Brush::solid(m_theme.alarm_medium) : Brush());
        canvas.draw_polygon(star_points(center, size));
        if (hits) {
            // A click on the star of the rating takes the stars away
            m_hits.push_back(Hit{Rect{center.x - size - 1.0, center.y - size - 1.0, 2.0 * size + 2.0, 2.0 * size + 2.0}, "rate", id, star == rating ? 0 : star});
        }
    }
    canvas.set_brush(Brush());
}

//=============================================================================================================

void InspectLibraryFigure::draw_preview(Canvas& canvas, const InspectLibraryItem& item, const Rect& area) const
{
    const auto found = m_images.find(item.id);
    if (found != m_images.end() && found->second != nullptr) {
        canvas.draw_image(area, found->second, true);
        return;
    }
    canvas.fill_rect(area, Brush::solid(m_theme.surface_sunken));
    const std::optional<InspectPreviewOutcome> preview = m_library.preview(item.id);
    std::string text;
    Icon icon = Icon::Image;
    if (!inspect_has_preview(item.kind)) {
        text = std::string(analyze_file_kind_label(item.kind));
        icon = Icon::Layers;
    } else if (!preview) {
        text = "Computing preview\xE2\x80\xA6";
        icon = Icon::Refresh;
    } else {
        text = "No preview";
        icon = Icon::AlertTriangle;
    }
    draw_icon(canvas, icon, Rect{area.x + area.width / 2.0 - 10.0, area.y + area.height / 2.0 - 18.0, 20.0, 20.0}, m_theme.subtle_text);
    canvas.set_font(m_theme.font(m_theme.small_font_size));
    canvas.set_pen(m_theme.subtle_text);
    canvas.draw_text(Rect{area.x, area.y + area.height / 2.0 + 6.0, area.width, 16.0}, Align::Center, text);
}

//=============================================================================================================

void InspectLibraryFigure::draw_list(Canvas& canvas, const TextMetrics& metrics) const
{
    const ChromePainter painter(canvas, m_theme, metrics);
    // The columns that fit beside a file name of 220 pixels: the least needed give way first
    std::array<bool, kColumns.size()> shown{};
    shown.fill(true);
    double fixed = std::accumulate(kColumns.begin(), kColumns.end(), 0.0, [](double sum, const Column& column) { return sum + column.width; });
    if (kInspectBrowser) {
        shown[0] = shown[1] = false;
        fixed -= kColumns[0].width + kColumns[1].width;
    }
    for (int drop = 1; fixed + 220.0 + 2.0 * kGap > m_width && drop <= 9; ++drop) {
        for (std::size_t c = 0; c < kColumns.size(); ++c) {
            if (kColumns[c].drop == drop) {
                shown[c] = false;
                fixed -= kColumns[c].width;
            }
        }
    }
    const double titleWidth = std::max(160.0, m_width - 2.0 * kGap - fixed);
    double y = kBar;
    // The header
    canvas.fill_rect(Rect{0.0, y, m_width, kRow}, Brush::solid(m_theme.surface_sunken));
    const Font header = m_theme.font(m_theme.caption_font_size, true);
    double x = kGap;
    const auto cell = [&](const std::string& text, double width, const Font& font, Color color, Align align = Align::Left | Align::VCenter) {
        painter.text(Rect{x + 4.0, y, width - 8.0, kRow}, text, font, color, align);
        x += width;
    };
    cell("FILE", titleWidth, header, m_theme.muted_text);
    for (std::size_t c = 0; c < kColumns.size(); ++c) {
        if (shown[c]) {
            cell(upper_of(kColumns[c].title), kColumns[c].width, header, m_theme.muted_text, c >= 7 ? Align::Right | Align::VCenter : Align::Left | Align::VCenter);
        }
    }
    y += kRow;
    const Font body = m_theme.font(m_theme.small_font_size);
    const Font mono = m_theme.mono_font(m_theme.caption_font_size);
    const auto dash = [](const std::string& text) {
        return text.empty() ? std::string("\xE2\x80\x94") : text;
    };
    for (const InspectLibraryItem* item : m_library.listed()) {
        const Rect row{0.0, y, m_width, kRow};
        const bool selected = m_library.selected() == item->id;
        canvas.fill_rect(row, Brush::solid(selected ? m_theme.selection : m_theme.surface));
        canvas.set_pen(m_theme.separator);
        canvas.draw_line(Point{0.0, y + kRow - 0.5}, Point{m_width, y + kRow - 0.5});
        m_drawn.emplace_back(item->id, row);
        m_hits.push_back(Hit{row, "select", item->id, 0});
        x = kGap;
        // The file with its folder, so that files of the same name tell apart
        cell(item->bids || item->folder().empty() ? item->title() : item->folder() + "/" + item->title(), titleWidth, body, m_theme.text);
        if (!kInspectBrowser) {
            const InspectAnnotation annotation = m_library.library()->annotations().of(item->id);
            const Rect flag{x + 3.0, y + 5.0, 16.0, 16.0};
            painter.icon(Icon::Flag, Rect{flag.x, flag.y + 1.0, 14.0, 14.0}, flag_color(m_theme, annotation.flag));
            m_hits.push_back(Hit{flag, "flag", item->id, static_cast<int>(annotation.flag)});
            x += kColumns[0].width;
            draw_stars(canvas, item->id, annotation.rating, Point{x + 2.0, y + kRow / 2.0}, 5.0, true);
            x += kColumns[1].width;
        }
        const Align right = Align::Right | Align::VCenter;
        const std::array<std::string, kColumns.size()> values{std::string(),
                                                              std::string(),
                                                              dash(item->subject),
                                                              dash(item->session),
                                                              dash(item->task),
                                                              dash(item->run),
                                                              item->datatype.empty() ? std::string(analyze_file_kind_label(item->kind)) : item->datatype,
                                                              number_text(item->info.duration, " s"),
                                                              item->info.channel_types.empty() ? std::string("\xE2\x80\x94") : std::to_string(item->info.channel_count()),
                                                              std::to_string(item->info.bads.size()),
                                                              number_text(item->info.sfreq, " Hz", 0),
                                                              number_text(item->info.line_freq, "", 0),
                                                              item->info.events ? std::to_string(*item->info.events) : std::string("\xE2\x80\x94")};
        for (std::size_t c = 2; c < kColumns.size(); ++c) {
            if (!shown[c]) {
                continue;
            }
            const bool text = c == 4 || c == 6;
            const Color color = c == 9 ? (item->info.bads.empty() ? m_theme.muted_text : m_theme.warning) : m_theme.text;
            cell(values[c], kColumns[c].width, text ? body : mono, color, c >= 7 ? right : Align::Left | Align::VCenter);
        }
        y += kRow;
    }
}

//=============================================================================================================

const InspectLibraryFigure::Hit* InspectLibraryFigure::hit_at(Point point) const
{
    // The last drawn is on top: the flag and the stars over their card
    for (auto it = m_hits.rbegin(); it != m_hits.rend(); ++it) {
        if (it->rect.contains(point)) {
            return &*it;
        }
    }
    return nullptr;
}

//=============================================================================================================

std::optional<Rect> InspectLibraryFigure::target(std::string_view action, std::string_view id, int value) const
{
    int star = 0;
    for (const Hit& hit : m_hits) {
        if (hit.action != action || hit.id != id) {
            continue;
        }
        // The stars of a file come in their order
        if (action != "rate" || ++star == value) {
            return hit.rect;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

bool InspectLibraryFigure::press(Point point, Modifier modifiers)
{
    const Hit* hit = hit_at(point);
    if (hit == nullptr || !m_run) {
        return false;
    }
    if (hit->action == "layout") {
        m_run("inspect.library.layout", JSONObject{{"mode", hit->id}});
    } else if (hit->action == "flag") {
        // None, picked, rejected and none again
        const auto next = static_cast<InspectFlag>((hit->value + 1) % 3);
        m_run("inspect.library.flag", JSONObject{{"item", hit->id}, {"flag", std::string(inspect_flag_name(next))}});
    } else if (hit->action == "rate") {
        m_run("inspect.library.rate", JSONObject{{"item", hit->id}, {"stars", hit->value}});
    } else if (has_flag(modifiers, Modifier::Shift) && !m_library.selected().empty() && m_library.selected() != hit->id) {
        m_run("inspect.library.compare", JSONObject{{"a", m_library.selected()}, {"b", hit->id}});
    } else {
        m_run("inspect.library.select", JSONObject{{"item", hit->id}});
    }
    return true;
}

//=============================================================================================================

bool InspectLibraryFigure::double_click(Point point)
{
    const Hit* hit = hit_at(point);
    if (hit == nullptr || hit->action != "select" || !m_run) {
        return false;
    }
    m_run("inspect.library.view", JSONObject{{"item", hit->id}});
    return true;
}

//=============================================================================================================

InspectCompareFigure::InspectCompareFigure(const InspectLibrarySession& library)
: m_library(library)
, m_theme(Theme::light())
{
}

//=============================================================================================================

void InspectCompareFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    changed(Change::Appearance);
}

//=============================================================================================================

void InspectCompareFigure::refresh()
{
    m_comparison = {};
    m_images = {};
    m_titles = {};
    const InspectLibrary* library = m_library.library();
    if (library != nullptr && m_library.compared()) {
        const InspectLibraryItem* a = library->find(m_library.compared()->first);
        const InspectLibraryItem* b = library->find(m_library.compared()->second);
        if (a != nullptr && b != nullptr) {
            m_comparison = inspect_compare(*a, *b);
            const std::array<const InspectLibraryItem*, 2> items{a, b};
            for (std::size_t i = 0; i < items.size(); ++i) {
                m_titles[i] = items[i]->title();
                const std::optional<InspectPreviewOutcome> preview = m_library.preview(items[i]->id);
                m_images[i] = preview && preview->ok() ? image_of(preview->file) : nullptr;
            }
        }
    }
    changed(Change::Bounds);
}

//=============================================================================================================

Rect InspectCompareFigure::bounds() const
{
    const double rows = static_cast<double>(m_comparison["rows"].to_array().size());
    return {0.0, 0.0, m_width, std::max(m_height, m_width * 0.33 + 90.0 + rows * 24.0)};
}

//=============================================================================================================

bool InspectCompareFigure::zoomable() const
{
    return false;
}

//=============================================================================================================

void InspectCompareFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

void InspectCompareFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    canvas.set_antialiasing(true);
    const Rect area = bounds();
    canvas.fill_rect(area, Brush::solid(m_theme.surface));
    const ChromePainter painter(canvas, m_theme, metrics);
    if (m_comparison.empty()) {
        painter.empty_state(Rect{0.0, 0.0, m_width, m_height}, Icon::SplitHorizontal, "Nothing compared",
                            "Select a file of the library, then shift-click another one to compare them side by side");
        return;
    }
    constexpr double kPad = 14.0;
    const double half = (m_width - 3.0 * kPad) / 2.0;
    const double previewHeight = half * 0.625;
    for (std::size_t i = 0; i < 2; ++i) {
        const double x = kPad + static_cast<double>(i) * (half + kPad);
        painter.chip(Rect{x, kPad, 24.0, 20.0}, i == 0 ? "A" : "B", StatusSeverity::Info, false);
        painter.text(Rect{x + 30.0, kPad, half - 30.0, 20.0}, m_titles[i], m_theme.font(m_theme.font_size, true), m_theme.text);
        const Rect preview{x, kPad + 26.0, half, previewHeight};
        if (m_images[i] != nullptr) {
            canvas.draw_image(preview, m_images[i], true);
        } else {
            canvas.fill_rect(preview, Brush::solid(m_theme.surface_sunken));
            painter.text(preview, "No preview", m_theme.font(m_theme.small_font_size), m_theme.subtle_text, Align::Center);
        }
        canvas.set_pen(m_theme.border);
        canvas.set_brush(Brush());
        canvas.draw_rect(preview);
    }
    // The metadata row by row, the rows that differ marked
    double y = kPad + 26.0 + previewHeight + 16.0;
    const Font label = m_theme.font(m_theme.small_font_size);
    const Font value = m_theme.mono_font(m_theme.caption_font_size + 1.0);
    const double labelWidth = std::min(170.0, m_width * 0.28);
    const double column = (m_width - 2.0 * kPad - labelWidth) / 2.0;
    const auto text_of = [](const JSONValue& v) -> std::string {
        if (v.is_null() || v.is_undefined()) {
            return "\xE2\x80\x94";
        }
        if (v.is_bool()) {
            return v.to_bool() ? "yes" : "no";
        }
        if (v.is_integer()) {
            return std::to_string(v.to_integer());
        }
        if (v.is_double()) {
            return std::format("{:g}", v.to_double());
        }
        return v.to_std_string();
    };
    painter.text(Rect{kPad, y, m_width - 2.0 * kPad, 20.0}, std::format("{} of {} fields differ", m_comparison["differences"].to_int(), m_comparison["rows"].to_array().size()),
                 m_theme.font(m_theme.small_font_size, true), m_theme.muted_text);
    y += 24.0;
    for (const JSONValue& row : m_comparison["rows"].to_array()) {
        const bool differs = row["differs"].to_bool();
        if (differs) {
            canvas.fill_rect(Rect{kPad - 4.0, y, m_width - 2.0 * kPad + 8.0, 22.0}, Brush::solid(m_theme.accent_subtle));
        }
        painter.text(Rect{kPad, y, labelWidth - 8.0, 22.0}, row["label"].to_std_string(), label, m_theme.muted_text);
        painter.text(Rect{kPad + labelWidth, y, column - 8.0, 22.0}, text_of(row["a"]), value, differs ? m_theme.text : m_theme.muted_text);
        painter.text(Rect{kPad + labelWidth + column, y, column - 8.0, 22.0}, text_of(row["b"]), value, differs ? m_theme.text : m_theme.muted_text);
        y += 24.0;
    }
    std::vector<std::string> onlyA;
    std::vector<std::string> onlyB;
    for (const JSONValue& bad : m_comparison["bads_only_a"].to_array()) {
        onlyA.push_back(bad.to_std_string());
    }
    for (const JSONValue& bad : m_comparison["bads_only_b"].to_array()) {
        onlyB.push_back(bad.to_std_string());
    }
    if (!onlyA.empty() || !onlyB.empty()) {
        painter.text(Rect{kPad, y, labelWidth - 8.0, 22.0}, "Bad in one only", label, m_theme.warning);
        painter.text(Rect{kPad + labelWidth, y, column - 8.0, 22.0}, onlyA.empty() ? std::string("\xE2\x80\x94") : join(onlyA, ", "), value, m_theme.warning);
        painter.text(Rect{kPad + labelWidth + column, y, column - 8.0, 22.0}, onlyB.empty() ? std::string("\xE2\x80\x94") : join(onlyB, ", "), value, m_theme.warning);
    }
}

//=============================================================================================================

InspectLibraryView::InspectLibraryView(ApplicationFrame& frame, Application& application, InspectLibrarySession& library)
: m_frame(frame)
, m_application(application)
, m_library(library)
, m_theme(frame.theme())
{
    m_figure = std::make_unique<InspectLibraryFigure>(library, [this](const std::string& id, const JSONObject& params) { run(id, params); });
    m_figureView = std::make_unique<FigureView>(*m_figure, m_theme);
    m_compare = std::make_unique<InspectCompareFigure>(library);
    m_compareView = std::make_unique<FigureView>(*m_compare, m_theme);
    for (RenderSurfaceClient* client : std::initializer_list<RenderSurfaceClient*>{m_figureView.get(), m_compareView.get()}) {
        client->set_text_metrics(&frame.text_metrics());
    }
    build_filters();
    m_listener = library.add_listener([this](InspectLibrarySession::Change change) { on_change(change); });
    apply_theme(m_theme);
    m_figure->refresh();
}

//=============================================================================================================

InspectLibraryView::~InspectLibraryView()
{
    m_alive.reset();
    m_library.remove_listener(m_listener);
}

//=============================================================================================================

void InspectLibraryView::attach(AnalyzeWindow& window)
{
    m_window = &window;
}

//=============================================================================================================

std::vector<WorkbenchTile> InspectLibraryView::tiles()
{
    const auto tile = [](std::string id, std::string title, Icon icon, RenderSurfaceClient* client) {
        WorkbenchTile t;
        t.id = std::move(id);
        t.title = std::move(title);
        t.icon = icon;
        t.client = client;
        t.closable = false;
        return t;
    };
    WorkbenchTile grid = tile("library", "Library", Icon::Database, m_figureView.get());
    if (const InspectLibrary* library = m_library.library()) {
        grid.badge = std::format("{} / {}", m_library.listed().size(), library->items().size());
    }
    return {grid, tile("compare", "Compare", Icon::SplitHorizontal, m_compareView.get())};
}

//=============================================================================================================

bool InspectLibraryView::has_content() const
{
    return m_library.library() != nullptr;
}

//=============================================================================================================

std::vector<PresetCard> InspectLibraryView::welcome_cards() const
{
    PresetCard card;
    card.id = "library";
    card.title = "Open a library";
    card.description = kInspectBrowser ? "Choose a small folder or BIDS dataset with its sidecars to preview, filter and compare recordings."
                                       : "A folder or a BIDS dataset: every recording with its metadata and a preview, to filter, flag, rate and compare.";
    card.icon = Icon::Database;
    card.primary = true;
    card.action_label = "Open library";
    return {card};
}

//=============================================================================================================

std::vector<RailEntry> InspectLibraryView::rail_entries() const
{
    // The shell writes 99+ for more
    const int listed = m_library.library() != nullptr ? static_cast<int>(m_library.listed().size()) : 0;
    return {RailEntry{"library", Icon::Filter, "Filters", listed, false}};
}

//=============================================================================================================

std::optional<std::pair<std::string, RenderSurfaceClient*>> InspectLibraryView::side_panel(const std::string& id)
{
    if (id != "library") {
        return std::nullopt;
    }
    return std::pair<std::string, RenderSurfaceClient*>{"Filters", m_filterView.get()};
}

//=============================================================================================================

std::vector<InspectorSection> InspectLibraryView::inspector_sections()
{
    std::vector<InspectorSection> sections;
    const InspectLibrary* library = m_library.library();
    const InspectLibraryItem* item = library != nullptr ? library->find(m_library.selected()) : nullptr;
    if (item == nullptr) {
        return sections;
    }
    InspectorSection section;
    section.id = "library_item";
    section.title = item->title();
    section.chip = item->bids ? "BIDS" : std::string(analyze_file_kind_label(item->kind));
    section.chip_severity = StatusSeverity::Info;
    const InspectRecordingInfo& info = item->info;
    const auto entity = [&section](const char* label, const std::string& value) {
        if (!value.empty()) {
            section.rows.push_back(row_of(label, value));
        }
    };
    section.rows.push_back(row_of("File", utf8_from_path(item->path.filename()), StatusSeverity::Neutral, false));
    section.rows.push_back(row_of("Kind", std::string(analyze_file_kind_label(item->kind)), StatusSeverity::Neutral, false));
    entity("Subject", item->subject);
    entity("Session", item->session);
    entity("Task", item->task);
    entity("Acquisition", item->acquisition);
    entity("Run", item->run);
    entity("Datatype", item->datatype);
    if (!item->folder().empty()) {
        section.rows.push_back(row_of("Folder", item->folder(), StatusSeverity::Neutral, false));
    }
    if (!item->read) {
        section.rows.push_back(row_of("Metadata", "being read\xE2\x80\xA6", StatusSeverity::Info, false));
    }
    // The measurement of every kind that has one (raw data, evoked responses, epochs, spectra, ...)
    const bool measurement = info.sfreq || !info.channel_types.empty();
    if (measurement) {
        section.rows.push_back(row_of("Sampling rate", number_text(info.sfreq, " Hz", 2)));
        if (info.line_freq) {
            section.rows.push_back(row_of("Line frequency", number_text(info.line_freq, " Hz", 0)));
        }
        section.rows.push_back(row_of("Duration", number_text(info.duration, " s", 3)));
        section.rows.push_back(row_of("Channels", info.channel_types.empty() ? std::string("\xE2\x80\x94") : std::to_string(info.channel_count())));
        for (const auto& [type, count] : info.channel_types) {
            section.rows.push_back(row_of(std::format("  {}", type), std::to_string(count)));
        }
    }
    if (measurement || !info.bads.empty()) {
        section.rows.push_back(row_of("Bad channels", info.bads.empty() ? std::string("none") : std::format("{}: {}", info.bads.size(), join(info.bads, ", ")),
                                      info.bads.empty() ? StatusSeverity::Positive : StatusSeverity::Warning, false));
    }
    if (item->kind == AnalyzeFileKind::Raw || info.events) {
        section.rows.push_back(row_of("Events", info.events ? std::to_string(*info.events) : std::string("unknown")));
    }
    if (measurement) {
        section.rows.push_back(row_of("Digitization", info.digitized ? (*info.digitized ? "present" : "none") : "unknown", info.digitized.value_or(false) ? StatusSeverity::Positive : StatusSeverity::Neutral,
                                      false));
    }
    if (!info.acq_time.empty()) {
        section.rows.push_back(row_of("Acquired", info.acq_time));
    }
    // What the kind tells beside: conditions and their averages, epochs, sources, ...
    for (const auto& [label, value] : info.facts) {
        section.rows.push_back(row_of(label, value, StatusSeverity::Neutral, false));
    }
    if (!info.source.empty()) {
        std::set<std::string> sources;
        for (const auto& [field, from] : info.source) {
            sources.insert(from);
        }
        section.rows.push_back(row_of("Metadata from", join(std::vector<std::string>(sources.begin(), sources.end()), " and "), StatusSeverity::Neutral, false));
    }
    section.rows.push_back(row_of("Size", std::format("{:.1f} MB", static_cast<double>(item->size) / 1.0e6)));
    if (!item->error.empty()) {
        section.rows.push_back(row_of("Header", item->error, StatusSeverity::Negative, false));
    }
    sections.push_back(std::move(section));
    if (kInspectBrowser) {
        return sections;
    }
    // Flag, stars and note, kept in the user's settings
    if (m_annotated != item->id || !m_annotationForm) {
        build_annotation_form();
    }
    InspectorSection annotation;
    annotation.id = "library_annotation";
    annotation.title = "Flag, rating and note";
    const InspectAnnotation noted = library->annotations().of(item->id);
    annotation.chip = noted.flag == InspectFlag::None ? std::string() : std::string(inspect_flag_name(noted.flag));
    annotation.chip_severity = noted.flag == InspectFlag::Reject ? StatusSeverity::Negative : StatusSeverity::Positive;
    annotation.client = m_annotationView.get();
    m_annotationView->set_view_size(327.0, std::max(m_annotationView->content_height(), 1.0));
    annotation.client_height = std::ceil(m_annotationView->content_height()) + 8.0;
    sections.push_back(std::move(annotation));
    return sections;
}

//=============================================================================================================

std::string InspectLibraryView::inspector_title() const
{
    const InspectLibrary* library = m_library.library();
    const InspectLibraryItem* item = library != nullptr ? library->find(m_library.selected()) : nullptr;
    return item != nullptr ? item->title() : std::string();
}

//=============================================================================================================

bool InspectLibraryView::chrome_command(const std::string& command)
{
    if (command == "welcome.preset.library") {
        m_frame.trigger("inspect.library.open");
        return true;
    }
    return false;
}

//=============================================================================================================

JSONObject InspectLibraryView::inspect() const
{
    JSONObject json = m_library.to_json();
    JSONArray drawn;
    for (const auto& [id, rect] : m_figure->drawn()) {
        drawn.append(id);
    }
    json.insert("drawn", drawn);
    json.insert("thumbnails", m_figure->thumbnails());
    json.insert("compare_rows", static_cast<std::int64_t>(m_compare->comparison()["rows"].to_array().size()));
    return json;
}

//=============================================================================================================

void InspectLibraryView::apply_theme(const Theme& theme)
{
    m_theme = theme;
    m_figure->set_theme(theme);
    m_figureView->set_theme(theme);
    m_figureView->set_background(theme.background);
    m_compare->set_theme(theme);
    m_compareView->set_theme(theme);
    m_compareView->set_background(theme.surface);
    m_filterView->set_theme(panel_theme(theme));
    if (m_annotationView) {
        m_annotationView->set_theme(panel_theme(theme));
    }
}

//=============================================================================================================

void InspectLibraryView::run(const std::string& id, const JSONObject& params)
{
    static_cast<void>(m_application.start(id, params, [this, alive = std::weak_ptr<bool>(m_alive), id](const CommandOutcome& done) {
        if (!alive.expired() && !done) {
            const CommandError& error = done.error();
            m_frame.notify(std::format("{} failed", id), error.hint.empty() ? error.message : error.message + ". " + error.hint, StatusSeverity::Negative);
        }
    }));
}

//=============================================================================================================

void InspectLibraryView::on_change(InspectLibrarySession::Change change)
{
    switch (change) {
        case InspectLibrarySession::Change::Opened:
            m_figure->refresh();
            m_compare->refresh();
            build_filters();
            if (m_window != nullptr) {
                m_window->refresh();
            }
            if (m_library.library() != nullptr) {
                m_frame.workspace().focus_tile("library");
            }
            break;
        case InspectLibrarySession::Change::Listed:
            read_filters();
            m_figure->refresh();
            break;
        case InspectLibrarySession::Change::Compared:
            m_compare->refresh();
            m_frame.workspace().focus_tile("compare");
            break;
        case InspectLibrarySession::Change::Previewed:
            m_figure->refresh();
            if (m_library.compared()) {
                m_compare->refresh();
            }
            break;
        case InspectLibrarySession::Change::Annotated:
            m_annotated.clear();
            m_figure->refresh();
            break;
        case InspectLibrarySession::Change::Read:
            m_figure->refresh();
            if (m_library.compared()) {
                m_compare->refresh();
            }
            // The choices of the filters follow the metadata read in the background (the sampling rates of a folder's
            // files), once it is read
            if (m_library.scan_job().empty() && m_library.library() != nullptr && m_library.library()->facets() != m_filterFacets) {
                build_filters();
            }
            break;
        case InspectLibrarySession::Change::Selected:
        case InspectLibrarySession::Change::Layout:
            m_figure->refresh();
            break;
    }
    // The badge of the tile and the rail, and the inspector follow
    if (m_library.library() != nullptr) {
        for (const WorkbenchTile& tile : tiles()) {
            if (const WorkbenchTile* current = m_frame.workspace().tile(tile.id); current != nullptr && current->badge != tile.badge) {
                WorkbenchTile updated = *current;
                updated.badge = tile.badge;
                m_frame.workspace().update_tile(updated);
            }
        }
    }
    if (m_window != nullptr && change != InspectLibrarySession::Change::Opened && change != InspectLibrarySession::Change::Previewed) {
        m_window->refresh();
    }
}

//=============================================================================================================

void InspectLibraryView::build_filters()
{
    // The old view unregisters from its form when it goes, so it must go before the form
    const auto previousForm = std::move(m_filterForm);
    const auto previousView = std::move(m_filterView);
    m_filterForm = std::make_unique<SettingsForm>();
    SettingsForm& form = *m_filterForm;
    const InspectLibrary* library = m_library.library();
    form.add_action("open", "Open library\xE2\x80\xA6", "Library");
    m_filterFacets = JSONObject();
    if (library != nullptr) {
        form.add_info("root", library->bids() ? "BIDS dataset" : "Folder", utf8_from_path(library->root()), "Library");
        form.add_text("text", "Search", m_library.filter().text, "Filters");
        const JSONObject facets = library->facets();
        m_filterFacets = facets;
        const auto choice = [&form, &facets](const std::string& key, const std::string& label, const std::string& value, const std::string& prefix) {
            std::vector<SettingChoice> choices{SettingChoice{"", "All"}};
            for (const JSONValue& entry : facets[key].to_array()) {
                const std::string text = entry.is_string() ? entry.to_std_string() : std::format("{:g}", entry.to_double());
                choices.push_back(SettingChoice{text, prefix + text});
            }
            SettingField field;
            field.key = key;
            field.kind = SettingField::Kind::Choice;
            field.label = label;
            field.choices = std::move(choices);
            field.default_value = value;
            field.style = SettingField::Style::Select;
            field.group = "Filters";
            field.persistent = false;
            form.add(std::move(field));
        };
        const InspectLibraryFilter& filter = m_library.filter();
        choice("subject", "Subject", filter.subject, "sub-");
        choice("session", "Session", filter.session, "ses-");
        choice("task", "Task", filter.task, "");
        choice("datatype", "Datatype", filter.datatype, "");
        choice("kind", "Kind", filter.kind, "");
        choice("sfreq", "Sampling rate", filter.sfreq ? std::format("{:g}", std::round(*filter.sfreq * 100.0) / 100.0) : std::string(), "");
        SettingField bads;
        bads.key = "has_bads";
        bads.kind = SettingField::Kind::Choice;
        bads.label = "Bad channels";
        bads.choices = {{"", "Any"}, {"yes", "With"}, {"no", "Without"}};
        bads.default_value = filter.has_bads ? (*filter.has_bads ? "yes" : "no") : std::string();
        bads.style = SettingField::Style::Segmented;
        bads.group = "Filters";
        bads.persistent = false;
        form.add(std::move(bads));
        if (!kInspectBrowser) {
            SettingField flag;
            flag.key = "flag";
            flag.kind = SettingField::Kind::Choice;
            flag.label = "Flag";
            flag.choices = {{"", "Any"}, {"pick", "Picked"}, {"reject", "Rejected"}, {"none", "None"}};
            flag.default_value = filter.flag ? std::string(inspect_flag_name(*filter.flag)) : std::string();
            flag.style = SettingField::Style::Segmented;
            flag.group = "Filters";
            flag.persistent = false;
            form.add(std::move(flag));
            form.add_int("min_rating", "At least stars", filter.min_rating, 0, 5, 1, {}, "Filters");
        }
        form.add_action("clear", "Clear filters", "Filters");
        SettingField layout;
        layout.key = "layout";
        layout.kind = SettingField::Kind::Choice;
        layout.label = "Show as";
        layout.choices = {{"grid", "Grid"}, {"list", "List"}};
        layout.default_value = m_library.list_mode() ? std::string("list") : std::string("grid");
        layout.style = SettingField::Style::Segmented;
        layout.group = "View";
        layout.persistent = false;
        form.add(std::move(layout));
        form.add_info("hint", "Compare", "Select a file, then shift-click another one", "View");
    }
    form.add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        if (m_applying) {
            return;
        }
        if (key == "open") {
            m_application.post([this, alive = std::weak_ptr<bool>(m_alive)]() {
                if (!alive.expired()) {
                    m_frame.trigger("inspect.library.open");
                }
            });
            return;
        }
        if (key == "layout") {
            run("inspect.library.layout", JSONObject{{"mode", m_filterForm->get<std::string>("layout", "grid")}});
            return;
        }
        // Every criterion of the bar, as one inspect.library.list
        JSONObject params;
        if (key != "clear") {
            for (const char* text : {"text", "subject", "session", "task", "datatype", "kind", "flag"}) {
                if (const std::string value = m_filterForm->get<std::string>(text); !value.empty()) {
                    params.insert(text, value);
                }
            }
            if (const std::string value = m_filterForm->get<std::string>("sfreq"); !value.empty()) {
                params.insert("sfreq", to_double(value).value_or(0.0));
            }
            if (const std::string value = m_filterForm->get<std::string>("has_bads"); !value.empty()) {
                params.insert("has_bads", value == "yes");
            }
            if (const int stars = m_filterForm->get<int>("min_rating"); stars > 0) {
                params.insert("min_rating", stars);
            }
        }
        m_application.post([this, alive = std::weak_ptr<bool>(m_alive), params]() {
            if (!alive.expired()) {
                run("inspect.library.list", params);
            }
        });
    });
    m_filterView = std::make_unique<FormView>(form, panel_theme(m_theme));
    m_filterView->set_text_metrics(&m_frame.text_metrics());
    // The dock shows the new view before the old one goes
    if (m_frame.shell().panel_client("library") != nullptr) {
        m_frame.shell().set_panel("library", "Filters", m_filterView.get());
    }
}

//=============================================================================================================

void InspectLibraryView::read_filters()
{
    // The bar shows the filter however it was set, by the bar, the palette or an agent
    const InspectLibraryFilter& filter = m_library.filter();
    m_applying = true;
    for (const auto& [key, value] : std::array<std::pair<const char*, const std::string*>, 6>{
             {{"text", &filter.text}, {"subject", &filter.subject}, {"session", &filter.session}, {"task", &filter.task}, {"datatype", &filter.datatype}, {"kind", &filter.kind}}}) {
        static_cast<void>(m_filterForm->set_value(key, *value));
    }
    static_cast<void>(m_filterForm->set_value("sfreq", filter.sfreq ? std::format("{:g}", std::round(*filter.sfreq * 100.0) / 100.0) : std::string()));
    static_cast<void>(m_filterForm->set_value("has_bads", filter.has_bads ? std::string(*filter.has_bads ? "yes" : "no") : std::string()));
    if (!kInspectBrowser) {
        static_cast<void>(m_filterForm->set_value("flag", filter.flag ? std::string(inspect_flag_name(*filter.flag)) : std::string()));
        static_cast<void>(m_filterForm->set_value("min_rating", filter.min_rating));
    }
    static_cast<void>(m_filterForm->set_value("layout", m_library.list_mode() ? std::string("list") : std::string("grid")));
    m_applying = false;
}

//=============================================================================================================

void InspectLibraryView::build_annotation_form()
{
    const InspectLibrary* library = m_library.library();
    const std::string id = m_library.selected();
    m_annotated = id;
    const InspectAnnotation annotation = library != nullptr ? library->annotations().of(id) : InspectAnnotation();
    // The inspector still shows the old view until the caller hands it the new one: the old one is kept until the
    // next form is built, the view before its form
    m_retiredAnnotationView = std::move(m_annotationView);
    m_retiredAnnotationForm = std::move(m_annotationForm);
    m_annotationForm = std::make_unique<SettingsForm>();
    SettingField flag;
    flag.key = "flag";
    flag.kind = SettingField::Kind::Choice;
    flag.label = "Flag";
    flag.choices = {{"none", "None"}, {"pick", "Pick"}, {"reject", "Reject"}};
    flag.default_value = std::string(inspect_flag_name(annotation.flag));
    flag.style = SettingField::Style::Segmented;
    flag.persistent = false;
    m_annotationForm->add(std::move(flag));
    SettingField stars;
    stars.key = "stars";
    stars.kind = SettingField::Kind::Int;
    stars.label = "Stars";
    stars.default_value = annotation.rating;
    stars.minimum = 0.0;
    stars.maximum = 5.0;
    stars.style = SettingField::Style::Slider;
    stars.persistent = false;
    m_annotationForm->add(std::move(stars));
    SettingField note;
    note.key = "note";
    note.kind = SettingField::Kind::Text;
    note.label = "Note";
    note.default_value = annotation.note;
    note.commit = SettingField::Commit::WhenFinished;
    note.persistent = false;
    m_annotationForm->add(std::move(note));
    m_annotationForm->add_info("kept", "Kept in", "your settings, not in the library");
    m_annotationForm->add_listener([this, id](const std::string& key, const std::optional<SettingValue>& value) {
        if (!value) {
            return;
        }
        JSONObject params{{"item", id}};
        std::string command;
        if (key == "flag") {
            command = "inspect.library.flag";
            params.insert("flag", std::get_if<std::string>(&*value) != nullptr ? *std::get_if<std::string>(&*value) : std::string("none"));
        } else if (key == "stars") {
            command = "inspect.library.rate";
            params.insert("stars", std::get_if<int>(&*value) != nullptr ? *std::get_if<int>(&*value) : 0);
        } else if (key == "note") {
            command = "inspect.library.note";
            params.insert("note", std::get_if<std::string>(&*value) != nullptr ? *std::get_if<std::string>(&*value) : std::string());
        } else {
            return;
        }
        // After the form's own handling: the command rebuilds the form
        m_application.post([this, alive = std::weak_ptr<bool>(m_alive), command, params]() {
            if (!alive.expired()) {
                run(command, params);
            }
        });
    });
    m_annotationView = std::make_unique<FormView>(*m_annotationForm, panel_theme(m_theme));
    m_annotationView->set_text_metrics(&m_frame.text_metrics());
}
