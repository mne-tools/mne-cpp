//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_views.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The MRI viewer, the evoked responses, the cookbook and the file structure of MNE Analyze.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_views.h"

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <set>
#include <tuple>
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

constexpr std::array<AnalyzeMriPlanes::Plane, 3> kPlanes = {AnalyzeMriPlanes::Plane::Axial, AnalyzeMriPlanes::Plane::Coronal, AnalyzeMriPlanes::Plane::Sagittal};

/** The directions at the left, right, top and bottom edge of a plane's image. */
std::array<const char*, 4> edges(AnalyzeMriPlanes::Plane plane)
{
    switch (plane) {
        case AnalyzeMriPlanes::Plane::Axial:
            return {"L", "R", "A", "P"};
        case AnalyzeMriPlanes::Plane::Coronal:
            return {"L", "R", "S", "I"};
        case AnalyzeMriPlanes::Plane::Sagittal:
            return {"A", "P", "S", "I"};
    }
    return {"", "", "", ""};
}

/** @return @p text broken into lines no wider than @p width at spaces. */
std::vector<std::string> wrap_text(const std::string& text, const TextMetrics& metrics, const Font& font, double width)
{
    std::vector<std::string> lines;
    std::string line;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find(' ', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string word = text.substr(start, end - start);
        const std::string candidate = line.empty() ? word : line + " " + word;
        if (!line.empty() && metrics.advance(font, candidate) > width) {
            lines.push_back(line);
            line = word;
        } else {
            line = candidate;
        }
        start = end + 1;
    }
    if (!line.empty()) {
        lines.push_back(line);
    }
    return lines;
}

/** @return A code reference such as "mne.minimum_norm.make_inverse_operator" broken into lines no wider than @p width
 *  after its dots and underscores, never cut. */
std::vector<std::string> wrap_code(const std::string& code, const TextMetrics& metrics, const Font& font, double width)
{
    std::vector<std::string> lines;
    std::string rest = code;
    while (!rest.empty() && metrics.advance(font, rest) > width) {
        // The longest head that fits and ends after a dot or an underscore, else as many characters as fit
        std::size_t cut = 0;
        std::size_t fits = 0;
        for (std::size_t i = 1; i <= rest.size(); ++i) {
            if (metrics.advance(font, rest.substr(0, i)) > width) {
                break;
            }
            fits = i;
            if (rest[i - 1] == '.' || rest[i - 1] == '_') {
                cut = i;
            }
        }
        cut = cut > 0 ? cut : std::max<std::size_t>(fits, 1);
        lines.push_back(rest.substr(0, cut));
        rest.erase(0, cut);
    }
    if (!rest.empty()) {
        lines.push_back(rest);
    }
    return lines;
}

/** Draws @p lines from @p y down with @p spacing between their tops; @return the y below them. */
double draw_lines(Canvas& canvas, const std::vector<std::string>& lines, double x, double y, double width, double spacing)
{
    for (const std::string& line : lines) {
        canvas.draw_text(Rect{x, y, width, spacing}, Align::Left | Align::VCenter, line);
        y += spacing;
    }
    return y;
}

/** Tree nodes of a file's structure shown at first: two levels open. */
void add_nodes(const AnalyzeTreeNode& node, int parent, int depth, std::vector<ItemTree::Item>& items)
{
    ItemTree::Item item;
    item.id = static_cast<int>(items.size());
    item.parent = parent;
    item.text = node.detail.empty() ? node.text : node.text + "    " + node.detail;
    item.expanded = depth < 2;
    items.push_back(item);
    const int id = item.id;
    // Very long lists stay readable: the first ones and a count of the rest
    constexpr std::size_t kShown = 400;
    for (std::size_t i = 0; i < node.children.size() && i < kShown; ++i) {
        add_nodes(node.children[i], id, depth + 1, items);
    }
    if (node.children.size() > kShown) {
        items.push_back(ItemTree::Item{static_cast<int>(items.size()), std::format("\xE2\x80\xA6 {} more", node.children.size() - kShown), id, false});
    }
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

AnalyzeMriFigure::AnalyzeMriFigure(AnalyzeSession& session)
: m_session(session)
, m_theme(Theme::light(ThemeAccent::Magenta))
{
}

//=============================================================================================================

void AnalyzeMriFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    changed();
}

//=============================================================================================================

void AnalyzeMriFigure::set_click_handler(std::function<void(const Eigen::Vector3d& point)> clicked)
{
    m_clicked = std::move(clicked);
}

//=============================================================================================================

void AnalyzeMriFigure::refresh()
{
    const std::shared_ptr<const MRIVolume> volume = m_session.mri();
    if (!volume) {
        m_planes.reset();
        m_images = {};
        changed();
        return;
    }
    if (!m_planes || m_planes->volume() != volume) {
        m_planes = std::make_unique<AnalyzeMriPlanes>(volume);
        m_imagedAt = {1e9, 1e9, 1e9};
    }
    const std::array<double, 3>& at = m_session.view().crosshair;
    if (at != m_imagedAt && m_planes->valid()) {
        m_imagedAt = at;
        const Eigen::Vector3d point(at[0], at[1], at[2]);
        for (std::size_t i = 0; i < kPlanes.size(); ++i) {
            const AnalyzeMriPlanes::Slice slice = m_planes->sample(kPlanes.at(i), point, 256);
            auto image = std::make_shared<Image>(Image::transparent(slice.size, slice.size));
            for (int y = 0; y < slice.size; ++y) {
                for (int x = 0; x < slice.size; ++x) {
                    const std::uint8_t g = slice.grey[static_cast<std::size_t>(y) * static_cast<std::size_t>(slice.size) + static_cast<std::size_t>(x)];
                    image->set_pixel(x, y, Color{g, g, g, 255});
                }
            }
            m_images.at(i) = std::move(image);
        }
    }
    cut_overlays();
    changed();
}

//=============================================================================================================

void AnalyzeMriFigure::cut_overlays()
{
    m_contours.clear();
    for (auto& plane : m_sources) {
        plane.clear();
    }
    for (auto& plane : m_points) {
        plane.clear();
    }
    for (auto& plane : m_dipoles) {
        plane.clear();
    }
    // On a morph's MRI nothing of the subject it came from is cut (D45)
    if (!m_planes || !m_planes->valid() || m_session.morph_shown()) {
        return;
    }
    const AnalyzeViewState& view = m_session.view();
    const auto shown = [&view](const char* layer) {
        const auto found = view.layers.find(layer);
        return found != view.layers.end() && found->second;
    };
    const Eigen::Vector3d point(view.crosshair[0], view.crosshair[1], view.crosshair[2]);
    if (shown("bem")) {
        // The newest surface of each kind of every BEM file opened; they lie in MRI surface RAS as the planes do
        std::vector<int> done;
        for (auto file = m_session.files().rbegin(); file != m_session.files().rend(); ++file) {
            const AnalyzeFileContent& content = *file->content;
            if ((content.kind != AnalyzeFileKind::Bem && content.kind != AnalyzeFileKind::BemSolution) || !content.bem) {
                continue;
            }
            for (const BEMSurface& surface : *content.bem) {
                if (surface.coord_frame != FIFFV_COORD_MRI || std::ranges::find(done, surface.id) != done.end()) {
                    continue;
                }
                done.push_back(surface.id);
                Contour contour;
                contour.name = surface.id == FIFFV_BEM_SURF_ID_HEAD ? "scalp" : (surface.id == FIFFV_BEM_SURF_ID_SKULL ? "outer skull" : "inner skull");
                contour.color = surface.id == FIFFV_BEM_SURF_ID_HEAD ? Color{232, 111, 184} : (surface.id == FIFFV_BEM_SURF_ID_SKULL ? Color{130, 225, 150} : Color{92, 200, 255});
                for (std::size_t i = 0; i < kPlanes.size(); ++i) {
                    contour.segments.at(i) = analyze_plane_contour(*m_planes, kPlanes.at(i), point, surface.rr, surface.itris);
                }
                m_contours.push_back(std::move(contour));
            }
        }
    }
    // The scalp of the coregistration in its step, unless a BEM file brought one
    const AnalyzeCoregistration& coreg = m_session.coregistration();
    const bool alignment = m_session.step() == "alignment" && coreg.active();
    if (alignment && coreg.head && std::ranges::none_of(m_contours, [](const Contour& c) { return c.name == "scalp"; })) {
        Contour contour;
        contour.name = "scalp";
        contour.color = Color{232, 111, 184};
        for (std::size_t i = 0; i < kPlanes.size(); ++i) {
            contour.segments.at(i) = analyze_plane_contour(*m_planes, kPlanes.at(i), point, coreg.head->rr, coreg.head->itris);
        }
        m_contours.push_back(std::move(contour));
    }
    if (!m_contours.empty()) {
        // Outermost first, so the inner surfaces are drawn over it
        std::ranges::sort(m_contours, [](const Contour& a, const Contour& b) {
            const auto rank = [](const std::string& name) {
                return name == "scalp" ? 0 : (name == "outer skull" ? 1 : 2);
            };
            return rank(a.name) < rank(b.name);
        });
    }
    if (coreg.active() && shown("digitizer")) {
        // The points where the coregistration puts them in the MRI, within 4 mm of each plane
        const auto add = [&](const Eigen::Vector3d& r, Color color, double radius, bool fiducial) {
            for (std::size_t i = 0; i < kPlanes.size(); ++i) {
                const int axis = kPlanes.at(i) == AnalyzeMriPlanes::Plane::Axial ? 2 : (kPlanes.at(i) == AnalyzeMriPlanes::Plane::Coronal ? 1 : 0);
                if (std::abs(r[axis] - point[axis]) <= 0.004) {
                    m_points.at(i).push_back(PointMark{m_planes->image_position(kPlanes.at(i), r), color, radius, fiducial});
                }
            }
        };
        for (const HeadPoint& p : coreg.fit->points()) {
            const bool fiducial = p.kind == HeadPointKind::Lpa || p.kind == HeadPointKind::Nasion || p.kind == HeadPointKind::Rpa;
            const std::array<std::uint8_t, 3> rgb = fiducial ? analyze_fiducial_color(p.kind) : analyze_distance_color(p.distance);
            add(p.mri, p.omitted ? Color{150, 150, 150, 200} : Color{rgb[0], rgb[1], rgb[2], 245}, fiducial ? 4.5 : 3.0, false);
        }
        if (coreg.mri_fiducials) {
            for (int f = 0; f < 3; ++f) {
                const std::array<std::uint8_t, 3> rgb = analyze_fiducial_color(f == 0 ? HeadPointKind::Lpa : (f == 1 ? HeadPointKind::Nasion : HeadPointKind::Rpa));
                add(coreg.mri_fiducials->row(f).transpose(), Color{rgb[0], rgb[1], rgb[2], 255}, 6.5, true);
            }
        }
    }
    // The dipoles within 3 mm of each plane, placed in the MRI by the session's transform: the selected one lies at the
    // crosshair, which analyze.dipoles.select moves there
    const AnalyzeDipoles* dipoles = m_session.dipoles();
    const std::optional<Transform> headToMri = m_session.head_to_mri();
    if (shown("dipoles") && dipoles != nullptr && headToMri && headToMri->from == FIFFV_COORD_HEAD && headToMri->to == FIFFV_COORD_MRI) {
        const Eigen::Matrix4d trans = headToMri->trans.cast<double>();
        for (int d = 0; d < dipoles->set.size(); ++d) {
            const ECD& ecd = dipoles->set[d];
            const Eigen::Vector3d r = (trans * ecd.rd.cast<double>().homogeneous()).head<3>();
            const Eigen::Vector3d moment = trans.topLeftCorner<3, 3>() * ecd.Q.cast<double>();
            for (std::size_t i = 0; i < kPlanes.size(); ++i) {
                const int axis = kPlanes.at(i) == AnalyzeMriPlanes::Plane::Axial ? 2 : (kPlanes.at(i) == AnalyzeMriPlanes::Plane::Coronal ? 1 : 0);
                if (std::abs(r[axis] - point[axis]) > 0.003) {
                    continue;
                }
                DipoleMark mark;
                mark.at = m_planes->image_position(kPlanes.at(i), r);
                if (moment.norm() > 0.0) {
                    // 12 mm along the moment, its part in the plane
                    Eigen::Vector3d inPlane = moment.normalized() * 0.012;
                    inPlane[axis] = 0.0;
                    mark.direction = m_planes->image_position(kPlanes.at(i), r + inPlane) - mark.at;
                }
                mark.color = DipoleObject::paletteColor(static_cast<std::size_t>(d));
                mark.selected = d == dipoles->selected;
                m_dipoles.at(i).push_back(mark);
            }
        }
        // The selected dipole is drawn last, over the others
        for (auto& plane : m_dipoles) {
            std::ranges::stable_partition(plane, [](const DipoleMark& mark) { return !mark.selected; });
        }
    }
    if (shown("source_space")) {
        if (const AnalyzeSession::File* spaces = m_session.latest(AnalyzeFileKind::SourceSpace); spaces != nullptr && spaces->content->source_spaces) {
            const SourceSpaces& src = *spaces->content->source_spaces;
            for (std::int32_t h = 0; h < src.size(); ++h) {
                const SourceSpaceHemisphere* hemi = src.hemisphereAt(h);
                if (hemi == nullptr || hemi->coord_frame != FIFFV_COORD_MRI) {
                    continue;
                }
                for (const VertexIndex vertex : hemi->vertno) {
                    const Eigen::Vector3d r = hemi->rr.row(vertex.value()).cast<double>().transpose();
                    for (std::size_t i = 0; i < kPlanes.size(); ++i) {
                        const int axis = kPlanes.at(i) == AnalyzeMriPlanes::Plane::Axial ? 2 : (kPlanes.at(i) == AnalyzeMriPlanes::Plane::Coronal ? 1 : 0);
                        if (std::abs(r[axis] - point[axis]) <= 0.0015) {
                            m_sources.at(i).push_back(m_planes->image_position(kPlanes.at(i), r));
                        }
                    }
                }
            }
        }
    }
}

