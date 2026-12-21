//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     anonymize_views.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The views of MNE Anonymize.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "anonymize_views.h"

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <map>
#include <string>
#include <vector>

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

constexpr double kPad = 24.0;

/** @return @p text cut to @p width with an ellipsis. */
std::string elide(const TextMetrics& metrics, const Font& font, const std::string& text, double width)
{
    if (width <= 0.0) {
        return {};
    }
    if (metrics.advance(font, text) <= width) {
        return text;
    }
    std::string cut = text;
    while (!cut.empty() && metrics.advance(font, cut + "\xE2\x80\xA6") > width) {
        // Drop a whole UTF-8 character
        do {
            cut.pop_back();
        } while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80);
        if (!cut.empty() && static_cast<unsigned char>(cut.back()) >= 0xC0) {
            cut.pop_back();
        }
    }
    return cut + "\xE2\x80\xA6";
}

/** @return A size in bytes as kB, MB or GB. */
std::string bytes_text(std::uint64_t bytes)
{
    const auto value = static_cast<double>(bytes);
    if (value >= 1e9) {
        return std::format("{:.2f} GB", value / 1e9);
    }
    if (value >= 1e6) {
        return std::format("{:.1f} MB", value / 1e6);
    }
    if (value >= 1e3) {
        return std::format("{:.0f} kB", value / 1e3);
    }
    return std::format("{} bytes", bytes);
}

/** @return The folder of a file, shortened to its last two parts ("…/sample/MEG"). */
std::string short_folder(const std::string& file)
{
    const std::filesystem::path folder = path_from_utf8(file).parent_path();
    std::vector<std::string> parts;
    for (const auto& part : folder.relative_path()) {
        parts.push_back(utf8_from_path(part));
    }
    if (parts.size() <= 2) {
        return utf8_from_path(folder);
    }
    return "\xE2\x80\xA6/" + parts[parts.size() - 2] + "/" + parts.back();
}

/** A chip: rounded, tinted with the colour of its text. @return its width. */
double draw_chip(Canvas& canvas, const TextMetrics& metrics, const Theme& t, double right, double y, const std::string& text, Color color, Color fill)
{
    const Font font = t.font(t.small_font_size, true);
    const double width = metrics.advance(font, text) + 20.0;
    const Rect rect{right - width, y, width, 22.0};
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(fill));
    canvas.draw_rounded_rect(rect, 11.0, 11.0);
    canvas.set_font(font);
    canvas.set_pen(color);
    canvas.draw_text(rect, Align::Center, text);
    return width;
}

/** @return The text and colours of a file's state chip. */
std::tuple<std::string, Color, Color> state_chip(const Theme& t, const AnonymizeSession::File& file)
{
    const std::string state = file.state();
    if (state == "written") {
        return {"Written", t.positive, with_alpha(t.positive, 34)};
    }
    if (state == "failed") {
        return {"Failed", t.negative, with_alpha(t.negative, 30)};
    }
    const int changed = file.preview.changed();
    return {std::format("{} field{} change", changed, changed == 1 ? "" : "s"), t.accent_foreground, t.accent_subtle};
}

/** @return Why a field that identifies stays as it is, by an option or by default; empty for a value already safe. */
std::string kept_reason(const AnonymizeField& field)
{
    // What is written anyway
    if (field.before == "mne_anonymize" || field.before == "unknown" || (field.id == "subject.his_id" && field.before == "0")) {
        return {};
    }
    if (field.id.starts_with("mne.")) {
        return "kept (Keep the MNE environment on)";
    }
    if (field.id == "subject.his_id") {
        return "kept (Keep the hospital ID on)";
    }
    if (field.id == "subject.sex") {
        return "kept (Keep the sex on)";
    }
    if (field.id == "subject.hand") {
        return "kept (Keep the handedness on)";
    }
    if (field.id == "source_space.subject") {
        return "kept: the folder of the FreeSurfer subject";
    }
    if (field.id == "file.references") {
        return "kept: the other parts are not written with it";
    }
    return {};
}

Color severity_color(const Theme& t, const std::string& severity)
{
    if (severity == "error") {
        return t.negative;
    }
    if (severity == "warning") {
        return t.warning;
    }
    return t.info;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

AnonymizeFigure::AnonymizeFigure(const AnonymizeSession& session)
: m_session(session)
, m_theme(Theme::light(ThemeAccent::Violet))
{
}

//=============================================================================================================

void AnonymizeFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    changed();
}

//=============================================================================================================

void AnonymizeFigure::refresh()
{
    changed(Change::Bounds);
}

//=============================================================================================================

