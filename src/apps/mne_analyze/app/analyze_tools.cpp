//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_tools.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnalyzeTools definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_tools.h"
#include <mne/base/base.h>
#include <mne/fwd/fwd.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <set>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::string_view kLabel = "label";
constexpr std::string_view kFiducial = "fiducial";

std::string mm(const Vector3d& point)
{
    return std::format("{:.1f}, {:.1f}, {:.1f} mm", 1e3 * point.x(), 1e3 * point.y(), 1e3 * point.z());
}

/** @return A point given as [x, y, z] in mm, in m. */
std::optional<Vector3d> point_of(const JSONValue& value)
{
    const JSONArray array = value.to_array(JSONArray());
    if (array.size() != 3 || !array.at(0).is_number() || !array.at(1).is_number() || !array.at(2).is_number()) {
        return std::nullopt;
    }
    return Vector3d(array.at(0).to_double(), array.at(1).to_double(), array.at(2).to_double()) / 1e3;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::vector<ToolDescription> mne::analyze_tool_descriptions()
{
    std::vector<ToolDescription> tools = trace_tool_descriptions(false, false, false);
    for (ToolDescription& tool : tools) {
        if (tool.id == trace_tool::navigate) {
            tool.help = "Traces: drag through time, the wheel scrolls and zooms. Brain: a drag turns it, the right button pans, the wheel zooms, a click picks.";
        } else if (tool.id == trace_tool::measure) {
            tool.help = "Traces: two cursors on a channel. Brain and MRI: the distance of two clicked points in mm, in MRI surface RAS; a vertex "
                        "counts where it lies in the head, on the pial (or white) surface, also when the inflated one is shown "
                        "(params: t0, t1, channel; or a, b, each [x, y, z] in mm or {hemisphere, vertex}).";
        } else if (tool.id == trace_tool::probe) {
            tool.help = "Traces: the value under the pointer. Brain and MRI: a click picks a vertex or a point - its label, the estimate there, its MRI "
                        "surface RAS and MNI coordinates - and moves the MRI crosshair there (params: t, channel; or hemisphere, vertex; or x, y, z in mm).";
        }
    }
    tools.push_back(ToolDescription{std::string(kLabel), "Draw label", Icon::Lasso, U'L', CursorShape::Crosshair, {}, "A click on the cortex grows a label of the radius of the context bar around the vertex along the white surface, as "
                                                                                                                      "mne.grow_labels; Save writes it as an MNE label file (params: hemisphere, vertex, radius in mm, file)."});
    tools.push_back(ToolDescription{std::string(kFiducial), "Fiducial", Icon::Pin, U'F', CursorShape::Crosshair, {}, "A click on the scalp or in the MRI places the fiducial of the context bar for the coregistration (params: fiducial, x, y, "
                                                                                                                     "z in mm)."});
    return tools;
}

//=============================================================================================================

void mne::add_analyze_tool_options(ToolRegistry& tools)
{
    add_trace_tool_options(tools, TraceSpanActions{false, false, false, false});
    if (SettingsForm* label = tools.options(std::string(kLabel))) {
        SettingField radius;
        radius.key = "radius";
        radius.kind = SettingField::Kind::Double;
        radius.label = "Radius";
        radius.tooltip = "Geodesic distance from the seed along the white surface";
        radius.default_value = 10.0;
        radius.minimum = 1.0;
        radius.maximum = 50.0;
        radius.step = 1.0;
        radius.decimals = 0;
        radius.unit = "mm";
        label->add(radius);
        label->add_text("name", "Name", "roi");
        label->add_action("save", "Save\xE2\x80\xA6");
        label->add_action("clear", "Clear");
    }
    if (SettingsForm* fiducial = tools.options(std::string(kFiducial))) {
        fiducial->add_choice("fiducial", "Place", {SettingChoice{"lpa", "LPA"}, SettingChoice{"nasion", "Nasion"}, SettingChoice{"rpa", "RPA"}}, "nasion");
    }
}

//=============================================================================================================

std::optional<Vector3d> mne::analyze_mni_of(const AnalyzeSubject& subject, const Vector3d& point)
{
    if (subject.empty()) {
        return std::nullopt;
    }
    const Expected<Matrix4d> mriToMni = read_mri_to_mni(subject.subjects_dir, subject.name);
    if (!mriToMni) {
        return std::nullopt;
    }
    return (*mriToMni * point.homogeneous()).head<3>();
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

AnalyzeTools::AnalyzeTools(AnalyzeSession& session, View view, Runner run)
: m_session(session)
, m_view(view)
, m_run(std::move(run))
{
}

//=============================================================================================================

std::string AnalyzeTools::tool_unavailable(const std::string& tool) const
{
    if (tool == trace_tool::navigate) {
        return {};
    }
    if (tool == trace_tool::zoom) {
        return m_view == View::Brain ? "The wheel zooms the brain" : "The wheel zooms the MRI";
    }
    if (tool == trace_tool::span) {
        return "Spans are of traces: open a raw file";
    }
    if (m_session.subject().empty()) {
        return "Open a subject first";
    }
    if (tool == kLabel && m_view != View::Brain) {
        return "Labels are drawn on the cortex: click it in the brain";
    }
    if (tool == kLabel && !m_session.subject().surfaces.contains("lh_white")) {
        return "Needs the subject's white surfaces";
    }
    return {};
}

//=============================================================================================================

void AnalyzeTools::set_tool(const std::string& tool, SettingsForm* options)
{
    const bool switched = tool != m_tool;
    m_tool = tool;
    m_options = options;
    if (switched && m_changed) {
        // The markers belong to the tool: the measured points and the label drawn show while it is active
        m_changed();
    }
    if (options != nullptr && tool == kLabel) {
        options->set_enabled("save", m_label.has_value(), "Click the cortex to draw a label first");
        options->set_enabled("clear", m_label.has_value(), "Nothing drawn");
    }
}

//=============================================================================================================

void AnalyzeTools::set_changed_handler(std::function<void()> changed)
{
    m_changed = std::move(changed);
}

//=============================================================================================================

void AnalyzeTools::set_vertex_locator(std::function<std::optional<Vector3d>(int, int)> locate)
{
    m_locate = std::move(locate);
}

//=============================================================================================================

void AnalyzeTools::refresh()
{
    if (m_changed) {
        m_changed();
    }
}

//=============================================================================================================

Vector3d AnalyzeTools::shown_at(const Vector3d& point, int hemisphere, int vertex) const
{
    // A vertex stands where the view draws it: on the inflated surface away from its place in the head
    if (hemisphere < 0 || vertex < 0 || !m_locate) {
        return point;
    }
    return m_locate(hemisphere, vertex).value_or(point);
}

//=============================================================================================================

void AnalyzeTools::changed()
{
    if (m_options != nullptr && m_tool == kLabel) {
        m_options->set_enabled("save", m_label.has_value(), "Click the cortex to draw a label first");
        m_options->set_enabled("clear", m_label.has_value(), "Nothing drawn");
    }
    if (m_changed) {
        m_changed();
    }
}

//=============================================================================================================

void AnalyzeTools::clear()
{
    m_points.clear();
    m_pointVertices.clear();
    m_label.reset();
    m_outline.clear();
    changed();
}

//=============================================================================================================

std::optional<double> AnalyzeTools::distance_mm() const
{
    if (m_points.size() < 2) {
        return std::nullopt;
    }
    return 1e3 * (m_points[1] - m_points[0]).norm();
}

//=============================================================================================================

Expected<Label> AnalyzeTools::grow(int hemisphere, int vertex, double radius_mm)
{
    const AnalyzeSubject& subject = m_session.subject();
    const auto found = subject.surfaces.find(std::string(hemisphere == 0 ? "lh" : "rh") + "_white");
    if (found == subject.surfaces.end() || !found->second) {
        return fail(ErrorCode::NotFound, "the subject has no white surface");
    }
    const FreeSurferSurface& surface = *found->second;
    if (vertex < 0 || vertex >= surface.rr().rows()) {
        return fail(ErrorCode::InvalidArgument, "no vertex {} on the {} white surface", vertex, hemisphere == 0 ? "left" : "right");
    }
    const std::string name = m_options != nullptr && !m_options->get<std::string>("name").empty() ? m_options->get<std::string>("name") : std::string("roi");
    const std::array<int, 1> seeds{vertex};
    Label label = LabelUtils::growCircularLabel(surface, seeds, radius_mm, hemisphere, name);
    // As mne.grow_labels names the subject in the comment that write_label writes
    label.comment = std::format("Label from mne_analyze: {} mm around vertex {}, subject {}", radius_mm, vertex, subject.name);
    // Its border: the vertices with a neighbour outside it, on the surface shown
    const std::set<int> inside(label.vertices.data(), label.vertices.data() + label.vertices.size());
    std::set<int> border;
    const MatrixX3i& tris = surface.tris();
    for (Index t = 0; t < tris.rows(); ++t) {
        int in = 0;
        for (int c = 0; c < 3; ++c) {
            in += inside.contains(tris(t, c)) ? 1 : 0;
        }
        if (in == 1 || in == 2) {
            for (int c = 0; c < 3; ++c) {
                if (inside.contains(tris(t, c))) {
                    border.insert(tris(t, c));
                }
            }
        }
    }
    m_outline.assign(border.begin(), border.end());
    return label;
}

//=============================================================================================================

void AnalyzeTools::add_point(const Vector3d& point, int hemisphere, int vertex)
{
    // On the cortex the vertex's place in the head, as a pick names it: the inflated surface is no place in it
    std::optional<Vector3d> at;
    if (hemisphere >= 0 && vertex >= 0) {
        at = m_session.vertex_position(hemisphere, vertex, m_session.view().surface == "white" ? "white" : "pial");
        if (!at) {
            at = m_session.vertex_position(hemisphere, vertex, "white");
        }
    }
    m_points.push_back(at.value_or(point));
    m_pointVertices.emplace_back(at ? hemisphere : -1, at ? vertex : -1);
}

//=============================================================================================================

bool AnalyzeTools::take_point(const Vector3d& point, int hemisphere, int vertex)
{
    if (!tool_unavailable(m_tool).empty()) {
        return false;
    }
    if (m_tool == trace_tool::measure) {
        // A third point starts again
        if (m_points.size() >= 2) {
            m_points.clear();
            m_pointVertices.clear();
        }
        add_point(point, hemisphere, vertex);
        changed();
        return true;
    }
    if (m_tool == kLabel) {
        if (hemisphere < 0 || vertex < 0) {
            return true;
        }
        const double radius = m_options != nullptr ? m_options->get<double>("radius", 10.0) : 10.0;
        if (Expected<Label> grown = grow(hemisphere, vertex, radius)) {
            m_label = std::move(*grown);
            changed();
        }
        return true;
    }
    if (m_tool == kFiducial) {
        const std::string which = m_options != nullptr ? m_options->get<std::string>("fiducial") : std::string("nasion");
        m_run("analyze.coreg.fiducial", JSONObject{{"fiducial", which}, {"x", point.x() * 1e3}, {"y", point.y() * 1e3}, {"z", point.z() * 1e3}});
        changed();
        return true;
    }
    return false;
}

//=============================================================================================================

std::vector<ToolReadout> AnalyzeTools::tool_readout() const
{
    std::vector<ToolReadout> readout;
    const AnalyzeSubject& subject = m_session.subject();
    const auto with_mni = [&](const std::string& name, const Vector3d& point, const std::string& where) {
        readout.push_back(ToolReadout{name, mm(point), "MRI surface RAS (FreeSurfer tkregister RAS) of the subject" + where});
        if (const std::optional<Vector3d> mni = analyze_mni_of(subject, point)) {
            readout.push_back(ToolReadout{"MNI", mm(*mni), "MNI305 through the subject's talairach.xfm (mne.read_talxfm)" + where + "; mne.vertex_to_mni gives that of the white surface"});
        }
    };
    if (m_tool == trace_tool::probe || m_tool == trace_tool::navigate) {
        if (const std::optional<AnalyzePick>& pick = m_session.last_pick(); pick && m_view == View::Brain) {
            readout.push_back(ToolReadout{"Vertex", std::format("{} {}", pick->hemisphere == 0 ? "lh" : "rh", pick->vertex), "Vertex of the subject's surfaces, not a source"});
            readout.push_back(ToolReadout{"Label", pick->label, "aparc"});
            if (pick->value) {
                readout.push_back(ToolReadout{"Value", std::format("{:.4g}", *pick->value), "The estimate at the vertex at the time shown"});
            }
            with_mni("MRI", pick->position, ", the vertex on the " + pick->surface + " surface");
        } else if (m_view == View::Mri) {
            const std::array<double, 3>& c = m_session.view().crosshair;
            with_mni("Crosshair", Vector3d(c[0], c[1], c[2]), "");
        }
    } else if (m_tool == trace_tool::measure) {
        if (!m_points.empty()) {
            readout.push_back(ToolReadout{"A", mm(m_points[0]), "MRI surface RAS"});
        }
        if (m_points.size() > 1) {
            readout.push_back(ToolReadout{"B", mm(m_points[1]), "MRI surface RAS"});
            readout.push_back(ToolReadout{"Distance", std::format("{:.1f} mm", *distance_mm()), "Straight distance of A and B in MRI surface RAS"});
            readout.push_back(ToolReadout{"Frame", "MRI surface RAS", "FreeSurfer tkregister RAS of the subject; vertices count where they lie on the pial (or white) surface"});
        }
    } else if (m_tool == kLabel && m_label) {
        readout.push_back(ToolReadout{"Label", m_label->name, m_label->comment});
        readout.push_back(ToolReadout{"Vertices", std::to_string(m_label->vertices.size()), "Of the subject's white surface"});
    }
    return readout;
}

//=============================================================================================================

bool AnalyzeTools::tool_option_applies(const std::string& tool, const std::string& key) const
{
    return !(tool == trace_tool::measure && key == "snap");
}

//=============================================================================================================

std::vector<BrainMarker> AnalyzeTools::markers() const
{
    std::vector<BrainMarker> markers;
    if (m_tool == trace_tool::probe) {
        // The vertex probed, in cyan, which stands out from the curvature greys and the hot colours of an estimate
        if (const std::optional<AnalyzePick>& pick = m_session.last_pick(); pick && m_view == View::Brain) {
            markers.push_back(BrainMarker{shown_at(pick->position, pick->hemisphere, pick->vertex).cast<float>(), Color{0, 200, 255}, 0.003f, false});
        }
    } else if (m_tool == trace_tool::measure) {
        for (std::size_t i = 0; i < m_points.size(); ++i) {
            const auto [hemisphere, vertex] = i < m_pointVertices.size() ? m_pointVertices[i] : std::pair{-1, -1};
            markers.push_back(BrainMarker{shown_at(m_points[i], hemisphere, vertex).cast<float>(), i == 0 ? Color{33, 118, 255} : Color{247, 107, 21}, 0.0025f, false});
        }
    } else if (m_tool == kLabel && m_label) {
        // Cyan stands out from the curvature greys and from the hot colours of an estimate
        for (const int vertex : m_outline) {
            const std::optional<Vector3d> white = m_session.vertex_position(m_label->hemi, vertex, "white");
            if (white) {
                markers.push_back(BrainMarker{shown_at(*white, m_label->hemi, vertex).cast<float>(), Color{0, 200, 255}, 0.0011f, false});
            }
        }
    }
    return markers;
}

//=============================================================================================================

std::optional<std::pair<Vector3f, Vector3f>> AnalyzeTools::ray() const
{
    if (m_tool != trace_tool::measure || m_points.size() < 2) {
        return std::nullopt;
    }
    const auto at = [this](std::size_t i) {
        const auto [hemisphere, vertex] = i < m_pointVertices.size() ? m_pointVertices[i] : std::pair{-1, -1};
        return shown_at(m_points[i], hemisphere, vertex).cast<float>().eval();
    };
    return std::pair{at(0), at(1)};
}

//=============================================================================================================

Expected<std::filesystem::path> AnalyzeTools::save_label(const std::filesystem::path& file) const
{
    if (!m_label) {
        return fail(ErrorCode::NotFound, "no label drawn");
    }
    return m_label->write(file);
}

//=============================================================================================================

std::expected<JSONValue, std::string> AnalyzeTools::apply_tool(const std::string& tool, const JSONObject& params)
{
    if (const std::string reason = tool_unavailable(tool); !reason.empty()) {
        return std::unexpected(reason);
    }
    if (tool == trace_tool::probe) {
        if (params.contains("vertex")) {
            m_run("analyze.pick", JSONObject{{"hemisphere", params["hemisphere"].to_std_string()}, {"vertex", params["vertex"].to_integer()}});
            const std::optional<AnalyzePick>& pick = m_session.last_pick();
            if (!pick) {
                return std::unexpected("no pick");
            }
            JSONObject result = pick->to_json();
            if (const std::optional<Vector3d> mni = analyze_mni_of(m_session.subject(), pick->position)) {
                result.insert("mni_mm", JSONArray{1e3 * mni->x(), 1e3 * mni->y(), 1e3 * mni->z()});
            }
            return JSONValue(result);
        }
        const Vector3d point(params["x"].to_double() / 1e3, params["y"].to_double() / 1e3, params["z"].to_double() / 1e3);
        m_run("analyze.view.crosshair", JSONObject{{"x", point.x() * 1e3}, {"y", point.y() * 1e3}, {"z", point.z() * 1e3}});
        JSONObject result{{"position_mm", JSONArray{1e3 * point.x(), 1e3 * point.y(), 1e3 * point.z()}}, {"frame", "MRI surface RAS"}};
        if (const std::optional<Vector3d> mni = analyze_mni_of(m_session.subject(), point)) {
            result.insert("mni_mm", JSONArray{1e3 * mni->x(), 1e3 * mni->y(), 1e3 * mni->z()});
        }
        return JSONValue(result);
    }
    if (tool == trace_tool::measure) {
        // A point in mm, or a vertex as a click on the cortex gives it
        const auto take = [this](const JSONValue& value) {
            if (value.is_object()) {
                const std::string hemisphere = value["hemisphere"].to_std_string();
                const int vertex = static_cast<int>(value["vertex"].to_integer(-1));
                const int hemi = hemisphere == "lh" ? 0 : hemisphere == "rh" ? 1
                                                                             : -1;
                if (hemi < 0 || !m_session.vertex_position(hemi, vertex, "white")) {
                    return false;
                }
                add_point(Vector3d::Zero(), hemi, vertex);
                return true;
            }
            const std::optional<Vector3d> point = point_of(value);
            if (point) {
                add_point(*point, -1, -1);
            }
            return point.has_value();
        };
        m_points.clear();
        m_pointVertices.clear();
        if (!take(params["a"]) || !take(params["b"])) {
            m_points.clear();
            m_pointVertices.clear();
            changed();
            return std::unexpected("needs a and b, each [x, y, z] in mm of MRI surface RAS or {hemisphere, vertex}");
        }
        changed();
        return JSONValue(JSONObject{{"distance_mm", *distance_mm()}, {"frame", "MRI surface RAS"}});
    }
    if (tool == kLabel) {
        const std::string hemi = params["hemisphere"].to_std_string();
        if (hemi != "lh" && hemi != "rh") {
            return std::unexpected("needs hemisphere lh or rh and a vertex");
        }
        const double radius = params["radius"].to_double(m_options != nullptr ? m_options->get<double>("radius", 10.0) : 10.0);
        Expected<Label> grown = grow(hemi == "lh" ? 0 : 1, static_cast<int>(params["vertex"].to_integer(-1)), radius);
        if (!grown) {
            return std::unexpected(std::string(grown.error().what()));
        }
        m_label = std::move(*grown);
        changed();
        JSONObject result{{"name", m_label->name}, {"vertices", static_cast<std::int64_t>(m_label->vertices.size())}, {"radius_mm", radius}};
        if (params.contains("file")) {
            const Expected<std::filesystem::path> written = save_label(path_from_utf8(params["file"].to_std_string()));
            if (!written) {
                return std::unexpected(std::string(written.error().what()));
            }
            result.insert("file", utf8_from_path(*written));
        }
        return JSONValue(result);
    }
    if (tool == kFiducial) {
        const std::string which = params["fiducial"].to_std_string();
        if (which != "lpa" && which != "nasion" && which != "rpa") {
            return std::unexpected("needs fiducial lpa, nasion or rpa and x, y, z in mm");
        }
        m_run("analyze.coreg.fiducial", JSONObject{{"fiducial", which}, {"x", params["x"].to_double()}, {"y", params["y"].to_double()}, {"z", params["z"].to_double()}});
        return JSONValue(JSONObject{{"fiducial", which}});
    }
    return std::unexpected("the brain takes no parameters for '" + tool + "'");
}