//=============================================================================================================

bool AnalyzeMriFigure::has_legend() const
{
    const auto any = [](const auto& planes) {
        return std::ranges::any_of(planes, [](const auto& plane) { return !plane.empty(); });
    };
    return !m_contours.empty() || any(m_sources) || any(m_points) || any(m_dipoles);
}

//=============================================================================================================

Rect AnalyzeMriFigure::bounds() const
{
    return {0.0, 0.0, m_width, m_height};
}

//=============================================================================================================

void AnalyzeMriFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

std::array<Rect, 3> AnalyzeMriFigure::layout() const
{
    // Three squares in a row when the tile is wide, else two by two with the readout of the crosshair
    constexpr double kGap = 8.0;
    // The footer holds the readout, and the legend of the BEM and the sources below it
    const double kFooter = has_legend() ? 46.0 : 26.0;
    const double width = m_width - 2.0 * kGap;
    const double height = m_height - kFooter - 2.0 * kGap;
    const double row = std::min((width - 2.0 * kGap) / 3.0, height);
    // Two by two squares need no footer: the readout is the fourth
    const double grid = std::min((width - kGap) / 2.0, (m_height - 3.0 * kGap) / 2.0);
    std::array<Rect, 3> rects;
    if (row >= grid) {
        const double left = kGap + (width - 3.0 * row - 2.0 * kGap) / 2.0;
        for (std::size_t i = 0; i < 3; ++i) {
            rects.at(i) = Rect{left + static_cast<double>(i) * (row + kGap), kGap + (height - row) / 2.0, row, row};
        }
    } else {
        const double left = kGap + (width - 2.0 * grid - kGap) / 2.0;
        // The readout of the crosshair takes the fourth square
        rects[0] = Rect{left, kGap, grid, grid};
        rects[1] = Rect{left + grid + kGap, kGap, grid, grid};
        rects[2] = Rect{left, kGap + grid + kGap, grid, grid};
    }
    return rects;
}

//=============================================================================================================

void AnalyzeMriFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const
{
    canvas.set_antialiasing(true);
    canvas.fill_rect(Rect{0.0, 0.0, m_width, m_height}, Brush::solid(m_theme.surface));
    const Font small = m_theme.font(m_theme.small_font_size, true);
    const Font caption = m_theme.mono_font(m_theme.caption_font_size);
    m_rects = layout();
    if (!m_planes || !m_planes->valid()) {
        ChromePainter(canvas, m_theme, metrics).empty_state(Rect{0.0, 0.0, m_width, m_height}, Icon::Image, "No MRI", "Open a subject (its mri/T1.mgz) or an MRI volume");
        return;
    }
    const std::array<double, 3>& at = m_session.view().crosshair;
    const Eigen::Vector3d point(at[0], at[1], at[2]);
    const Color crosshair = m_theme.ice;
    for (std::size_t i = 0; i < kPlanes.size(); ++i) {
        const Rect& r = m_rects.at(i);
        canvas.save();
        canvas.set_pen(Pen{m_theme.border, 1.0});
        canvas.set_brush(Brush::solid(Color{6, 6, 8}));
        canvas.draw_rounded_rect(r, m_theme.radius_medium, m_theme.radius_medium);
        canvas.clip_rect(r.adjusted(1.0, 1.0, -1.0, -1.0));
        if (m_images.at(i)) {
            canvas.draw_image(r, m_images.at(i), true);
        }
        // The BEM surfaces where they cut the plane, and the sources near it
        for (const Contour& contour : m_contours) {
            canvas.set_pen(Pen{with_alpha(contour.color, 235), 1.4});
            for (const AnalyzeContourSegment& segment : contour.segments.at(i)) {
                canvas.draw_line(Point{r.x + segment.from.x() * r.width, r.y + segment.from.y() * r.height},
                                 Point{r.x + segment.to.x() * r.width, r.y + segment.to.y() * r.height});
            }
        }
        if (!m_sources.at(i).empty()) {
            canvas.set_pen(Pen());
            canvas.set_brush(Brush::solid(Color{255, 214, 92, 235}));
            for (const Eigen::Vector2d& source : m_sources.at(i)) {
                canvas.draw_ellipse(Point{r.x + source.x() * r.width, r.y + source.y() * r.height}, 1.7, 1.7);
            }
            canvas.set_brush(Brush());
        }
        // The digitized points with a dark rim, the MRI fiducials as rings
        for (const PointMark& mark : m_points.at(i)) {
            const Point center{r.x + mark.at.x() * r.width, r.y + mark.at.y() * r.height};
            if (mark.mri_fiducial) {
                canvas.set_brush(Brush());
                canvas.set_pen(Pen{mark.color, 2.0});
            } else {
                canvas.set_brush(Brush::solid(mark.color));
                canvas.set_pen(Pen{Color{20, 16, 24, 220}, 1.0});
            }
            canvas.draw_ellipse(center, mark.radius, mark.radius);
        }
        // The dipoles as arrows along their moment from where they lie, the selected one larger with a white rim
        for (const DipoleMark& mark : m_dipoles.at(i)) {
            const Point center{r.x + mark.at.x() * r.width, r.y + mark.at.y() * r.height};
            const Point tip{center.x + mark.direction.x() * r.width * (mark.selected ? 1.6 : 1.0), center.y + mark.direction.y() * r.height * (mark.selected ? 1.6 : 1.0)};
            if (mark.selected) {
                canvas.set_pen(Pen{Color{255, 255, 255, 235}, 5.0});
                canvas.draw_line(center, tip);
            }
            canvas.set_pen(Pen{mark.color, mark.selected ? 2.6 : 1.6});
            canvas.draw_line(center, tip);
            // The head of the arrow where the moment points
            const double dx = tip.x - center.x;
            const double dy = tip.y - center.y;
            const double length = std::hypot(dx, dy);
            if (length > 8.0) {
                const double ux = dx / length;
                const double uy = dy / length;
                const double size = mark.selected ? 6.0 : 4.0;
                canvas.draw_line(tip, Point{tip.x - size * ux + 0.6 * size * uy, tip.y - size * uy - 0.6 * size * ux});
                canvas.draw_line(tip, Point{tip.x - size * ux - 0.6 * size * uy, tip.y - size * uy + 0.6 * size * ux});
            }
            canvas.set_brush(Brush::solid(mark.color));
            canvas.set_pen(Pen{mark.selected ? Color{255, 255, 255} : Color{20, 16, 24, 220}, mark.selected ? 1.8 : 1.0});
            canvas.draw_ellipse(center, mark.selected ? 5.0 : 3.0, mark.selected ? 5.0 : 3.0);
        }
        canvas.set_brush(Brush());
        const Eigen::Vector2d uv = m_planes->image_position(kPlanes.at(i), point);
        const double x = r.x + uv.x() * r.width;
        const double y = r.y + uv.y() * r.height;
        // Crosshair: two hairlines with a gap at the point, and a ring around it
        canvas.set_pen(Pen{with_alpha(crosshair, 200), 1.0});
        constexpr double kGap = 7.0;
        canvas.draw_line(Point{r.x, y}, Point{x - kGap, y});
        canvas.draw_line(Point{x + kGap, y}, Point{r.right(), y});
        canvas.draw_line(Point{x, r.y}, Point{x, y - kGap});
        canvas.draw_line(Point{x, y + kGap}, Point{x, r.bottom()});
        canvas.set_brush(Brush());
        canvas.set_pen(Pen{m_theme.accent_hover, 1.6});
        canvas.draw_ellipse(Point{x, y}, 4.0, 4.0);
        // Name, the coordinate of the plane, and the directions at the edges
        const std::array<const char*, 4> sides = edges(kPlanes.at(i));
        canvas.set_font(small);
        canvas.set_pen(Color{235, 228, 238});
        const double through = kPlanes.at(i) == AnalyzeMriPlanes::Plane::Axial ? at[2] : (kPlanes.at(i) == AnalyzeMriPlanes::Plane::Coronal ? at[1] : at[0]);
        const char* axis = kPlanes.at(i) == AnalyzeMriPlanes::Plane::Axial ? "z" : (kPlanes.at(i) == AnalyzeMriPlanes::Plane::Coronal ? "y" : "x");
        const std::string name(AnalyzeMriPlanes::name(kPlanes.at(i)));
        canvas.draw_text(Rect{r.x + 10.0, r.y + 6.0, r.width - 20.0, 18.0}, Align::Left | Align::VCenter, name);
        // The coordinate of the plane where it fits beside the name; the readout has it in any case
        const std::string coordinate = std::format("{} = {:.1f} mm", axis, through * 1000.0);
        if (metrics.advance(small, name) + metrics.advance(caption, coordinate) + 32.0 < r.width) {
            canvas.set_font(caption);
            canvas.set_pen(Color{190, 180, 196});
            canvas.draw_text(Rect{r.x + 10.0, r.y + 6.0, r.width - 20.0, 18.0}, Align::Right | Align::VCenter, coordinate);
        }
        canvas.set_font(small);
        canvas.set_pen(with_alpha(crosshair, 230));
        canvas.draw_text(Rect{r.x + 6.0, r.y, 16.0, r.height}, Align::Left | Align::VCenter, sides[0]);
        canvas.draw_text(Rect{r.right() - 22.0, r.y, 16.0, r.height}, Align::Right | Align::VCenter, sides[1]);
        canvas.draw_text(Rect{r.x, r.y + 24.0, r.width, 16.0}, Align::HCenter | Align::Top, sides[2]);
        canvas.draw_text(Rect{r.x, r.bottom() - 20.0, r.width, 16.0}, Align::HCenter | Align::Bottom, sides[3]);
        canvas.restore();
    }
    // The crosshair in every frame it has: surface RAS, scanner RAS of the volume and its voxel
    std::vector<std::pair<std::string, std::string>> rows{
        {"MRI surface RAS (mm)", std::format("{:.1f}, {:.1f}, {:.1f}", at[0] * 1000.0, at[1] * 1000.0, at[2] * 1000.0)}};
    if (const std::optional<Eigen::Vector3i> voxel = m_planes->voxel_of(point)) {
        const Eigen::Vector4d scanner = m_planes->volume()->computeVox2Ras().cast<double>() * voxel->cast<double>().homogeneous();
        rows.emplace_back("Scanner RAS (mm)", std::format("{:.1f}, {:.1f}, {:.1f}", scanner.x() * 1000.0, scanner.y() * 1000.0, scanner.z() * 1000.0));
        rows.emplace_back("Voxel", std::format("{}, {}, {}", voxel->x(), voxel->y(), voxel->z()));
        if (const std::optional<std::uint8_t> grey = m_planes->grey_at(point)) {
            rows.emplace_back("Grey value", std::format("{}", *grey));
        }
    }
    const Rect& sagittal = m_rects[2];
    const Rect& coronal = m_rects[1];
    if (sagittal.y > coronal.y + 1.0) {
        // A card in the free square: the readout with each frame named
        const Rect card{coronal.x, sagittal.y, coronal.width, sagittal.height};
        canvas.set_pen(Pen{m_theme.border, 1.0});
        canvas.set_brush(Brush::solid(m_theme.surface_sunken));
        canvas.draw_rounded_rect(card, m_theme.radius_medium, m_theme.radius_medium);
        canvas.set_font(small);
        canvas.set_pen(m_theme.text);
        canvas.draw_text(Rect{card.x + 14.0, card.y + 10.0, card.width - 28.0, 20.0}, Align::Left | Align::VCenter, "Crosshair");
        double y = card.y + 38.0;
        double reserved = 0.0;
        if (has_legend()) {
            // As many rows as the legend below needs in the card's width
            const Font legendFont = m_theme.font(m_theme.caption_font_size);
            int lines = 1;
            double used = 0.0;
            std::vector<std::string> names;
            for (const Contour& contour : m_contours) {
                names.push_back(contour.name);
            }
            names.emplace_back("sources");
            names.emplace_back("point on the scalp");
            names.emplace_back("5 mm off");
            names.emplace_back("selected dipole");
            names.emplace_back("dipoles near the plane");
            for (const std::string& name : names) {
                const double w = 32.0 + metrics.advance(legendFont, name);
                if (used + w > card.width - 28.0 && used > 0.0) {
                    ++lines;
                    used = 0.0;
                }
                used += w;
            }
            reserved = 12.0 + 16.0 * lines;
        }
        for (const auto& [label, value] : rows) {
            if (y + 34.0 > card.bottom() - reserved) {
                break;
            }
            canvas.set_font(m_theme.font(m_theme.caption_font_size));
            canvas.set_pen(m_theme.muted_text);
            canvas.draw_text(Rect{card.x + 14.0, y, card.width - 28.0, 14.0}, Align::Left | Align::VCenter, label);
            // The value in a smaller type where the card is narrow
            Font valueFont = caption;
            while (valueFont.pixel_size > 8.0 && metrics.advance(valueFont, value) > card.width - 28.0) {
                valueFont = m_theme.mono_font(valueFont.pixel_size - 1.0);
            }
            canvas.set_font(valueFont);
            canvas.set_pen(m_theme.text);
            canvas.draw_text(Rect{card.x + 14.0, y + 15.0, card.width - 28.0, 16.0}, Align::Left | Align::VCenter, value);
            y += 38.0;
        }
    } else {
        // One line below the planes, as much of it as fits
        std::string text;
        for (const auto& [label, value] : rows) {
            std::string next = text.empty() ? std::string() : text + "   \xC2\xB7   ";
            next += label + " " + value;
            if (!text.empty() && metrics.advance(caption, next) > m_width - 16.0) {
                break;
            }
            text = std::move(next);
        }
        canvas.set_font(caption);
        canvas.set_pen(m_theme.muted_text);
        canvas.draw_text(Rect{8.0, m_height - (has_legend() ? 46.0 : 26.0), m_width - 16.0, 22.0}, Align::HCenter | Align::VCenter, text);
    }
    // What the lines and dots are: in the free square under the readout, else in the footer under it
    if (has_legend()) {
        const Font legendFont = m_theme.font(m_theme.caption_font_size);
        std::vector<std::pair<std::string, Color>> entries;
        for (const Contour& contour : m_contours) {
            entries.emplace_back(contour.name, contour.color);
        }
        if (!m_sources[0].empty() || !m_sources[1].empty() || !m_sources[2].empty()) {
            entries.emplace_back("sources", Color{255, 214, 92});
        }
        if (std::ranges::any_of(m_dipoles, [](const auto& plane) { return std::ranges::any_of(plane, &DipoleMark::selected); })) {
            entries.emplace_back("selected dipole", Color{255, 255, 255});
        }
        if (std::ranges::any_of(m_dipoles, [](const auto& plane) { return std::ranges::any_of(plane, [](const DipoleMark& mark) { return !mark.selected; }); })) {
            entries.emplace_back("dipoles near the plane", DipoleObject::paletteColor(0));
        }
        if (std::ranges::any_of(m_points, [](const auto& plane) { return !plane.empty(); })) {
            const std::array<std::uint8_t, 3> near = analyze_distance_color(0.0);
            const std::array<std::uint8_t, 3> far = analyze_distance_color(0.005);
            entries.emplace_back("point on the scalp", Color{near[0], near[1], near[2]});
            entries.emplace_back("5 mm off", Color{far[0], far[1], far[2]});
        }
        // Entries in rows that fit: under the readout in the free square, else centred in the footer
        const bool grid = m_rects[2].y > m_rects[1].y + 1.0;
        const double left = grid ? m_rects[1].x + 14.0 : 8.0;
        const double room = grid ? m_rects[1].width - 28.0 : m_width - 16.0;
        std::vector<std::vector<std::pair<std::string, Color>>> lines(1);
        std::vector<double> widths(1, 0.0);
        for (const auto& entry : entries) {
            const double w = 18.0 + metrics.advance(legendFont, entry.first) + 14.0;
            if (widths.back() + w > room && !lines.back().empty()) {
                lines.emplace_back();
                widths.push_back(0.0);
            }
            lines.back().push_back(entry);
            widths.back() += w;
        }
        canvas.set_font(legendFont);
        for (std::size_t line = 0; line < lines.size(); ++line) {
            const double y = grid ? m_rects[2].bottom() - 14.0 - 16.0 * static_cast<double>(lines.size() - 1 - line) : m_height - 14.0;
            double x = grid ? left : left + (room - widths[line]) / 2.0;
            for (const auto& [name, color] : lines[line]) {
                if (name == "selected dipole" || name == "dipoles near the plane") {
                    canvas.set_pen(Pen{name == "selected dipole" ? Color{255, 255, 255} : Color{20, 16, 24, 220}, name == "selected dipole" ? 1.8 : 1.0});
                    canvas.set_brush(Brush::solid(name == "selected dipole" ? Color{150, 150, 150} : color));
                    canvas.draw_ellipse(Point{x + 6.0, y}, 3.6, 3.6);
                    canvas.set_brush(Brush());
                } else if (name == "sources" || name == "point on the scalp" || name == "5 mm off") {
                    canvas.set_pen(Pen());
                    canvas.set_brush(Brush::solid(color));
                    canvas.draw_ellipse(Point{x + 6.0, y}, 2.6, 2.6);
                    canvas.set_brush(Brush());
                } else {
                    canvas.set_pen(Pen{color, 2.4});
                    canvas.draw_line(Point{x, y}, Point{x + 12.0, y});
                }
                canvas.set_pen(m_theme.muted_text);
                const double w = metrics.advance(legendFont, name);
                canvas.draw_text(Rect{x + 18.0, y - 8.0, w + 4.0, 16.0}, Align::Left | Align::VCenter, name);
                x += 18.0 + w + 14.0;
            }
        }
    }
    static_cast<void>(font);
}

//=============================================================================================================

bool AnalyzeMriFigure::press(Point point, Modifier /*modifiers*/)
{
    if (!m_planes || !m_planes->valid() || !m_clicked) {
        return false;
    }
    // The planes where they were drawn last, as the user sees them
    const std::array<double, 3>& at = m_session.view().crosshair;
    const std::array<Rect, 3>& rects = m_rects;
    for (std::size_t i = 0; i < rects.size(); ++i) {
        if (rects.at(i).contains(point)) {
            const Rect& r = rects.at(i);
            m_clicked(m_planes->point_at(kPlanes.at(i), Eigen::Vector3d(at[0], at[1], at[2]), (point.x - r.x) / r.width, (point.y - r.y) / r.height));
            return true;
        }
    }
    return false;
}

//=============================================================================================================

AnalyzeEvokedFigure::AnalyzeEvokedFigure(AnalyzeSession& session)
: m_session(session)
, m_theme(Theme::light(ThemeAccent::Magenta))
{
    set_axes(true);
}

//=============================================================================================================

void AnalyzeEvokedFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    set_background(theme.surface);
    set_foreground(theme.muted_text);
    refresh();
}

//=============================================================================================================

void AnalyzeEvokedFigure::set_channel_type(int type)
{
    m_overlay.reset();
    m_type = std::clamp(type, 0, 2);
    refresh();
}

//=============================================================================================================