Rect AnonymizeFigure::bounds() const
{
    return {0.0, 0.0, m_width, std::max(m_height, m_contentHeight)};
}

//=============================================================================================================

bool AnonymizeFigure::zoomable() const
{
    // Text laid out to the width of the view, scrolled when it is taller
    return false;
}

//=============================================================================================================

void AnonymizeFigure::set_content_height(double height) const
{
    // The host scrolls a figure taller than the view
    if (std::abs(height - m_contentHeight) > 0.5) {
        m_contentHeight = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

void AnonymizeFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

void AnonymizeFieldsFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    const Theme& t = m_theme;
    canvas.set_antialiasing(true);
    canvas.fill_rect(Rect{0.0, 0.0, m_width, std::max(m_height, m_contentHeight)}, Brush::solid(t.surface));
    const AnonymizeSession::File* file = m_session.file(m_session.selected());
    const double width = m_width - 2.0 * kPad;
    if (file == nullptr) {
        // What the view will show
        const double cx = m_width / 2.0;
        const double cy = std::max(140.0, m_height / 2.0 - 40.0);
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(t.accent_subtle));
        canvas.draw_ellipse(Point{cx, cy - 40.0}, 34.0, 34.0);
        draw_icon(canvas, Icon::Lock, Rect{cx - 18.0, cy - 58.0, 36.0, 36.0}, t.accent_foreground, 2.2);
        canvas.set_font(t.font(t.title_font_size + 2.0, true));
        canvas.set_pen(t.text);
        canvas.draw_text(Rect{kPad, cy + 8.0, width, 28.0}, Align::Center, "No file open");
        canvas.set_font(t.font(t.font_size));
        canvas.set_pen(t.muted_text);
        canvas.draw_text(Rect{kPad, cy + 40.0, width, 22.0}, Align::Center, "Open FIFF files (Ctrl+O) to see the personal information they hold");
        canvas.draw_text(Rect{kPad, cy + 62.0, width, 22.0}, Align::Center, "and what MNE Anonymize writes in its place.");
        set_content_height(0.0);
        return;
    }

    // The file: name, folder, size, version, output and state
    double y = 20.0;
    const Rect card{kPad, y, width, 104.0};
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.set_brush(Brush::solid(t.surface_sunken));
    canvas.draw_rounded_rect(card, t.corner_radius, t.corner_radius);
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(t.accent_subtle));
    canvas.draw_ellipse(Point{card.x + 36.0, card.y + 36.0}, 20.0, 20.0);
    draw_icon(canvas, Icon::Notes, Rect{card.x + 25.0, card.y + 25.0, 22.0, 22.0}, t.accent_foreground, 1.8);
    const auto [chipText, chipColor, chipFill] = state_chip(t, *file);
    const double chipWidth = draw_chip(canvas, metrics, t, card.x + card.width - 16.0, card.y + 16.0, chipText, chipColor, chipFill);
    const double textLeft = card.x + 68.0;
    const double textWidth = card.width - 68.0 - chipWidth - 28.0;
    const Font titleFont = t.font(t.title_font_size + 2.0, true);
    canvas.set_font(titleFont);
    canvas.set_pen(t.text);
    canvas.draw_text(Rect{textLeft, card.y + 14.0, textWidth, 26.0}, Align::Left | Align::VCenter, elide(metrics, titleFont, file->name, textWidth));
    const Font small = t.font(t.small_font_size);
    canvas.set_font(small);
    canvas.set_pen(t.muted_text);
    const std::string folder = short_folder(file->path);
    const std::string facts = std::format("{} \xC2\xB7 FIFF {:.1f} \xC2\xB7 {}", bytes_text(file->bytes), file->preview.fiff_version, folder);
    canvas.draw_text(Rect{textLeft, card.y + 42.0, card.width - 84.0, 18.0}, Align::Left | Align::VCenter, elide(metrics, small, facts, card.width - 84.0));
    const bool written = !file->output.empty();
    const std::string target = written ? file->output : m_session.output_of(file->path);
    const Font mono = t.mono_font(t.small_font_size);
    canvas.set_font(t.font(t.small_font_size, true));
    canvas.set_pen(written ? t.positive : t.accent_foreground);
    const std::string arrowLabel = written ? "Written to" : "Writes";
    const double arrowWidth = metrics.advance(t.font(t.small_font_size, true), arrowLabel) + 10.0;
    canvas.draw_text(Rect{textLeft, card.y + 66.0, arrowWidth, 20.0}, Align::Left | Align::VCenter, arrowLabel);
    canvas.set_font(mono);
    canvas.set_pen(t.text);
    const std::string targetText = target == file->path ? std::string("over the input file") : utf8_from_path(path_from_utf8(target).filename());
    canvas.draw_text(Rect{textLeft + arrowWidth, card.y + 66.0, card.width - 84.0 - arrowWidth, 20.0}, Align::Left | Align::VCenter,
                     elide(metrics, mono, targetText, card.width - 84.0 - arrowWidth));
    y = card.y + card.height + 16.0;

    // MRI data cannot be anonymized here
    if (file->preview.mri) {
        const Rect banner{kPad, y, width, 44.0};
        canvas.set_pen(Pen{with_alpha(t.alarm_medium, 140), 1.0});
        canvas.set_brush(Brush::solid(with_alpha(t.alarm_medium, 30)));
        canvas.draw_rounded_rect(banner, t.radius_medium, t.radius_medium);
        draw_icon(canvas, Icon::AlertTriangle, Rect{banner.x + 12.0, banner.y + 12.0, 20.0, 20.0}, t.warning, 1.8);
        canvas.set_font(t.font(t.font_size, true));
        canvas.set_pen(t.text);
        canvas.draw_text(Rect{banner.x + 42.0, banner.y, banner.width - 54.0, banner.height}, Align::Left | Align::VCenter,
                         elide(metrics, t.font(t.font_size, true), "The file holds MRI data: a face can be reconstructed from it, and MNE Anonymize does not change it.", banner.width - 54.0));
        y += banner.height + 16.0;
    }

    // The fields, by group: as in the file, and as written
    const double labelWidth = std::clamp(width * 0.27, 150.0, 260.0);
    const double arrow = 30.0;
    const double valueWidth = (width - labelWidth - arrow) / 2.0;
    const double beforeLeft = kPad + labelWidth;
    const double afterLeft = beforeLeft + valueWidth + arrow;
    const Font caption = t.font(t.caption_font_size, true);
    canvas.set_font(caption);
    canvas.set_pen(t.subtle_text);
    canvas.draw_text(Rect{kPad, y, labelWidth, 18.0}, Align::Left | Align::VCenter, "FIELD");
    canvas.draw_text(Rect{beforeLeft, y, valueWidth, 18.0}, Align::Left | Align::VCenter, "IN THE FILE");
    canvas.draw_text(Rect{afterLeft, y, valueWidth, 18.0}, Align::Left | Align::VCenter, "WRITTEN");
    y += 24.0;

    const std::vector<AnonymizeField>& fields = file->preview.fields;
    const Font body = t.font(t.font_size);
    const Font bold = t.font(t.font_size, true);
    std::string group;
    for (const AnonymizeField& field : fields) {
        if (field.group != group) {
            group = field.group;
            const auto members = std::ranges::count(fields, group, &AnonymizeField::group);
            const auto changing = std::ranges::count_if(fields, [&group](const AnonymizeField& f) { return f.group == group && f.changed > 0; });
            y += 8.0;
            canvas.set_font(caption);
            canvas.set_pen(t.accent_foreground);
            std::string heading = group;
            std::ranges::transform(heading, heading.begin(), [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });
            canvas.draw_text(Rect{kPad, y, width, 20.0}, Align::Left | Align::VCenter, heading);
            canvas.set_pen(t.subtle_text);
            canvas.set_font(t.font(t.caption_font_size));
            canvas.draw_text(Rect{kPad, y, width, 20.0}, Align::Right | Align::VCenter, std::format("{} of {} replaced", changing, members));
            y += 24.0;
            canvas.set_pen(Pen{t.separator, 1.0});
            canvas.draw_line(Point{kPad, y}, Point{kPad + width, y});
        }
        const double rowHeight = 36.0;
        const bool changes = field.changed > 0;
        // Label, with the number of tags when there are several
        canvas.set_font(body);
        canvas.set_pen(t.text);
        std::string label = field.label;
        if (field.count > 1) {
            label += std::format("  \xC3\x97{}", field.count);
        }
        canvas.draw_text(Rect{kPad, y, labelWidth - 12.0, rowHeight}, Align::Left | Align::VCenter, elide(metrics, body, label, labelWidth - 12.0));
        // As in the file: struck through when it is replaced
        const std::string before = field.before.empty() ? std::string("(empty)") : field.before;
        const std::string beforeText = elide(metrics, body, before, valueWidth - 8.0);
        canvas.set_font(body);
        canvas.set_pen(changes ? t.muted_text : t.text);
        canvas.draw_text(Rect{beforeLeft, y, valueWidth - 8.0, rowHeight}, Align::Left | Align::VCenter, beforeText);
        if (changes) {
            const double strike = std::min(metrics.advance(body, beforeText), valueWidth - 8.0);
            canvas.set_pen(Pen{with_alpha(t.negative, 170), 1.4});
            canvas.draw_line(Point{beforeLeft, y + rowHeight / 2.0 + 1.0}, Point{beforeLeft + strike, y + rowHeight / 2.0 + 1.0});
            draw_icon(canvas, Icon::ChevronRight, Rect{beforeLeft + valueWidth + 4.0, y + 10.0, 16.0, 16.0}, t.accent_foreground, 2.0);
            // As written: a tinted pill
            const std::string after = field.after.empty() ? std::string("(empty)") : field.after;
            const std::string afterText = elide(metrics, bold, after, valueWidth - 20.0);
            const double pill = std::min(metrics.advance(bold, afterText) + 18.0, valueWidth);
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.accent_subtle));
            canvas.draw_rounded_rect(Rect{afterLeft - 9.0, y + 6.0, pill, rowHeight - 12.0}, t.radius_small, t.radius_small);
            canvas.set_font(bold);
            canvas.set_pen(t.accent_foreground);
            canvas.draw_text(Rect{afterLeft, y, valueWidth - 10.0, rowHeight}, Align::Left | Align::VCenter, afterText);
        } else {
            // A value that identifies and is kept by an option is a warning, not a check
            const std::string kept = kept_reason(field);
            draw_icon(canvas, kept.empty() ? Icon::Check : Icon::AlertTriangle, Rect{beforeLeft + valueWidth + 6.0, y + 11.0, 14.0, 14.0}, kept.empty() ? t.subtle_text : t.warning, 1.6);
            canvas.set_font(t.font(t.small_font_size));
            canvas.set_pen(kept.empty() ? t.subtle_text : t.warning);
            canvas.draw_text(Rect{afterLeft, y, valueWidth, rowHeight}, Align::Left | Align::VCenter, elide(metrics, t.font(t.small_font_size), kept.empty() ? std::string("unchanged") : kept, valueWidth));
        }
        y += rowHeight;
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line(Point{kPad, y}, Point{kPad + width, y});
    }

    // What the file does not hold
    std::string absent;
    for (const AnonymizeField& known : anonymize_field_catalogue()) {
        if (std::ranges::find(fields, known.id, &AnonymizeField::id) == fields.end() && known.id != "measurement.other_dates") {
            absent += (absent.empty() ? "" : ", ") + known.label;
        }
    }
    y += 18.0;
    if (!absent.empty()) {
        canvas.set_font(caption);
        canvas.set_pen(t.subtle_text);
        canvas.draw_text(Rect{kPad, y, width, 18.0}, Align::Left | Align::VCenter, "NOT IN THIS FILE");
        y += 22.0;
        canvas.set_font(t.font(t.small_font_size));
        canvas.set_pen(t.muted_text);
        // Broken into lines at commas
        std::string line;
        std::size_t start = 0;
        while (start < absent.size()) {
            std::size_t end = absent.find(", ", start);
            const std::string word = absent.substr(start, end == std::string::npos ? std::string::npos : end - start + 1);
            std::string candidate = line;
            if (!candidate.empty()) {
                candidate += ' ';
            }
            candidate += word;
            if (!line.empty() && metrics.advance(t.font(t.small_font_size), candidate) > width) {
                canvas.draw_text(Rect{kPad, y, width, 18.0}, Align::Left | Align::VCenter, line);
                y += 18.0;
                line = word;
            } else {
                line = candidate;
            }
            start = end == std::string::npos ? absent.size() : end + 2;
        }
        if (!line.empty()) {
            canvas.draw_text(Rect{kPad, y, width, 18.0}, Align::Left | Align::VCenter, line);
            y += 18.0;
        }
    }
    set_content_height(y + 24.0);
}