void AnalyzeEvokedFigure::refresh()
{
    const AnalyzeSession::File* file = m_session.displayed_evoked();
    m_evoked = file != nullptr ? file->content->evoked : nullptr;
    if (m_overlay) {
        const auto* other = m_session.file(m_overlay->reference);
        if (!other || m_session.selected_file() != m_overlay->result || m_overlay->source.lock() != m_evoked || m_overlay->other.lock() != other->content->evoked) {
            m_overlay.reset();
        }
    }
    m_time = m_session.view().time;
    m_peak.reset();
    const auto* estimate = m_session.estimate();
    if (file && estimate && (estimate->evoked_id.empty() || estimate->evoked_id == file->id)) {
        if (const auto peak = m_session.peak()) {
            m_peak = peak->time;
        }
    }
    std::vector<Channel> channels;
    if (!m_evoked || m_evoked->evoked.empty()) {
        set_channels({});
        set_timing({});
        set_title({});
        return;
    }
    const int condition = std::clamp(m_session.view().condition, 0, static_cast<int>(m_evoked->evoked.size()) - 1);
    const Evoked& evoked = m_evoked->evoked[static_cast<std::size_t>(condition)];
    m_comment = evoked.comment;
    // The mean before the stimulus subtracted, as the estimate is computed
    m_data = evoked.data;
    const auto preStim = static_cast<Eigen::Index>(std::count_if(evoked.times.begin(), evoked.times.end(), [](float t) { return t < 0.0f; }));
    // From the first sample to the stimulus, the stimulus sample included, as mne.baseline.rescale() takes (None, 0)
    const auto baselineSamples = static_cast<Eigen::Index>(std::count_if(evoked.times.begin(), evoked.times.end(), [](float t) { return t <= 0.0f; }));
    if (preStim > 0) {
        m_data.colwise() -= m_data.leftCols(baselineSamples).rowwise().mean();
    }
    const Info& info = evoked.info;
    const std::set<std::string> bads(info.bads.begin(), info.bads.end());
    const Color color = m_type == 0 ? m_theme.trace_color(Theme::TraceType::MEGGradiometer)
                                    : (m_type == 1 ? m_theme.trace_color(Theme::TraceType::MEGMagnetometer) : m_theme.trace_color(Theme::TraceType::EEG));
    int shown = 0;
    int left_out = 0;
    m_names.clear();
    std::vector<int> rows;
    for (std::size_t row = 0; row < info.chs.size() && static_cast<Eigen::Index>(row) < m_data.rows(); ++row) {
        const ChannelInfo& ch = info.chs[row];
        m_names.push_back(ch.ch_name);
        Channel channel;
        channel.kind = ch.kind;
        channel.unit = ch.unit;
        channel.bad = bads.contains(ch.ch_name);
        channel.color = with_alpha(color, 150);
        channel.averages.push_back(Average{evoked.comment, m_data.data() + row, static_cast<int>(m_data.cols()), static_cast<int>(m_data.rows())});
        const std::string type = analyze_channel_type(ch.kind, ch.unit);
        const bool ofType = (m_type == 0 && type == "grad") || (m_type == 1 && type == "mag") || (m_type == 2 && type == "eeg");
        // Bad channels are left out, as MNE-Python's Evoked.plot() does by default (exclude="bads")
        if (channel.bad) {
            left_out += ofType ? 1 : 0;
        } else {
            shown += ofType ? 1 : 0;
            rows.push_back(static_cast<int>(row));
        }
        channels.push_back(std::move(channel));
    }
    if (m_overlay) {
        const auto row = info.channelIndex(m_overlay->channel);
        rows = {row};
        channels[static_cast<std::size_t>(row)].color = m_theme.accent;
    }
    // The top edge a little above the largest value of the good channels of each type, as MNE-Python's evoked plots
    std::map<int, float> scales{{FIFF_UNIT_T_M, 2.0e-10f}, {FIFF_UNIT_T, 5.0e-12f}, {FIFFV_EEG_CH, 1.5e-5f}, {FIFFV_EOG_CH, 1.5e-4f}};
    std::map<int, double> largest;
    for (std::size_t row = 0; row < info.chs.size() && static_cast<Eigen::Index>(row) < m_data.rows(); ++row) {
        const ChannelInfo& ch = info.chs[row];
        if (bads.contains(ch.ch_name) || (ch.kind != FIFFV_MEG_CH && ch.kind != FIFFV_EEG_CH) || (m_overlay && ch.ch_name != m_overlay->channel)) {
            continue;
        }
        const int key = ch.kind == FIFFV_MEG_CH ? (ch.unit == FIFF_UNIT_T_M ? FIFF_UNIT_T_M : FIFF_UNIT_T) : FIFFV_EEG_CH;
        largest[key] = std::max(largest[key], m_data.row(static_cast<Eigen::Index>(row)).cwiseAbs().maxCoeff());
        if (m_overlay) {
            for (const double sample : m_overlay->values) {
                largest[key] = std::max(largest[key], std::abs(sample));
            }
        }
    }
    for (const auto& [key, value] : largest) {
        if (value > 0.0) {
            scales[key] = static_cast<float>(value * 1.1);
        }
    }
    set_scale_map(std::move(scales));
    set_channels(std::move(channels));
    set_selected_channels(std::move(rows));
    // The overlay selects just one row; leave the user's butterfly modality unchanged when it closes.
    set_modality_map({{"GRAD", m_overlay || m_type == 0}, {"MAG", m_overlay || m_type == 1}, {"EEG", m_overlay || m_type == 2}, {"EOG", false}, {"MISC", false}});
    set_average_activation({{evoked.comment, true}});
    set_average_colors({{evoked.comment, m_theme.accent}});
    Timing timing;
    timing.samples = static_cast<int>(m_data.cols());
    timing.pre_stim_samples = static_cast<int>(preStim);
    timing.sfreq = info.sfreq;
    timing.baseline_from = preStim > 0 ? evoked.times(0) : 0.0f;
    timing.baseline_to = 0.0f;
    timing.time_spacers = false;
    set_timing(timing);
    if (m_overlay) {
        set_title(std::format("{} · {} {:g} Hz vs {} {:g} Hz (dashed)", m_overlay->channel, m_overlay->result, info.sfreq, m_overlay->reference, m_overlay->rate));
        return;
    }
    const char* names[] = {"gradiometers", "magnetometers", "EEG channels"};
    set_title(left_out > 0 ? std::format("{}  \xC2\xB7  {} {} ({} bad left out)  \xC2\xB7  {} averages", evoked.comment, shown, names[m_type], left_out, evoked.nave)
                           : std::format("{}  \xC2\xB7  {} {}  \xC2\xB7  {} averages", evoked.comment, shown, names[m_type], evoked.nave));
}

//=============================================================================================================

std::vector<std::string> AnalyzeEvokedFigure::drawn_channels() const
{
    std::vector<std::string> drawn;
    for (int row = 0; row < static_cast<int>(m_names.size()); ++row) {
        if (shown(row)) {
            drawn.push_back(m_names[static_cast<std::size_t>(row)]);
        }
    }
    return drawn;
}

//=============================================================================================================

std::optional<double> AnalyzeEvokedFigure::value(const std::string& channel, double time) const
{
    const auto found = std::ranges::find(m_names, channel);
    const Timing& t = timing();
    if (found == m_names.end() || t.sfreq <= 0.0 || m_data.cols() == 0) {
        return std::nullopt;
    }
    const auto sample = static_cast<Eigen::Index>(std::lround(time * t.sfreq)) + t.pre_stim_samples;
    if (sample < 0 || sample >= m_data.cols()) {
        return std::nullopt;
    }
    return m_data(static_cast<Eigen::Index>(found - m_names.begin()), sample);
}

//=============================================================================================================

Expected<void> AnalyzeEvokedFigure::compare(const std::string& result, const std::string& reference, const std::string& channel)
{
    if (result.empty() && reference.empty() && channel.empty()) {
        m_overlay.reset();
        refresh();
        return {};
    }
    const auto* selected = m_session.file(result);
    const auto* other = m_session.file(reference);
    const auto average = [](const AnalyzeSession::File* file) {
        return file && file->content->evoked && file->content->evoked->evoked.size() == 1 && !file->processing.empty() &&
            file->processing[file->processing.size() - 1]["op_type"].to_string() == "analyze.evoked.average";
    };
    if (!average(selected) || !average(other) || selected == other || result != m_session.selected_file()) {
        return fail(ErrorCode::InvalidArgument, "Select an average and choose a different processed average to compare.");
    }
    const auto original = [](const AnalyzeSession::File& file) {
        return file.processing[0]["verification"]["provenance"]["input_hashes"]["measurement"].to_string();
    };
    const auto& leftEvents = selected->processing[selected->processing.size() - 1]["result"]["events"].to_array();
    const auto& rightEvents = other->processing[other->processing.size() - 1]["result"]["events"].to_array();
    if (original(*selected).size() != 64 || original(*selected) != original(*other) || leftEvents.empty() || leftEvents != rightEvents) {
        return fail(ErrorCode::InvalidArgument, "Both averages must come from the same recording and event IDs.");
    }
    const auto& a = selected->content->evoked->evoked.front();
    const auto& b = other->content->evoked->evoked.front();
    const auto valid = [&channel](const Evoked& averageData) {
        const auto& info = averageData.info;
        const auto row = info.channelIndex(channel);
        if (row < 0 || row >= std::ssize(info.chs) || row >= averageData.data.rows() || std::ranges::count(info.ch_names, channel) != 1 ||
            std::ranges::find(info.bads, channel) != info.bads.end() || !std::isfinite(info.sfreq) || info.sfreq <= 0 || averageData.times.size() < 2 ||
            averageData.times.size() != averageData.data.cols() || !averageData.data.row(row).allFinite()) {
            return false;
        }
        for (Eigen::Index i = 0; i < averageData.times.size(); ++i) {
            if (!std::isfinite(averageData.times(i)) || (i && averageData.times(i) <= averageData.times(i - 1))) {
                return false;
            }
        }
        return averageData.times(0) <= 0 && averageData.times(averageData.times.size() - 1) >= 0;
    };
    if (!valid(a) || !valid(b)) {
        return fail(ErrorCode::InvalidArgument, "Choose one good channel present in both averages with valid times spanning the stimulus.");
    }
    const auto& first = a.info.chs[static_cast<std::size_t>(a.info.channelIndex(channel))];
    const int row = b.info.channelIndex(channel);
    const auto& second = b.info.chs[static_cast<std::size_t>(row)];
    const bool eeg = first.kind == FIFFV_EEG_CH && first.unit == FIFF_UNIT_V;
    const bool grad = first.kind == FIFFV_MEG_CH && first.unit == FIFF_UNIT_T_M;
    const bool mag = first.kind == FIFFV_MEG_CH && first.unit == FIFF_UNIT_T;
    if (!(eeg || grad || mag) || first.kind != second.kind || first.unit != second.unit || first.unit_mul != second.unit_mul || !(first.chpos == second.chpos)) {
        return fail(ErrorCode::InvalidArgument, "The EEG or MEG channel must have the same units and sensor geometry on both branches.");
    }
    Overlay overlay;
    overlay.result = result;
    overlay.reference = reference;
    overlay.channel = channel;
    overlay.unit = eeg ? "V" : (grad ? "T/m" : "T");
    overlay.source = selected->content->evoked;
    overlay.other = other->content->evoked;
    overlay.rate = b.info.sfreq;
    const auto count = static_cast<Eigen::Index>(std::count_if(b.times.begin(), b.times.end(), [](float t) { return t <= 0.0f; }));
    const double baseline = b.times(0) < 0 ? b.data.row(row).head(count).mean() : 0.0;
    for (Eigen::Index i = 0; i < b.times.size(); ++i) {
        overlay.times.push_back(b.times(i));
        overlay.values.push_back(b.data(row, i) - baseline);
    }
    m_overlay = std::move(overlay);
    refresh();
    return {};
}

//=============================================================================================================

JSONObject AnalyzeEvokedFigure::comparison() const
{
    if (!m_overlay) {
        return {};
    }
    const auto& overlay = *m_overlay;
    JSONObject status{{"result", overlay.result}, {"reference", overlay.reference}, {"channel", overlay.channel}, {"unit", overlay.unit}, {"time_s", m_time}, {"result_sfreq", timing().sfreq}, {"reference_sfreq", overlay.rate}};
    const auto readout = [&](const auto& times, const auto& samples) -> JSONValue {
        if (m_time < times[0] - 1e-7 || m_time > times[times.size() - 1] + 1e-7) {
            return JSONValue(nullptr);
        }
        auto found = std::lower_bound(times.begin(), times.end(), m_time);
        if (found == times.end() || (found != times.begin() && m_time - *(found - 1) < *found - m_time)) {
            --found;
        }
        const auto index = found - times.begin();
        return JSONObject{{"sample", static_cast<std::int64_t>(index)}, {"time_s", static_cast<double>(*found)}, {"value", samples[index]}};
    };
    const auto& a = m_evoked->evoked.front();
    status.insert("selected_sample", readout(a.times, m_data.row(a.info.channelIndex(overlay.channel))));
    status.insert("reference_sample", readout(overlay.times, overlay.values));
    return status;
}

//=============================================================================================================

std::optional<double> AnalyzeEvokedFigure::cursor_x(double width, double height) const
{
    if (!m_evoked || timing().samples <= 1) {
        return std::nullopt;
    }
    const ButterflyPlot drawn = plot();
    const Rect area = drawn.plot_area(width, height);
    const double left = drawn.time_at(area.left(), width, height);
    const double right = drawn.time_at(area.right(), width, height);
    if (right <= left) {
        return std::nullopt;
    }
    return area.left() + (m_time - left) / (right - left) * area.width;
}

//=============================================================================================================

void AnalyzeEvokedFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const
{
    // Without responses no axes: the empty state alone
    if (!m_evoked) {
        canvas.set_antialiasing(true);
        canvas.fill_rect(Rect{0.0, 0.0, canvas.width(), canvas.height()}, Brush::solid(m_theme.surface));
        ChromePainter(canvas, m_theme, metrics).empty_state(Rect{0.0, 0.0, canvas.width(), canvas.height()}, Icon::Activity, "No evoked responses", "Open an -ave.fif file, or average the raw data in MNE Browse");
        return;
    }
    ButterflyFigure::draw(canvas, metrics, font);
    const auto drawn = plot();
    const Rect area = drawn.plot_area(canvas.width(), canvas.height());
    const double left = drawn.time_at(area.left(), canvas.width(), canvas.height());
    const double right = drawn.time_at(area.right(), canvas.width(), canvas.height());
    if (m_overlay && right > left) {
        const double top = drawn.value_at(area.top(), canvas.width(), canvas.height());
        const double bottom = drawn.value_at(area.bottom(), canvas.width(), canvas.height());
        if (top > bottom) {
            // Project each reference sample at its own time, never at the selected branch's sample index.
            std::vector<Point> points;
            points.reserve(m_overlay->values.size());
            for (std::size_t i = 0; i < m_overlay->values.size(); ++i) {
                points.push_back({area.left() + (m_overlay->times[i] - left) * area.width / (right - left),
                                  area.top() + (top - m_overlay->values[i]) * area.height / (top - bottom)});
            }
            canvas.save();
            canvas.clip_rect(area);
            canvas.set_pen(Pen{m_theme.trace_color(Theme::TraceType::MEGGradiometer), 1.8, LineStyle::Dash});
            canvas.draw_polyline(points);
            canvas.restore();
        }
    }
    const auto x_of = [&](double time) -> std::optional<double> {
        if (right <= left || time < left || time > right) {
            return std::nullopt;
        }
        return area.left() + (time - left) / (right - left) * area.width;
    };
    canvas.set_font(m_theme.mono_font(m_theme.caption_font_size));
    if (m_peak) {
        if (const std::optional<double> x = x_of(*m_peak)) {
            canvas.set_pen(Pen{with_alpha(m_theme.lime, 200), 1.0, LineStyle::Dash});
            canvas.draw_line(Point{*x, area.top()}, Point{*x, area.bottom()});
        }
    }
    if (const std::optional<double> x = x_of(m_time)) {
        canvas.set_pen(Pen{m_theme.accent, 1.5});
        canvas.draw_line(Point{*x, area.top()}, Point{*x, area.bottom()});
        const std::string label = std::format("{:.0f} ms", m_time * 1000.0);
        const double width = metrics.advance(m_theme.mono_font(m_theme.caption_font_size), label) + 10.0;
        const Rect chip{std::min(*x + 4.0, area.right() - width), area.top() + 2.0, width, 16.0};
        canvas.set_pen(Pen{m_theme.accent, 0.0, LineStyle::None});
        canvas.set_brush(Brush::solid(m_theme.accent));
        canvas.draw_rounded_rect(chip, 3.0, 3.0);
        canvas.set_pen(m_theme.accent_text);
        canvas.draw_text(chip, Align::Center, label);
    }
}

//=============================================================================================================

AnalyzeLabelFigure::AnalyzeLabelFigure(AnalyzeSession& session)
: m_session(session)
, m_theme(Theme::light(ThemeAccent::Magenta))
{
}

//=============================================================================================================

void AnalyzeLabelFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    changed();
}

//=============================================================================================================

void AnalyzeLabelFigure::refresh()
{
    changed();
}

//=============================================================================================================

std::vector<std::string> AnalyzeLabelFigure::lines() const
{
    std::vector<std::string> out;
    if (const AnalyzeLabelCourses* courses = m_session.label_courses()) {
        for (const std::string& label : courses->labels) {
            for (const std::string& mode : courses->modes) {
                out.push_back(std::format("{} {}", label, mode));
            }
        }
    }
    return out;
}

//=============================================================================================================

Rect AnalyzeLabelFigure::bounds() const
{
    return {0.0, 0.0, m_width, m_height};
}

//=============================================================================================================

void AnalyzeLabelFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

void AnalyzeLabelFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    canvas.set_antialiasing(true);
    canvas.fill_rect(Rect{0.0, 0.0, m_width, m_height}, Brush::solid(m_theme.surface));
    const AnalyzeLabelCourses* courses = m_session.label_courses();
    if (courses == nullptr || courses->courses.size() == 0 || courses->times.size() < 2) {
        ChromePainter(canvas, m_theme, metrics)
            .empty_state(Rect{0.0, 0.0, m_width, m_height}, Icon::Topomap, "No label time courses", "Labels \xE2\x80\xBA Compute Label Time Courses reduces the estimate to labels");
        return;
    }
    // The plot area with room for the axes, the title and the legend
    const double left = 64.0;
    const double right = m_width - 16.0;
    const double top = 40.0;
    // The legend in two columns where there is room for them, else in one
    const std::size_t columns = m_width >= 640.0 ? 2 : 1;
    const double legendRows = static_cast<double>((courses->labels.size() * courses->modes.size() + columns - 1) / columns);
    const double bottom = m_height - 44.0 - 18.0 * legendRows;
    if (right - left < 40.0 || bottom - top < 40.0) {
        return;
    }
    const double tmin = courses->times(0);
    const double tmax = courses->times(courses->times.size() - 1);
    const double low = std::min(0.0, courses->courses.minCoeff());
    const double high = std::max(0.0, courses->courses.maxCoeff());
    const double span = high > low ? high - low : 1.0;
    const auto x_of = [&](double t) {
        return left + (t - tmin) / (tmax - tmin) * (right - left);
    };
    const auto y_of = [&](double v) {
        return bottom - (v - (low - 0.05 * span)) / (1.1 * span) * (bottom - top);
    };

    canvas.set_font(m_theme.font(m_theme.font_size, true));
    canvas.set_pen(m_theme.text);
    canvas.draw_text(Rect{left, 8.0, right - left, 22.0}, Align::Left | Align::VCenter,
                     std::format("{} {} \xC2\xB7 {} \xC2\xB7 {}", courses->method, courses->condition, courses->normal ? "normal" : "norm", m_session.subject().name));
    // Axes: zero line, stimulus, ticks
    canvas.set_font(m_theme.mono_font(m_theme.caption_font_size));
    canvas.set_pen(Pen{m_theme.separator, 1.0});
    canvas.draw_rect(Rect{left, top, right - left, bottom - top});
    canvas.set_pen(Pen{m_theme.border_strong, 1.0});
    canvas.draw_line(Point{left, y_of(0.0)}, Point{right, y_of(0.0)});
    if (tmin < 0.0 && tmax > 0.0) {
        canvas.set_pen(Pen{m_theme.border_strong, 1.0, LineStyle::Dash});
        canvas.draw_line(Point{x_of(0.0), top}, Point{x_of(0.0), bottom});
    }
    canvas.set_pen(m_theme.muted_text);
    for (double t = std::ceil(tmin * 10.0) / 10.0; t <= tmax + 1e-9; t += 0.1) {
        canvas.draw_text(Rect{x_of(t) - 30.0, bottom + 4.0, 60.0, 14.0}, Align::Center, std::format("{:.0f}", t * 1000.0));
    }
    canvas.draw_text(Rect{left, bottom + 18.0, right - left, 14.0}, Align::Center, "time (ms)");
    for (const double v : {low, 0.0, high}) {
        canvas.draw_text(Rect{0.0, y_of(v) - 7.0, left - 6.0, 14.0}, Align::Right | Align::VCenter, std::format("{:.3g}", v));
    }
    // One colour per label, one dash per mode
    const std::array<Color, 6> colors = {m_theme.accent, Color{31, 119, 180}, Color{44, 160, 44}, Color{230, 130, 20}, Color{120, 80, 180}, Color{20, 150, 170}};
    const std::array<LineStyle, 4> styles = {LineStyle::Solid, LineStyle::Dash, LineStyle::Dot, LineStyle::DashDot};
    std::size_t entry = 0;
    for (std::size_t l = 0; l < courses->labels.size(); ++l) {
        for (std::size_t m = 0; m < courses->modes.size(); ++m, ++entry) {
            const Eigen::RowVectorXd values = courses->course(l, m);
            std::vector<Point> points;
            points.reserve(static_cast<std::size_t>(values.size()));
            for (Eigen::Index k = 0; k < values.size() && k < courses->times.size(); ++k) {
                points.push_back(Point{x_of(courses->times(k)), y_of(values(k))});
            }
            const Pen pen{colors[l % colors.size()], 1.6, styles[m % styles.size()]};
            canvas.set_pen(pen);
            canvas.draw_polyline(points);
            const double column = (right - left) / static_cast<double>(columns);
            const double lx = left + static_cast<double>(entry % columns) * column;
            const double ly = bottom + 38.0 + 18.0 * static_cast<double>(entry / columns);
            canvas.draw_line(Point{lx, ly + 7.0}, Point{lx + 26.0, ly + 7.0});
            canvas.set_pen(m_theme.text);
            const std::string text = std::format("{} \xC2\xB7 {} ({} sources)", courses->labels[l], courses->modes[m], l < courses->sources.size() ? courses->sources[l] : 0);
            canvas.draw_text(Rect{lx + 32.0, ly, column - 36.0, 14.0}, Align::Left | Align::VCenter, text);
        }
    }
    // The time shown
    const double time = m_session.view().time;
    if (time >= tmin && time <= tmax) {
        const double x = x_of(time);
        canvas.set_pen(Pen{m_theme.accent, 1.5});
        canvas.draw_line(Point{x, top}, Point{x, bottom});
        const std::string label = std::format("{:.0f} ms", time * 1000.0);
        const double width = metrics.advance(m_theme.mono_font(m_theme.caption_font_size), label) + 10.0;
        const Rect chip{std::min(x + 4.0, right - width), top + 2.0, width, 16.0};
        canvas.set_pen(Pen{m_theme.accent, 0.0, LineStyle::None});
        canvas.set_brush(Brush::solid(m_theme.accent));
        canvas.draw_rounded_rect(chip, 3.0, 3.0);
        canvas.set_pen(m_theme.accent_text);
        canvas.draw_text(chip, Align::Center, label);
    }
}

//=============================================================================================================

AnalyzeDipoleFigure::AnalyzeDipoleFigure(AnalyzeSession& session)
: m_session(session)
, m_theme(Theme::light(ThemeAccent::Magenta))
{
}

//=============================================================================================================

void AnalyzeDipoleFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    changed();
}

//=============================================================================================================

void AnalyzeDipoleFigure::set_click_handler(std::function<void(int index)> clicked)
{
    m_clicked = std::move(clicked);
}

//=============================================================================================================

void AnalyzeDipoleFigure::refresh()
{
    changed();
}

//=============================================================================================================

int AnalyzeDipoleFigure::count() const
{
    const AnalyzeDipoles* dipoles = m_session.dipoles();
    return dipoles != nullptr ? dipoles->set.size() : 0;
}

//=============================================================================================================

std::string AnalyzeDipoleFigure::title() const
{
    const AnalyzeDipoles* dipoles = m_session.dipoles();
    if (dipoles == nullptr || dipoles->set.empty()) {
        return {};
    }
    const std::string what = dipoles->method == "file" ? utf8_from_path(dipoles->file.filename()) : dipoles->condition;
    const int best = dipoles->best();
    std::string text = std::format("{} \xC2\xB7 {} dipole{} \xC2\xB7 best {:.1f} % at {:.1f} ms", what, dipoles->set.size(), dipoles->set.size() == 1 ? "" : "s",
                                   dipoles->set[best].good * 100.0f, dipoles->set[best].time * 1000.0f);
    if (const std::optional<AnalyzeDipolePlace> place = m_session.dipole_place(best); place && place->vertex >= 0) {
        text += std::format(" \xC2\xB7 {} {}", place->hemisphere == 0 ? "lh" : "rh", place->label);
    }
    return text;
}

//=============================================================================================================

Rect AnalyzeDipoleFigure::bounds() const
{
    return {0.0, 0.0, m_width, m_height};
}

//=============================================================================================================

void AnalyzeDipoleFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

void AnalyzeDipoleFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    canvas.set_antialiasing(true);
    canvas.fill_rect(Rect{0.0, 0.0, m_width, m_height}, Brush::solid(m_theme.surface));
    m_columns.clear();
    const AnalyzeDipoles* dipoles = m_session.dipoles();
    if (dipoles == nullptr || dipoles->set.empty()) {
        ChromePainter(canvas, m_theme, metrics)
            .empty_state(Rect{0.0, 0.0, m_width, m_height}, Icon::Target, "No dipoles", "Dipoles \xE2\x80\xBA Fit Dipoles fits them to the evoked responses, or open a .dip file");
        return;
    }
    const Dipole& set = dipoles->set;
    const double left = 64.0;
    const double right = m_width - 18.0;
    const double top = 40.0;
    const double bottom = m_height - 40.0;
    const double gap = 34.0;
    if (right - left < 60.0 || bottom - top < 2.0 * gap + 60.0) {
        return;
    }
    // Two panels over the same times: the goodness of fit above, the amplitude below
    const double panel = (bottom - top - gap) / 2.0;
    const Rect gofRect{left, top, right - left, panel};
    const Rect ampRect{left, top + panel + gap, right - left, panel};
    double tmin = set[0].time;
    double tmax = set[0].time;
    double gofLow = 100.0;
    double gofHigh = 0.0;
    double ampHigh = 0.0;
    for (const ECD& ecd : set) {
        tmin = std::min(tmin, static_cast<double>(ecd.time));
        tmax = std::max(tmax, static_cast<double>(ecd.time));
        gofLow = std::min(gofLow, 100.0 * ecd.good);
        gofHigh = std::max(gofHigh, 100.0 * ecd.good);
        ampHigh = std::max(ampHigh, 1e9 * static_cast<double>(ecd.Q.norm()));
    }
    // Dipoles of a fixed place (RAP-MUSIC, TRAP-MUSIC) have a course over the window, each one drawn in its colour
    const bool courses = std::ssize(dipoles->courses) == set.size();
    for (const AnalyzeDipoleCourse& course : dipoles->courses) {
        if (courses && course.times.size() > 0) {
            tmin = std::min(tmin, course.times.minCoeff());
            tmax = std::max(tmax, course.times.maxCoeff());
            gofLow = std::min(gofLow, course.gof.minCoeff());
            gofHigh = std::max(gofHigh, course.gof.maxCoeff());
            ampHigh = std::max(ampHigh, 1e9 * course.amplitude.cwiseAbs().maxCoeff());
        }
    }
    // Half a step of room at either end; a single dipole gets 5 ms either side
    const double pad = courses ? 0.005 : (set.size() > 1 ? 0.5 * (tmax - tmin) / static_cast<double>(set.size() - 1) : 0.005);
    tmin -= pad;
    tmax += pad;
    gofLow = std::max(0.0, std::floor((gofLow - 5.0) / 10.0) * 10.0);
    gofHigh = std::min(100.0, std::ceil((gofHigh + 5.0) / 10.0) * 10.0);
    const double ampTop = ampHigh > 0.0 ? ampHigh * 1.15 : 1.0;
    const auto x_of = [&](double t) {
        return left + (t - tmin) / (tmax - tmin) * (right - left);
    };
    const auto gof_y = [&](double g) {
        return gofRect.bottom() - (g - gofLow) / std::max(gofHigh - gofLow, 1e-9) * gofRect.height;
    };
    const auto amp_y = [&](double a) {
        return ampRect.bottom() - a / ampTop * ampRect.height;
    };

    const Font caption = m_theme.mono_font(m_theme.caption_font_size);
    // The selected dipole in words at the right of the title row, the title elided before it
    double chipLeft = right;
    if (dipoles->selected >= 0 && dipoles->selected < set.size()) {
        const ECD& ecd = set[dipoles->selected];
        std::string text = std::format("{:.1f} ms \xC2\xB7 {:.1f} % \xC2\xB7 {:.1f} nAm", ecd.time * 1000.0f, ecd.good * 100.0f, ecd.Q.norm() * 1e9f);
        if (ecd.conf_vol > 0.0f) {
            text += std::format(" \xC2\xB7 {:.0f} mm\xC2\xB3", ecd.conf_vol * 1e9f);
        }
        const double width = metrics.advance(caption, text) + 14.0;
        chipLeft = right - width;
        const Rect chip{chipLeft, 10.0, width, 18.0};
        canvas.set_pen(Pen{m_theme.accent, 0.0, LineStyle::None});
        canvas.set_brush(Brush::solid(m_theme.accent));
        canvas.draw_rounded_rect(chip, 3.0, 3.0);
        canvas.set_brush(Brush());
        canvas.set_font(caption);
        canvas.set_pen(m_theme.accent_text);
        canvas.draw_text(chip, Align::Center, text);
    }
    const Font heading = m_theme.font(m_theme.font_size, true);
    std::string heading_text = title();
    if (metrics.advance(heading, heading_text) > chipLeft - left - 12.0) {
        // Whole UTF-8 characters off the end until it fits with an ellipsis
        std::string base = heading_text;
        do {
            while (!base.empty() && (static_cast<unsigned char>(base.back()) & 0xC0) == 0x80) {
                base.pop_back();
            }
            if (!base.empty()) {
                base.pop_back();
            }
            heading_text = base + "\xE2\x80\xA6";
        } while (!base.empty() && metrics.advance(heading, heading_text) > chipLeft - left - 12.0);
    }
    canvas.set_font(heading);
    canvas.set_pen(m_theme.text);
    canvas.draw_text(Rect{left, 8.0, chipLeft - left - 8.0, 22.0}, Align::Left | Align::VCenter, heading_text);
    const Font label = m_theme.font(m_theme.caption_font_size, true);
    for (const auto& [rect, name, low, high, unit] : {std::tuple<Rect, const char*, double, double, const char*>{gofRect, "Goodness of fit", gofLow, gofHigh, "%"},
                                                      std::tuple<Rect, const char*, double, double, const char*>{ampRect, "Amplitude", 0.0, ampTop, "nAm"}}) {
        canvas.set_pen(Pen{m_theme.separator, 1.0});
        canvas.set_brush(Brush());
        canvas.draw_rect(rect);
        canvas.set_font(label);
        canvas.set_pen(m_theme.muted_text);
        canvas.draw_text(Rect{rect.x + 8.0, rect.y + 4.0, rect.width - 16.0, 16.0}, Align::Left | Align::VCenter, std::format("{} ({})", name, unit));
        canvas.set_font(caption);
        for (const double v : {low, 0.5 * (low + high), high}) {
            const double y = rect.bottom() - (v - low) / std::max(high - low, 1e-9) * rect.height;
            canvas.draw_text(Rect{0.0, y - 7.0, left - 6.0, 14.0}, Align::Right | Align::VCenter, std::format("{:.0f}", v));
            canvas.set_pen(Pen{m_theme.separator, 1.0, LineStyle::Dot});
            canvas.draw_line(Point{rect.x, y}, Point{rect.right(), y});
            canvas.set_pen(m_theme.muted_text);
        }
    }
    // Ticks of time every 5 or 10 ms under the lower panel
    canvas.set_font(caption);
    canvas.set_pen(m_theme.muted_text);
    const double step = (tmax - tmin) > 0.06 ? 0.01 : 0.005;
    for (double t = std::ceil(tmin / step) * step; t <= tmax + 1e-9; t += step) {
        canvas.draw_text(Rect{x_of(t) - 30.0, ampRect.bottom() + 4.0, 60.0, 14.0}, Align::Center, std::format("{:.0f}", t * 1000.0));
    }
    canvas.draw_text(Rect{left, ampRect.bottom() + 18.0, right - left, 14.0}, Align::Center, "time (ms)");
    // The time shown
    const double time = m_session.view().time;
    if (time >= tmin && time <= tmax) {
        canvas.set_pen(Pen{with_alpha(m_theme.accent, 140), 1.2, LineStyle::Dash});
        canvas.draw_line(Point{x_of(time), gofRect.y}, Point{x_of(time), gofRect.bottom()});
        canvas.draw_line(Point{x_of(time), ampRect.y}, Point{x_of(time), ampRect.bottom()});
    }
    // The courses, and each dipole in the colour of its arrow
    std::vector<Point> gofLine;
    std::vector<Point> ampLine;
    for (int i = 0; i < set.size(); ++i) {
        gofLine.push_back(Point{x_of(set[i].time), gof_y(100.0 * set[i].good)});
        ampLine.push_back(Point{x_of(set[i].time), amp_y(1e9 * static_cast<double>(set[i].Q.norm()))});
        m_columns.emplace_back(x_of(set[i].time), i);
    }
    if (courses) {
        for (std::size_t d = 0; d < dipoles->courses.size(); ++d) {
            const AnalyzeDipoleCourse& course = dipoles->courses[d];
            std::vector<Point> gofCourse;
            std::vector<Point> ampCourse;
            for (Eigen::Index t = 0; t < course.times.size(); ++t) {
                gofCourse.push_back(Point{x_of(course.times(t)), gof_y(std::clamp(course.gof(t), gofLow, gofHigh))});
                ampCourse.push_back(Point{x_of(course.times(t)), amp_y(1e9 * std::abs(course.amplitude(t)))});
            }
            canvas.set_pen(Pen{DipoleObject::paletteColor(d), 1.6});
            canvas.draw_polyline(gofCourse);
            canvas.draw_polyline(ampCourse);
        }
    } else {
        canvas.set_pen(Pen{m_theme.border_strong, 1.4});
        canvas.draw_polyline(gofLine);
        canvas.draw_polyline(ampLine);
    }
    for (int i = 0; i < set.size(); ++i) {
        const bool selected = i == dipoles->selected;
        const Color color = DipoleObject::paletteColor(static_cast<std::size_t>(i));
        for (const Point& p : {gofLine[static_cast<std::size_t>(i)], ampLine[static_cast<std::size_t>(i)]}) {
            if (selected) {
                canvas.set_brush(Brush());
                canvas.set_pen(Pen{m_theme.accent, 2.2});
                canvas.draw_ellipse(p, 8.0, 8.0);
            }
            canvas.set_brush(Brush::solid(color));
            canvas.set_pen(Pen{m_theme.surface, 1.2});
            canvas.draw_ellipse(p, selected ? 5.0 : 4.0, selected ? 5.0 : 4.0);
        }
    }
    canvas.set_brush(Brush());
}

//=============================================================================================================

bool AnalyzeDipoleFigure::press(Point point, Modifier /*modifiers*/)
{
    if (m_columns.empty() || !m_clicked) {
        return false;
    }
    // The dipole nearest in time to the click
    const auto nearest = std::ranges::min_element(m_columns, {}, [&point](const std::pair<double, int>& column) { return std::abs(column.first - point.x); });
    m_clicked(nearest->second);
    return true;
}

//=============================================================================================================

AnalyzeCookbookFigure::AnalyzeCookbookFigure(AnalyzeSession& session)
: m_session(session)
, m_theme(Theme::light(ThemeAccent::Magenta))
{
}

//=============================================================================================================

void AnalyzeCookbookFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    changed();
}

//=============================================================================================================

void AnalyzeCookbookFigure::set_step(std::string step)
{
    m_step = std::move(step);
    changed();
}

//=============================================================================================================

void AnalyzeCookbookFigure::set_click_handler(std::function<void(const std::string& step)> clicked)
{
    m_clicked = std::move(clicked);
}

//=============================================================================================================

Rect AnalyzeCookbookFigure::bounds() const
{
    // As tall as its content once drawn, so the view scrolls from its first line to its last and no further
    return {0.0, 0.0, m_width, std::max(m_height, m_contentHeight)};
}

//=============================================================================================================

void AnalyzeCookbookFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

bool AnalyzeCookbookFigure::press(Point point, Modifier /*modifiers*/)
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

void AnalyzeCookbookFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    canvas.set_antialiasing(true);
    canvas.fill_rect(Rect{0.0, 0.0, m_width, std::max(m_height, m_contentHeight)}, Brush::solid(m_theme.surface));
    m_rows.clear();
    const std::vector<AnalyzeStep>& steps = analyze_steps();
    const auto found = std::ranges::find(steps, m_step, &AnalyzeStep::id);
    const double bottom = found != steps.end() ? draw_step(canvas, metrics, *found, static_cast<std::size_t>(found - steps.begin())) : draw_timeline(canvas, metrics);
    // The content's height follows the text laid out at this width: the host learns it and scrolls as far as it goes
    if (const double content = std::ceil(bottom + 16.0); std::abs(content - m_contentHeight) > 0.5) {
        m_contentHeight = content;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

double AnalyzeCookbookFigure::draw_step(Canvas& canvas, const TextMetrics& metrics, const AnalyzeStep& step, std::size_t index) const
{
    const Theme& t = m_theme;
    constexpr double kPad = 18.0;
    const double width = m_width - 2.0 * kPad;
    double y = 18.0;
    // Step n of 7, the name and when it arrives
    canvas.set_font(t.font(t.caption_font_size, true));
    canvas.set_pen(t.subtle_text);
    canvas.draw_text(Rect{kPad, y, width, 16.0}, Align::Left | Align::VCenter, std::format("STEP {} OF {}", index + 1, analyze_steps().size()));
    y += 22.0;
    canvas.set_font(t.font(t.title_font_size + 4.0, true));
    canvas.set_pen(t.text);
    canvas.draw_text(Rect{kPad, y, width, 30.0}, Align::Left | Align::VCenter, step.label);
    y += 38.0;
    const std::string chip = step.available ? std::string("Ready") : "Coming in package " + step.package;
    const Font chipFont = t.font(t.small_font_size, true);
    const double chipWidth = metrics.advance(chipFont, chip) + 22.0;
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(step.available ? with_alpha(t.positive, 30) : t.accent_subtle));
    canvas.draw_rounded_rect(Rect{kPad, y, chipWidth, 22.0}, 11.0, 11.0);
    canvas.set_font(chipFont);
    canvas.set_pen(step.available ? t.positive : t.accent_foreground);
    canvas.draw_text(Rect{kPad, y, chipWidth, 22.0}, Align::Center, chip);
    y += 38.0;
    // What it does
    const Font body = t.font(t.font_size);
    canvas.set_font(body);
    canvas.set_pen(t.text);
    y = draw_lines(canvas, wrap_text(step.summary, metrics, body, width), kPad, y, width, 21.0) + 18.0;
    // Its functions in MNE-Python, one per line
    const auto section = [&](const std::string& title) {
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line(Point{kPad, y}, Point{kPad + width, y});
        y += 14.0;
        canvas.set_font(t.font(t.caption_font_size, true));
        canvas.set_pen(t.muted_text);
        canvas.draw_text(Rect{kPad, y, width, 16.0}, Align::Left | Align::VCenter, title);
        y += 24.0;
    };
    if (!step.python.empty()) {
        section("IN MNE-PYTHON");
        const Font mono = t.mono_font(t.small_font_size);
        canvas.set_font(mono);
        canvas.set_pen(t.accent_foreground);
        std::size_t start = 0;
        while (start < step.python.size()) {
            std::size_t end = step.python.find(", ", start);
            if (end == std::string::npos) {
                end = step.python.size();
            }
            // A long name continues on the next line after a dot, never cut
            y = draw_lines(canvas, wrap_code(step.python.substr(start, end - start), metrics, mono, width), kPad, y, width, 18.0) + 2.0;
            start = end + 2;
        }
        y += 14.0;
    }
    if (!step.available) {
        section("UNTIL THEN");
        canvas.set_font(body);
        canvas.set_pen(t.muted_text);
        const std::string until = "Open the files of this step - source spaces, BEM surfaces, -trans.fif, -fwd.fif, -cov.fif, -inv.fif - in the Data step: "
                                  "MNE Analyze shows their structure, metadata and coordinate frames, and places them in the views.";
        y = draw_lines(canvas, wrap_text(until, metrics, body, width), kPad, y, width, 21.0);
    }
    return y;
}

//=============================================================================================================

double AnalyzeCookbookFigure::draw_timeline(Canvas& canvas, const TextMetrics& metrics) const
{
    const Theme& t = m_theme;
    constexpr double kLeft = 18.0;
    constexpr double kDot = 22.0;
    const double textLeft = kLeft + kDot + 14.0;
    const double width = m_width - textLeft - 16.0;
    const Font title = t.font(t.font_size, true);
    const Font body = t.font(t.small_font_size);
    const Font mono = t.mono_font(t.caption_font_size);
    const std::vector<AnalyzeStep>& steps = analyze_steps();
    // Each step's block: its height first, so the line between the dots can be drawn below them
    std::vector<double> tops;
    const auto reference = [&steps](std::size_t i) {
        return steps[i].python.substr(0, steps[i].python.find(", "));
    };
    double y = 16.0;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        tops.push_back(y);
        y += 26.0 + 17.0 * static_cast<double>(wrap_text(steps[i].summary, metrics, body, width).size()) + 16.0 * static_cast<double>(wrap_code(reference(i), metrics, mono, width).size()) +
            2.0 + 16.0;
    }
    canvas.set_pen(Pen{t.border_strong, 1.5});
    canvas.draw_line(Point{kLeft + kDot / 2.0, tops.front() + kDot}, Point{kLeft + kDot / 2.0, tops.back()});
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const AnalyzeStep& step = steps[i];
        const double top = tops[i];
        const bool current = step.id == m_session.step();
        const double bottom = i + 1 < tops.size() ? tops[i + 1] : y;
        m_rows.emplace_back(Rect{0.0, top - 6.0, m_width, bottom - top}, step.id);
        if (current) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.selection));
            canvas.draw_rounded_rect(Rect{6.0, top - 8.0, m_width - 12.0, bottom - top - 2.0}, t.radius_medium, t.radius_medium);
        }
        // The dot: the number in the accent when it works, a ring when it is to come
        const Rect dot{kLeft, top, kDot, kDot};
        canvas.set_pen(step.available ? Pen::none() : Pen{t.border_strong, 1.5});
        canvas.set_brush(Brush::solid(step.available ? t.accent : t.surface));
        canvas.draw_ellipse(dot.center(), kDot / 2.0, kDot / 2.0);
        canvas.set_font(t.font(t.caption_font_size, true));
        canvas.set_pen(step.available ? t.accent_text : t.muted_text);
        canvas.draw_text(dot, Align::Center, std::to_string(i + 1));
        // Name and state
        canvas.set_font(title);
        canvas.set_pen(step.available ? t.text : t.muted_text);
        canvas.draw_text(Rect{textLeft, top, width, kDot}, Align::Left | Align::VCenter, step.label);
        const std::string chip = step.available ? std::string("Ready") : step.package;
        const Font chipFont = t.font(t.caption_font_size, true);
        const double chipWidth = metrics.advance(chipFont, chip) + 16.0;
        const Rect chipRect{textLeft + width - chipWidth, top + 2.0, chipWidth, 18.0};
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(step.available ? with_alpha(t.positive, 30) : t.accent_subtle));
        canvas.draw_rounded_rect(chipRect, 9.0, 9.0);
        canvas.set_font(chipFont);
        canvas.set_pen(step.available ? t.positive : t.accent_foreground);
        canvas.draw_text(chipRect, Align::Center, chip);
        // What it does and its MNE-Python functions
        canvas.set_font(body);
        canvas.set_pen(t.muted_text);
        const double below = draw_lines(canvas, wrap_text(step.summary, metrics, body, width), textLeft, top + 26.0, width, 17.0);
        canvas.set_font(mono);
        canvas.set_pen(step.available ? t.accent_foreground : t.subtle_text);
        // The function of MNE-Python, continued after a dot when it is wider than the panel
        draw_lines(canvas, wrap_code(reference(i), metrics, mono, width), textLeft, below + 2.0, width, 16.0);
    }
    return y;
}

//=============================================================================================================

AnalyzeEmptyFigure::AnalyzeEmptyFigure()
: m_theme(Theme::light())
{
}

//=============================================================================================================

void AnalyzeEmptyFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    changed(Change::Appearance);
}

//=============================================================================================================

void AnalyzeEmptyFigure::set_text(Icon icon, std::string title, std::string hint)
{
    if (icon == m_icon && title == m_title && hint == m_hint) {
        return;
    }
    m_icon = icon;
    m_title = std::move(title);
    m_hint = std::move(hint);
    changed(Change::Appearance);
}

//=============================================================================================================

Rect AnalyzeEmptyFigure::bounds() const
{
    return Rect{0.0, 0.0, m_width, m_height};
}

//=============================================================================================================

void AnalyzeEmptyFigure::resize(double width, double height)
{
    m_width = width;
    m_height = height;
    changed(Change::Bounds);
}

//=============================================================================================================

void AnalyzeEmptyFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    canvas.set_antialiasing(true);
    canvas.fill_rect(Rect{0.0, 0.0, m_width, m_height}, Brush::solid(m_theme.surface));
    ChromePainter(canvas, m_theme, metrics).empty_state(Rect{0.0, 0.0, m_width, m_height}, m_icon, m_title, m_hint);
}

//=============================================================================================================

AnalyzeTimelineFigure::AnalyzeTimelineFigure(AnalyzeSession& session)
: m_session(session)
, m_theme(Theme::light())
{
    refresh();
}

//=============================================================================================================

void AnalyzeTimelineFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    changed(Change::Appearance);
}

//=============================================================================================================

void AnalyzeTimelineFigure::set_command_handler(std::function<void(const std::string& id, const JSONObject& params)> run)
{
    m_run = std::move(run);
}

//=============================================================================================================

void AnalyzeTimelineFigure::set_scrub_handler(std::function<void(double time, bool done)> scrub)
{
    m_scrub = std::move(scrub);
}

//=============================================================================================================

void AnalyzeTimelineFigure::refresh()
{
    m_timeline = m_session.timeline();
    // The course of the estimate (or of the evoked responses' gradiometers): its largest |value| at each time, so the
    // timeline shows where the activity is; computed once for each estimate or condition
    const void* of = nullptr;
    const AnalyzeSession::File* evokedFile = m_timeline && m_timeline->source == "evoked" ? m_session.displayed_evoked() : nullptr;
    const Evoked* evoked = nullptr;
    if (m_timeline && m_timeline->source == "estimate") {
        of = m_session.estimate()->stc.data.data();
    } else if (evokedFile != nullptr) {
        const std::vector<Evoked>& conditions = evokedFile->content->evoked->evoked;
        evoked = &conditions.at(std::clamp<std::size_t>(static_cast<std::size_t>(std::max(m_session.view().condition, 0)), 0, conditions.size() - 1));
        of = evoked;
    }
    if (of != m_courseOf) {
        m_courseOf = of;
        m_course.clear();
        if (m_timeline && m_timeline->source == "estimate") {
            const Eigen::MatrixXd& data = m_session.estimate()->stc.data;
            for (Eigen::Index c = 0; c < data.cols(); ++c) {
                m_course.push_back(data.col(c).cwiseAbs().maxCoeff());
            }
        } else if (evoked != nullptr) {
            m_course.assign(static_cast<std::size_t>(evoked->data.cols()), 0.0);
            for (std::size_t row = 0; row < evoked->info.chs.size() && static_cast<Eigen::Index>(row) < evoked->data.rows(); ++row) {
                const ChannelInfo& ch = evoked->info.chs[row];
                if (analyze_channel_type(ch.kind, ch.unit) != "grad" || std::ranges::find(evoked->info.bads, ch.ch_name) != evoked->info.bads.end()) {
                    continue;
                }
                for (Eigen::Index c = 0; c < evoked->data.cols(); ++c) {
                    m_course[static_cast<std::size_t>(c)] = std::max(m_course[static_cast<std::size_t>(c)], std::abs(static_cast<double>(evoked->data(static_cast<Eigen::Index>(row), c))));
                }
            }
        }
        const double top = m_course.empty() ? 0.0 : *std::ranges::max_element(m_course);
        for (double& value : m_course) {
            value = top > 0.0 ? value / top : 0.0;
        }
    }
    changed(Change::Appearance);
}