//=============================================================================================================

void AnonymizeFilesFigure::set_click_handler(std::function<void(const std::string& id)> clicked)
{
    m_clicked = std::move(clicked);
}

//=============================================================================================================

bool AnonymizeFilesFigure::press(Point point, Modifier /*modifiers*/)
{
    for (const auto& [rect, id] : m_rows) {
        if (rect.contains(point) && m_clicked) {
            m_clicked(id);
            return true;
        }
    }
    return false;
}

//=============================================================================================================

void AnonymizeFilesFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    const Theme& t = m_theme;
    canvas.set_antialiasing(true);
    canvas.fill_rect(Rect{0.0, 0.0, m_width, std::max(m_height, m_contentHeight)}, Brush::solid(t.surface));
    m_rows.clear();
    constexpr double kSide = 12.0;
    const double width = m_width - 2.0 * kSide;
    double y = 12.0;
    const Font name = t.font(t.font_size, true);
    const Font small = t.font(t.small_font_size);
    for (const AnonymizeSession::File& file : m_session.files()) {
        const Rect row{kSide, y, width, 62.0};
        m_rows.emplace_back(row, file.id);
        const bool selected = file.id == m_session.selected();
        if (selected) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.selection));
            canvas.draw_rounded_rect(row, t.radius_medium, t.radius_medium);
            canvas.set_brush(Brush::solid(t.accent));
            canvas.draw_rounded_rect(Rect{row.x, row.y + 10.0, 3.0, row.height - 20.0}, 1.5, 1.5);
        }
        const std::string state = file.state();
        const Color tint = state == "written" ? t.positive : (state == "failed" ? t.negative : t.accent_foreground);
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(tint, 28)));
        canvas.draw_rounded_rect(Rect{row.x + 12.0, row.y + 13.0, 36.0, 36.0}, t.radius_medium, t.radius_medium);
        draw_icon(canvas, state == "written" ? Icon::CheckCircle : (state == "failed" ? Icon::AlertOctagon : Icon::Notes), Rect{row.x + 21.0, row.y + 22.0, 18.0, 18.0}, tint, 1.8);
        const double textLeft = row.x + 60.0;
        const double textWidth = row.width - 70.0;
        canvas.set_font(name);
        canvas.set_pen(t.text);
        canvas.draw_text(Rect{textLeft, row.y + 10.0, textWidth, 22.0}, Align::Left | Align::VCenter, elide(metrics, name, file.name, textWidth));
        canvas.set_font(small);
        canvas.set_pen(t.muted_text);
        const auto [chipText, chipColor, chipFill] = state_chip(t, file);
        const std::string facts = std::format("{} \xC2\xB7 {}", bytes_text(file.bytes), chipText);
        canvas.draw_text(Rect{textLeft, row.y + 32.0, textWidth, 20.0}, Align::Left | Align::VCenter, elide(metrics, small, facts, textWidth));
        y += row.height + 6.0;
    }
    if (m_session.files().empty()) {
        canvas.set_font(small);
        canvas.set_pen(t.muted_text);
        canvas.draw_text(Rect{kSide, y + 8.0, width, 20.0}, Align::Center, "No files open");
        y += 36.0;
    }
    canvas.set_font(t.font(t.caption_font_size));
    canvas.set_pen(t.subtle_text);
    canvas.draw_text(Rect{kSide, y + 6.0, width, 18.0}, Align::Center, "Ctrl+O opens FIFF files");
    set_content_height(y + 36.0);
}

//=============================================================================================================

void AnonymizeLogFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    const Theme& t = m_theme;
    canvas.set_antialiasing(true);
    canvas.fill_rect(Rect{0.0, 0.0, m_width, std::max(m_height, m_contentHeight)}, Brush::solid(t.surface));
    constexpr double kSide = 16.0;
    const double width = m_width - 2.0 * kSide;
    const Font mono = t.mono_font(t.small_font_size);
    const Font small = t.font(t.small_font_size);
    double y = 10.0;
    const std::vector<AnonymizeLogEntry>& log = m_session.log();
    for (auto it = log.rbegin(); it != log.rend(); ++it) {
        const Color color = severity_color(t, it->severity);
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(color));
        canvas.draw_ellipse(Point{kSide + 4.0, y + 11.0}, 3.5, 3.5);
        const std::string file = it->file.empty() ? std::string() : utf8_from_path(path_from_utf8(it->file).filename());
        const double fileWidth = file.empty() ? 0.0 : std::min(metrics.advance(small, file) + 12.0, width * 0.3);
        canvas.set_font(mono);
        canvas.set_pen(it->severity == "info" ? t.text : color);
        canvas.draw_text(Rect{kSide + 16.0, y, width - 16.0 - fileWidth, 22.0}, Align::Left | Align::VCenter, elide(metrics, mono, it->text, width - 16.0 - fileWidth));
        if (!file.empty()) {
            canvas.set_font(small);
            canvas.set_pen(t.subtle_text);
            canvas.draw_text(Rect{kSide + width - fileWidth, y, fileWidth, 22.0}, Align::Right | Align::VCenter, elide(metrics, small, file, fileWidth - 4.0));
        }
        y += 24.0;
    }
    if (log.empty()) {
        canvas.set_font(small);
        canvas.set_pen(t.muted_text);
        canvas.draw_text(Rect{kSide, y, width, 22.0}, Align::Left | Align::VCenter, "Nothing logged yet: files opened and written, warnings and errors appear here.");
        y += 24.0;
    }
    set_content_height(y + 10.0);
}