//=============================================================================================================

Rect AnalyzeTimelineFigure::bounds() const
{
    return Rect{0.0, 0.0, m_width, m_height};
}

//=============================================================================================================

void AnalyzeTimelineFigure::resize(double width, double height)
{
    m_width = width;
    m_height = height;
    changed(Change::Bounds);
}

//=============================================================================================================

Rect AnalyzeTimelineFigure::track() const
{
    constexpr double kPad = 14.0;
    return Rect{kPad, 88.0, std::max(m_width - 2.0 * kPad, 40.0), 44.0};
}

//=============================================================================================================

double AnalyzeTimelineFigure::time_at(double x) const
{
    if (!m_timeline) {
        return 0.0;
    }
    const Rect area = track();
    const double fraction = std::clamp((x - area.x) / std::max(area.width, 1.0), 0.0, 1.0);
    const double time = m_timeline->tmin + fraction * (m_timeline->tmax - m_timeline->tmin);
    // On a sample, as the views show the sample nearest the time
    return m_timeline->tstep > 0.0 ? m_timeline->tmin + std::round((time - m_timeline->tmin) / m_timeline->tstep) * m_timeline->tstep : time;
}

//=============================================================================================================

void AnalyzeTimelineFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    const Theme& t = m_theme;
    constexpr double kPad = 14.0;
    canvas.set_antialiasing(true);
    canvas.fill_rect(Rect{0.0, 0.0, m_width, m_height}, Brush::solid(t.surface));
    m_hits.clear();
    const AnalyzeViewState& view = m_session.view();
    if (!m_timeline) {
        // Nothing to play: say what brings a time course
        canvas.set_font(t.font(t.font_size, true));
        canvas.set_pen(t.text);
        canvas.draw_text(Rect{kPad, 18.0, m_width - 2.0 * kPad, 20.0}, Align::Left | Align::VCenter, "Nothing to play yet");
        canvas.set_font(t.font(t.small_font_size));
        canvas.set_pen(t.muted_text);
        const std::vector<std::string> lines = wrap_text("Compute a source estimate (Results) or open an .stc or -ave.fif file; its time course plays here.", metrics,
                                                         t.font(t.small_font_size), m_width - 2.0 * kPad);
        draw_lines(canvas, lines, kPad, 44.0, m_width - 2.0 * kPad, 17.0);
        return;
    }
    // Play or pause: a round button in the accent
    const Rect play{kPad, 12.0, 40.0, 40.0};
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(t.accent));
    canvas.draw_ellipse(play.center(), 20.0, 20.0);
    canvas.set_brush(Brush::solid(t.accent_text));
    if (view.playing) {
        canvas.draw_rounded_rect(Rect{play.center().x - 7.0, play.center().y - 8.0, 5.0, 16.0}, 1.5, 1.5);
        canvas.draw_rounded_rect(Rect{play.center().x + 2.0, play.center().y - 8.0, 5.0, 16.0}, 1.5, 1.5);
    } else {
        const std::array<Point, 3> triangle = {Point{play.center().x - 5.0, play.center().y - 9.0}, Point{play.center().x - 5.0, play.center().y + 9.0},
                                               Point{play.center().x + 10.0, play.center().y}};
        canvas.draw_polygon(triangle);
    }
    m_hits.emplace_back(play, "play");
    // The time shown, large, and what is played under it
    const double textX = play.right() + 12.0;
    canvas.set_font(t.mono_font(t.title_font_size + 2.0));
    canvas.set_pen(t.text);
    canvas.draw_text(Rect{textX, 12.0, m_width - textX - kPad, 24.0}, Align::Left | Align::VCenter, std::format("{:.1f} ms", view.time * 1000.0));
    canvas.set_font(t.font(t.caption_font_size));
    canvas.set_pen(t.muted_text);
    canvas.draw_text(Rect{textX, 36.0, m_width - textX - kPad, 16.0}, Align::Left | Align::VCenter,
                     std::format("{} \xC2\xB7 {:.0f} to {:.0f} ms", m_timeline->source == "estimate" ? "source estimate" : "evoked responses", m_timeline->tmin * 1000.0,
                                 m_timeline->tmax * 1000.0));
    // Loop and real time as small toggles at the top right
    const Font chipFont = t.font(t.caption_font_size, true);
    double right = m_width - kPad;
    for (const auto& [id, label, on] : std::array<std::tuple<std::string, std::string, bool>, 2>{
             std::tuple<std::string, std::string, bool>{"realtime", "Real time", view.realtime}, std::tuple<std::string, std::string, bool>{"loop", "Loop", view.loop}}) {
        const double w = metrics.advance(chipFont, label) + 18.0;
        const Rect chip{right - w, 14.0, w, 20.0};
        canvas.set_pen(on ? Pen::none() : Pen{t.field_border, 1.0});
        canvas.set_brush(Brush::solid(on ? t.accent_subtle : t.surface));
        canvas.draw_rounded_rect(chip, 10.0, 10.0);
        canvas.set_font(chipFont);
        canvas.set_pen(on ? t.accent_foreground : t.muted_text);
        canvas.draw_text(chip, Align::Center, label);
        m_hits.emplace_back(chip, id);
        right = chip.x - 6.0;
    }
    // The speed as a segmented control
    const std::array<std::pair<double, const char*>, 5> speeds = {{{0.25, "0.25\xC3\x97"}, {0.5, "0.5\xC3\x97"}, {1.0, "1\xC3\x97"}, {2.0, "2\xC3\x97"}, {4.0, "4\xC3\x97"}}};
    const Rect segments{kPad, 58.0, m_width - 2.0 * kPad, 24.0};
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(t.surface_sunken));
    canvas.draw_rounded_rect(segments, t.radius_medium, t.radius_medium);
    const double cell = (segments.width - 4.0) / static_cast<double>(speeds.size());
    for (std::size_t i = 0; i < speeds.size(); ++i) {
        const Rect r{segments.x + 2.0 + cell * static_cast<double>(i), segments.y + 2.0, cell, segments.height - 4.0};
        const bool chosen = std::abs(view.speed - speeds.at(i).first) < 1e-9;
        if (chosen) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.surface_raised));
            canvas.draw_rounded_rect(r, t.radius_small, t.radius_small);
        }
        canvas.set_font(t.font(t.small_font_size, chosen));
        canvas.set_pen(chosen ? t.text : t.muted_text);
        canvas.draw_text(r, Align::Center, speeds.at(i).second);
        m_hits.emplace_back(r, std::format("speed:{}", speeds.at(i).first));
    }
    // The timeline: the course as a filled curve, the stimulus and the time shown
    const Rect area = track();
    canvas.set_pen(Pen{t.field_border, 1.0});
    canvas.set_brush(Brush::solid(t.field));
    canvas.draw_rounded_rect(area, t.radius_medium, t.radius_medium);
    const double span = std::max(m_timeline->tmax - m_timeline->tmin, 1e-12);
    const auto x_of = [&](double time) {
        return area.x + (time - m_timeline->tmin) / span * area.width;
    };
    if (m_course.size() > 1) {
        std::vector<Point> outline;
        outline.reserve(m_course.size() + 2);
        outline.push_back(Point{area.x, area.bottom() - 1.0});
        for (std::size_t i = 0; i < m_course.size(); ++i) {
            const double x = area.x + area.width * static_cast<double>(i) / static_cast<double>(m_course.size() - 1);
            outline.push_back(Point{x, area.bottom() - 3.0 - m_course[i] * (area.height - 8.0)});
        }
        outline.push_back(Point{area.right(), area.bottom() - 1.0});
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(t.accent, t.is_dark ? 70 : 45)));
        canvas.draw_polygon(outline);
        canvas.set_pen(Pen{with_alpha(t.accent, 200), 1.25});
        canvas.draw_polyline(std::span<const Point>(outline).subspan(1, outline.size() - 2));
    }
    if (m_timeline->tmin < 0.0 && m_timeline->tmax > 0.0) {
        Pen stimulus{t.subtle_text, 1.0};
        stimulus.style = LineStyle::Dash;
        canvas.set_pen(stimulus);
        canvas.draw_line(Point{x_of(0.0), area.y + 3.0}, Point{x_of(0.0), area.bottom() - 3.0});
    }
    const double cursor = std::clamp(x_of(view.time), area.x, area.right());
    canvas.set_pen(Pen{t.accent, 2.0});
    canvas.draw_line(Point{cursor, area.y + 2.0}, Point{cursor, area.bottom() - 2.0});
    canvas.set_pen(Pen{t.surface, 2.0});
    canvas.set_brush(Brush::solid(t.accent));
    canvas.draw_ellipse(Point{cursor, area.y + 2.0}, 5.0, 5.0);
    m_hits.emplace_back(area.adjusted(-6.0, -8.0, 6.0, 4.0), "track");
    // The ends and the stimulus under the timeline
    canvas.set_font(t.mono_font(t.caption_font_size));
    canvas.set_pen(t.subtle_text);
    canvas.draw_text(Rect{area.x, area.bottom() + 4.0, 90.0, 14.0}, Align::Left | Align::VCenter, std::format("{:.0f} ms", m_timeline->tmin * 1000.0));
    canvas.draw_text(Rect{area.right() - 90.0, area.bottom() + 4.0, 90.0, 14.0}, Align::Right | Align::VCenter, std::format("{:.0f} ms", m_timeline->tmax * 1000.0));
    if (m_timeline->tmin < 0.0 && m_timeline->tmax > 0.0 && x_of(0.0) - area.x > 50.0 && area.right() - x_of(0.0) > 50.0) {
        canvas.draw_text(Rect{x_of(0.0) - 30.0, area.bottom() + 4.0, 60.0, 14.0}, Align::Center, "0");
    }
}

//=============================================================================================================

bool AnalyzeTimelineFigure::press(Point point, Modifier /*modifiers*/)
{
    const auto hit = std::ranges::find_if(m_hits, [&point](const auto& entry) { return entry.first.contains(point); });
    if (hit == m_hits.end() || !m_timeline) {
        return false;
    }
    const std::string id = hit->second;
    const AnalyzeViewState& view = m_session.view();
    if (id == "track") {
        m_scrubbing = true;
        if (m_scrub) {
            m_scrub(time_at(point.x), false);
        }
        return true;
    }
    if (!m_run) {
        return true;
    }
    if (id == "play") {
        m_run("analyze.view.playback", JSONObject{{"playing", !view.playing}});
    } else if (id == "loop") {
        m_run("analyze.view.playback", JSONObject{{"loop", !view.loop}});
    } else if (id == "realtime") {
        m_run("analyze.view.playback", JSONObject{{"realtime", !view.realtime}});
    } else if (id.starts_with("speed:")) {
        m_run("analyze.view.playback", JSONObject{{"speed", std::stod(id.substr(6))}});
    }
    return true;
}

//=============================================================================================================

void AnalyzeTimelineFigure::drag(Point point)
{
    if (m_scrubbing && m_scrub) {
        m_scrub(time_at(point.x), false);
    }
}

//=============================================================================================================

void AnalyzeTimelineFigure::release(Point point)
{
    if (std::exchange(m_scrubbing, false) && m_scrub) {
        m_scrub(time_at(point.x), true);
    }
}

//=============================================================================================================

AnalyzeStructurePanel::AnalyzeStructurePanel()
: Panel("AnalyzeStructure", "Structure")
, m_items(std::make_shared<ItemTree>())
{
    // As many rows as the File contents tile holds in a window of 900 pixels
    m_items->set_visible_rows(28);
    add_tree("structure", {}, m_items);
}

//=============================================================================================================

void AnalyzeStructurePanel::set_file(const AnalyzeFileContent* content)
{
    std::vector<ItemTree::Item> items;
    if (content != nullptr) {
        add_nodes(content->report.structure, -1, 0, items);
    }
    m_items->set_items(items);
}
