//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_coreg.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Alignment step of MNE Analyze: the coregistration and the analyze.coreg.* commands.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_coreg.h"
#include "analyze_commands.h"
#include "analyze_session.h"

#include <mne/core/core.h>
#include <mne/engine/engine.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <numbers>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

using Outcome = std::expected<JSONValue, CommandError>;

constexpr double kDegree = std::numbers::pi / 180.0;
constexpr std::array<const char*, 3> kFiducialNames = {"lpa", "nasion", "rpa"};

JSONObject object_schema(JSONObject properties = {}, const std::vector<std::string>& required = {})
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

JSONObject result_schema(std::string_view description)
{
    return JSONObject{{"type", "object"}, {"description", std::string(description)}};
}

JSONObject number_property(const std::string& title, const std::string& description, double fallback, double minimum, double maximum, const std::string& unit = {})
{
    JSONObject schema{{"type", "number"}, {"title", title}, {"default", fallback}, {"minimum", minimum}, {"maximum", maximum}, {"description", description}};
    if (!unit.empty()) {
        schema.insert("x-unit", unit);
    }
    return schema;
}

JSONObject file_property(const std::string& description)
{
    return JSONObject{{"type", "string"}, {"title", "File"}, {"default", ""}, {"description", description}};
}

JSONObject overwrite_property()
{
    return JSONObject{{"type", "boolean"}, {"title", "Overwrite"}, {"default", false}, {"description", "Replace the file if it exists."}};
}

CommandError error_of(const Error& error, std::string hint = {})
{
    std::string code = "failed";
    if (error.code == ErrorCode::NotFound) {
        code = "not_found";
    } else if (error.code == ErrorCode::InvalidArgument) {
        code = "invalid_params";
    } else if (error.code == ErrorCode::Io) {
        code = "io_error";
    }
    return CommandError{code, error.what(), std::move(hint)};
}

CommandError not_started()
{
    return CommandError{"not_found", "no digitized points are loaded", "load them from a measurement first (analyze.coreg.digitization)"};
}

CommandError no_transform()
{
    return CommandError{"not_found", "no head to MRI transform", "load digitized points (analyze.coreg.digitization) or take a -trans.fif (analyze.coreg.trans)"};
}

JSONArray mm(const Eigen::Vector3d& v)
{
    return JSONArray{v.x() * 1000.0, v.y() * 1000.0, v.z() * 1000.0};
}

JSONObject stats_mm(std::vector<double> values)
{
    if (values.empty()) {
        return JSONObject{{"n", 0}};
    }
    std::ranges::sort(values);
    const std::size_t n = values.size();
    double sum = 0.0;
    for (const double v : values) {
        sum += v;
    }
    const double median = n % 2 == 1 ? values[n / 2] : 0.5 * (values[n / 2 - 1] + values[n / 2]);
    return JSONObject{{"n", static_cast<std::int64_t>(n)}, {"mean", sum / static_cast<double>(n) * 1000.0}, {"median", median * 1000.0}, {"max", values.back() * 1000.0}};
}

/** The weights of a fit from its parameters, MNE-Python's defaults where they are not given. */
HeadToMriWeights weights_of(const JSONObject& params)
{
    HeadToMriWeights weights;
    weights.lpa = params["lpa_weight"].to_double(1.0);
    weights.nasion = params["nasion_weight"].to_double(10.0);
    weights.rpa = params["rpa_weight"].to_double(1.0);
    weights.head_shape = params["hsp_weight"].to_double(1.0);
    weights.eeg = params["eeg_weight"].to_double(1.0);
    weights.hpi = params["hpi_weight"].to_double(1.0);
    return weights;
}

JSONObject weight_properties(bool all)
{
    JSONObject properties{{"lpa_weight", number_property("LPA weight", "Weight of the LPA.", 1.0, 0.0, 100.0)},
                          {"nasion_weight", number_property("Nasion weight", "Weight of the nasion.", 10.0, 0.0, 100.0)},
                          {"rpa_weight", number_property("RPA weight", "Weight of the RPA.", 1.0, 0.0, 100.0)}};
    if (all) {
        properties.insert("hsp_weight", number_property("Head shape weight", "Weight of every head shape point; 0 leaves them out.", 1.0, 0.0, 100.0));
        properties.insert("eeg_weight", number_property("EEG weight", "Weight of every EEG electrode; 0 leaves them out.", 1.0, 0.0, 100.0));
        properties.insert("hpi_weight", number_property("HPI weight", "Weight of every HPI coil; 0 leaves them out.", 1.0, 0.0, 100.0));
    }
    return properties;
}

/** The head surface the views show: bem/<subject>-head.fif, else the low-resolution head, else the scalp of the fit. */
std::filesystem::path display_head(const std::filesystem::path& subjects_dir, const std::string& subject, const std::filesystem::path& scalp)
{
    const std::filesystem::path head = subjects_dir / path_from_utf8(subject) / "bem" / path_from_utf8(subject + "-head.fif");
    std::error_code error;
    if (std::filesystem::exists(head, error)) {
        return head;
    }
    const std::filesystem::path low = find_head_surface(subjects_dir, subject, false);
    return low.empty() ? scalp : low;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::analyze_head_point_name(HeadPointKind kind)
{
    switch (kind) {
        case HeadPointKind::HeadShape:
            return "hsp";
        case HeadPointKind::Lpa:
            return "lpa";
        case HeadPointKind::Nasion:
            return "nasion";
        case HeadPointKind::Rpa:
            return "rpa";
        case HeadPointKind::Eeg:
            return "eeg";
        case HeadPointKind::Hpi:
            return "hpi";
    }
    return "hsp";
}

//=============================================================================================================

std::array<std::uint8_t, 3> mne::analyze_distance_color(double distance)
{
    // Green (Pantone 347 C) to yellow at 2.5 mm to red at 5 mm
    constexpr std::array<double, 3> kNear{0.0, 154.0, 68.0};
    constexpr std::array<double, 3> kMiddle{240.0, 196.0, 32.0};
    constexpr std::array<double, 3> kFar{214.0, 39.0, 40.0};
    const double t = std::clamp(distance / 0.005, 0.0, 1.0);
    const auto& from = t < 0.5 ? kNear : kMiddle;
    const auto& to = t < 0.5 ? kMiddle : kFar;
    const double f = t < 0.5 ? t * 2.0 : (t - 0.5) * 2.0;
    std::array<std::uint8_t, 3> color{};
    for (std::size_t c = 0; c < 3; ++c) {
        color.at(c) = static_cast<std::uint8_t>(std::lround(from.at(c) + f * (to.at(c) - from.at(c))));
    }
    return color;
}

//=============================================================================================================

std::array<std::uint8_t, 3> mne::analyze_fiducial_color(HeadPointKind kind)
{
    switch (kind) {
        case HeadPointKind::Lpa:
            return {230, 50, 50};
        case HeadPointKind::Nasion:
            return {40, 180, 70};
        case HeadPointKind::Rpa:
            return {50, 100, 235};
        default:
            break;
    }
    return {200, 200, 200};
}

//=============================================================================================================

std::optional<Transform> AnalyzeCoregistration::head_to_mri() const
{
    if (fit) {
        return fit->headToMriTransform();
    }
    if (transform) {
        return Transform(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, transform->cast<float>());
    }
    return std::nullopt;
}

//=============================================================================================================

JSONObject AnalyzeCoregistration::status(bool points) const
{
    JSONObject json{{"active", active()},
                    {"frame", "head coordinates -> MRI surface RAS"},
                    {"digitization", utf8_from_path(digitization)},
                    {"scalp", utf8_from_path(scalp)},
                    {"head_surface", utf8_from_path(head_file)},
                    {"fiducials_source", fiducials_source},
                    {"fiducials_file", utf8_from_path(fiducials_file)},
                    {"last_fit", last_fit},
                    {"iterations", iterations},
                    {"omit_distance_mm", omit_distance * 1000.0},
                    {"transform_file", utf8_from_path(transform_file)}};
    if (mri_fiducials) {
        JSONObject fiducials;
        for (int f = 0; f < 3; ++f) {
            fiducials.insert(kFiducialNames[static_cast<std::size_t>(f)], mm(mri_fiducials->row(f).transpose()));
        }
        json.insert("mri_fiducials_mm", fiducials);
    }
    if (!fit && !transform) {
        return json;
    }
    const Eigen::Matrix4d t = fit ? fit->headToMri() : *transform;
    JSONArray rows;
    for (int r = 0; r < 4; ++r) {
        rows.append(JSONArray{t(r, 0), t(r, 1), t(r, 2), t(r, 3)});
    }
    json.insert("head_to_mri", rows);
    // The distances need the digitized points
    if (!fit) {
        return json;
    }
    json.insert("parameters", JSONObject{{"rotation_deg", JSONArray{fit->rotation().x() / kDegree, fit->rotation().y() / kDegree, fit->rotation().z() / kDegree}}, {"translation_mm", mm(fit->translation())}});
    json.insert("points", JSONObject{{"hsp", fit->headShapeCount()}, {"omitted", fit->omittedCount()}, {"eeg", fit->eegHpiCount()[0]}, {"hpi", fit->eegHpiCount()[1]}});
    const Eigen::VectorXd all = fit->distances();
    json.insert("distances_mm", stats_mm(std::vector<double>(all.data(), all.data() + all.size())));
    // Per kind, every point of the kind measured; the head shape points the fit leaves out apart
    std::map<std::string, std::vector<double>> byKind;
    JSONArray list;
    JSONObject landing;
    for (const HeadPoint& point : fit->points()) {
        const std::string kind(analyze_head_point_name(point.kind));
        byKind[point.omitted ? std::string("omitted") : kind].push_back(point.distance);
        if (point.kind == HeadPointKind::Lpa || point.kind == HeadPointKind::Nasion || point.kind == HeadPointKind::Rpa) {
            landing.insert(kind, mm(point.mri));
        }
        if (points) {
            list.append(JSONObject{{"kind", kind},
                                   {"index", point.index},
                                   {"head_mm", mm(point.head)},
                                   {"mri_mm", mm(point.mri)},
                                   {"distance_mm", point.distance * 1000.0},
                                   {"omitted", point.omitted}});
        }
    }
    JSONObject kinds;
    for (auto& [kind, values] : byKind) {
        kinds.insert(kind, stats_mm(std::move(values)));
    }
    json.insert("distances_by_kind_mm", kinds);
    json.insert("fiducials_in_mri_mm", landing);
    const Eigen::Vector3d fid = fit->fiducialDistances();
    json.insert("fiducial_distances_mm", JSONObject{{"lpa", fid(0) * 1000.0}, {"nasion", fid(1) * 1000.0}, {"rpa", fid(2) * 1000.0}});
    // An MRI fiducial estimated through fsaverage need not lie on the subject's scalp
    const Eigen::VectorXd off = fit->scalpDistances(fit->mriFiducials());
    json.insert("mri_fiducials_off_scalp_mm", JSONObject{{"lpa", off(0) * 1000.0}, {"nasion", off(1) * 1000.0}, {"rpa", off(2) * 1000.0}});
    if (points) {
        json.insert("point_list", list);
    }
    return json;
}

//=============================================================================================================

// GCC 14 with --coverage -O1 takes the JSON values moved into the arrays below for uninitialised (as in MNE Browse's
// filter_json()); no other compiler or optimisation level does
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
JSONObject AnalyzeCoregistration::to_json() const
{
    JSONObject json{{"digitization", utf8_from_path(digitization)},
                    {"fiducials_source", fiducials_source},
                    {"fiducials_file", utf8_from_path(fiducials_file)},
                    {"omit_distance", omit_distance},
                    {"transform_file", utf8_from_path(transform_file)}};
    if (mri_fiducials) {
        JSONArray rows;
        for (int f = 0; f < 3; ++f) {
            rows.append(JSONArray{(*mri_fiducials)(f, 0), (*mri_fiducials)(f, 1), (*mri_fiducials)(f, 2)});
        }
        json.insert("mri_fiducials", rows);
    }
    if (fit) {
        json.insert("rotation", JSONArray{fit->rotation().x(), fit->rotation().y(), fit->rotation().z()});
        json.insert("translation", JSONArray{fit->translation().x(), fit->translation().y(), fit->translation().z()});
        JSONArray omitted;
        for (const int index : fit->omittedHeadShapePoints()) {
            omitted.append(index);
        }
        json.insert("omitted", omitted);
    } else if (transform) {
        JSONArray rows;
        for (int r = 0; r < 4; ++r) {
            rows.append(JSONArray{(*transform)(r, 0), (*transform)(r, 1), (*transform)(r, 2), (*transform)(r, 3)});
        }
        json.insert("head_to_mri", rows);
    }
    return json;
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

//=============================================================================================================

Expected<void> mne::analyze_coreg_set_fiducials(AnalyzeCoregistration& coreg, const std::filesystem::path& subjects_dir, const std::string& subject,
                                                std::string_view source, const std::filesystem::path& file)
{
    std::filesystem::path path = file;
    if (source == "auto") {
        path = find_mri_fiducials(subjects_dir, subject);
    }
    Expected<Eigen::Matrix3d> fiducials = Eigen::Matrix3d::Zero();
    if (source == "file" || (source == "auto" && !path.empty())) {
        if (path.empty()) {
            return fail(ErrorCode::InvalidArgument, "give the fiducials file");
        }
        fiducials = read_mri_fiducials(path);
        coreg.fiducials_source = "file";
        coreg.fiducials_file = path;
    } else if (source == "estimated" || source == "auto") {
        fiducials = estimate_mri_fiducials(subjects_dir, subject);
        coreg.fiducials_source = "estimated";
        coreg.fiducials_file.clear();
    } else {
        return fail(ErrorCode::InvalidArgument, "'{}' is no source of fiducials: auto, file or estimated", source);
    }
    if (!fiducials) {
        return std::unexpected(fiducials.error());
    }
    coreg.mri_fiducials = *fiducials;
    if (coreg.fit) {
        coreg.fit->setMriFiducials(*fiducials);
    }
    return {};
}

//=============================================================================================================

Expected<AnalyzeCoregistration> mne::analyze_coreg_start(const std::filesystem::path& subjects_dir, const std::string& subject,
                                                         const std::filesystem::path& measurement, const AnalyzeCoregistration& previous)
{
    if (subject.empty()) {
        return fail(ErrorCode::NotFound, "no subject is open");
    }
    AnalyzeCoregistration coreg;
    coreg.mri_fiducials = previous.mri_fiducials;
    coreg.fiducials_source = previous.fiducials_source;
    coreg.fiducials_file = previous.fiducials_file;
    if (!coreg.mri_fiducials) {
        if (Expected<void> set = analyze_coreg_set_fiducials(coreg, subjects_dir, subject, "auto"); !set) {
            return std::unexpected(set.error());
        }
    }
    coreg.scalp = find_head_surface(subjects_dir, subject, true);
    if (coreg.scalp.empty()) {
        coreg.scalp = find_head_surface(subjects_dir, subject, false);
    }
    if (coreg.scalp.empty()) {
        return fail(ErrorCode::NotFound, "{} has no head surface: make one in the Anatomy step (analyze.anatomy.head)",
                    utf8_from_path(subjects_dir / path_from_utf8(subject)));
    }
    Expected<Eigen::MatrixX3d> scalp = read_scalp_vertices(coreg.scalp);
    if (!scalp) {
        return std::unexpected(scalp.error());
    }
    coreg.head_file = display_head(subjects_dir, subject, coreg.scalp);
    Expected<BEMSurface> head = read_head_surface(coreg.head_file);
    if (!head) {
        return std::unexpected(head.error());
    }
    coreg.head = std::make_shared<const BEMSurface>(std::move(*head));
    Expected<DigPointSet> dig = read_dig_fif(measurement);
    if (!dig) {
        return std::unexpected(dig.error());
    }
    Expected<HeadToMriFit> fit = HeadToMriFit::create(*scalp, *dig, *coreg.mri_fiducials);
    if (!fit) {
        return std::unexpected(fit.error());
    }
    coreg.fit = std::move(*fit);
    coreg.digitization = measurement;
    // A -trans.fif taken before the points is where the fit starts
    coreg.transform_file = previous.transform_file;
    if (previous.transform) {
        coreg.fit->setHeadToMri(*previous.transform);
        coreg.last_fit = "trans";
    }
    return coreg;
}

//=============================================================================================================

Expected<AnalyzeCoregistration> mne::analyze_coreg_from_json(const std::filesystem::path& subjects_dir, const std::string& subject, const JSONObject& json)
{
    AnalyzeCoregistration seed;
    const JSONArray rows = json["mri_fiducials"].to_array(JSONArray());
    if (rows.size() == 3) {
        Eigen::Matrix3d fiducials;
        for (int f = 0; f < 3; ++f) {
            for (int c = 0; c < 3; ++c) {
                fiducials(f, c) = rows.at(static_cast<std::size_t>(f)).to_array(JSONArray()).at(static_cast<std::size_t>(c)).to_double();
            }
        }
        seed.mri_fiducials = fiducials;
        seed.fiducials_source = json["fiducials_source"].to_std_string();
        seed.fiducials_file = path_from_utf8(json["fiducials_file"].to_std_string());
    }
    // A transform taken before points were loaded
    if (const JSONArray transform = json["head_to_mri"].to_array(JSONArray()); transform.size() == 4) {
        Eigen::Matrix4d matrix;
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                matrix(r, c) = transform.at(static_cast<std::size_t>(r)).to_array(JSONArray()).at(static_cast<std::size_t>(c)).to_double();
            }
        }
        seed.transform = matrix;
    }
    seed.transform_file = path_from_utf8(json["transform_file"].to_std_string());
    const std::string digitization = json["digitization"].to_std_string();
    if (digitization.empty()) {
        return seed;
    }
    Expected<AnalyzeCoregistration> coreg = analyze_coreg_start(subjects_dir, subject, path_from_utf8(digitization), seed);
    if (!coreg) {
        return coreg;
    }
    const JSONArray rotation = json["rotation"].to_array(JSONArray());
    const JSONArray translation = json["translation"].to_array(JSONArray());
    if (rotation.size() == 3 && translation.size() == 3) {
        coreg->fit->setParameters(Eigen::Vector3d(rotation.at(0).to_double(), rotation.at(1).to_double(), rotation.at(2).to_double()),
                                  Eigen::Vector3d(translation.at(0).to_double(), translation.at(1).to_double(), translation.at(2).to_double()));
    }
    std::vector<int> omitted;
    for (const JSONValue& index : json["omitted"].to_array(JSONArray())) {
        omitted.push_back(static_cast<int>(index.to_integer()));
    }
    coreg->fit->setOmittedHeadShapePoints(omitted);
    coreg->omit_distance = json["omit_distance"].to_double(0.0);
    return coreg;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void AnalyzeCommands::push_coreg_undo(const std::string& id, const std::string& label, const AnalyzeCoregistration& before, const AnalyzeCoregistration& after,
                                      std::optional<std::pair<AnalyzeViewState, AnalyzeViewState>> views)
{
    // What the command showed (the digitizer and the helmet) goes back with it
    m_application.history().push(viz::UndoableChange{.command = id,
                                                     .label = label,
                                                     .undo =
                                                         [this, before, views]() {
                                                             m_session.set_coregistration(before);
                                                             if (views) {
                                                                 m_session.set_view(views->first);
                                                             }
                                                             m_application.session().set_dirty();
                                                         },
                                                     .redo =
                                                         [this, after, views]() {
                                                             m_session.set_coregistration(after);
                                                             if (views) {
                                                                 m_session.set_view(views->second);
                                                             }
                                                             m_application.session().set_dirty();
                                                         }});
    m_application.session().set_dirty();
}

//=============================================================================================================

void AnalyzeCommands::add_coreg(CommandEntry entry, std::string label, CoregChange change)
{
    // The command changes a copy of the coregistration; the session takes it and edit.undo brings the old one back
    entry.group = "Alignment";
    const std::string id = entry.id;
    entry.handler = [this, id, label = std::move(label), change = std::move(change)](const JSONObject& params) -> CommandOutcome {
        const AnalyzeCoregistration before = m_session.coregistration();
        const AnalyzeViewState viewBefore = m_session.view();
        AnalyzeCoregistration after = before;
        Outcome result = change(params, after);
        if (!result) {
            return result;
        }
        m_session.set_coregistration(after);
        if (m_session.step() != "alignment") {
            m_session.set_step("alignment");
        }
        push_coreg_undo(id, label, before, after, std::pair{viewBefore, m_session.view()});
        JSONObject json = result->to_object(JSONObject());
        json.insert("done", label);
        return JSONValue(json);
    };
    add(std::move(entry));
}

//=============================================================================================================

void AnalyzeCommands::register_coreg_commands()
{
    const auto subject_dir = [this]() {
        return m_session.subject().subjects_dir / path_from_utf8(m_session.subject().name);
    };

    // The points of a measurement, from the identity, with the scalp and the MRI fiducials of the subject
    CommandEntry digitization;
    digitization.id = "analyze.coreg.digitization";
    digitization.label = "Load digitized points";
    digitization.menu_path = "Alignment/Load Digitized Points\xE2\x80\xA6";
    digitization.description = "Loads the digitized points of a measurement (cardinal points, head shape, EEG and HPI points in head coordinates) for the "
                               "coregistration with the subject's scalp (bem/<subject>-head-dense.fif or surf/lh.seghead), starting from the identity; the MRI "
                               "fiducials are the subject's bem/<subject>-fiducials.fif, else estimated through fsaverage, as "
                               "mne.coreg.Coregistration(info, subject, fiducials='auto').";
    digitization.kind = CommandKind::Dialog;
    digitization.params = object_schema(JSONObject{{"file", file_property("A raw, evoked or digitizer FIFF file; empty for the measurement opened last.")}});
    digitization.result = result_schema("{\"file\", \"points\": {\"hsp\", \"eeg\", \"hpi\"}, \"scalp\", \"scalp_vertices\", \"fiducials_source\", \"distances_mm\"}");
    digitization.ui_hints = JSONObject{{"file_filters", JSONArray{JSONObject{{"name", "FIFF files"}, {"pattern", "fif;fiff"}}}}};
    digitization.effects = EffectConfigure;
    digitization.examples = {JSONObject{}, JSONObject{{"file", "MEG/sample/sample_audvis_raw.fif"}}};
    add_coreg(std::move(digitization), "Load digitized points", [this](const JSONObject& params, AnalyzeCoregistration& coreg) -> Outcome {
        if (m_session.subject().empty()) {
            return std::unexpected(CommandError{"not_found", "no subject is open", "open the subject first (analyze.subject.open)"});
        }
        std::filesystem::path file = path_from_utf8(params["file"].to_std_string());
        if (file.empty()) {
            for (const AnalyzeFileKind kind : {AnalyzeFileKind::Raw, AnalyzeFileKind::Evoked, AnalyzeFileKind::Digitizer}) {
                if (const AnalyzeSession::File* measurement = m_session.latest(kind)) {
                    file = measurement->content->path;
                    break;
                }
            }
        }
        if (file.empty()) {
            return std::unexpected(CommandError{"not_found", "no measurement is open", "give the file of a measurement with digitized points"});
        }
        if (std::error_code error; !std::filesystem::is_regular_file(file, error)) {
            return std::unexpected(CommandError{"not_found", std::format("{} does not exist", utf8_from_path(file)),
                                                "give the raw, evoked or digitizer FIFF file of the measurement, or open it first and leave the file empty"});
        }
        Expected<AnalyzeCoregistration> started = analyze_coreg_start(m_session.subject().subjects_dir, m_session.subject().name, file, coreg);
        if (!started) {
            return std::unexpected(error_of(started.error(), "the measurement needs LPA, nasion and RPA in head coordinates; the subject a scalp (surf/lh.seghead)"));
        }
        coreg = std::move(*started);
        // The step shows the points with the helmet around the head
        AnalyzeViewState view = m_session.view();
        view.layers["digitizer"] = true;
        view.layers["helmet"] = true;
        m_session.set_view(std::move(view));
        const JSONObject status = coreg.status();
        return JSONValue(JSONObject{{"file", utf8_from_path(file)},
                                    {"points", status["points"]},
                                    {"scalp", utf8_from_path(coreg.scalp)},
                                    {"scalp_vertices", static_cast<std::int64_t>(coreg.fit->scalp().rows())},
                                    {"fiducials_source", coreg.fiducials_source},
                                    {"distances_mm", status["distances_mm"]}});
    });

    // The MRI fiducials: of the subject's file, of another file, or estimated through fsaverage
    CommandEntry fiducials;
    fiducials.id = "analyze.coreg.fiducials";
    fiducials.label = "MRI fiducials";
    fiducials.description = "Sets the MRI fiducials (LPA, nasion, RPA in MRI surface RAS): auto takes bem/<subject>-fiducials.fif and estimates them through "
                            "fsaverage without it (mne.coreg.get_mni_fiducials: the fsaverage fiducials through the inverse of the subject's talairach.xfm), "
                            "file reads a fiducials file.";
    fiducials.kind = CommandKind::Command;
    fiducials.params = object_schema(JSONObject{{"source", JSONObject{{"type", "string"}, {"title", "Source"}, {"enum", JSONArray::from_string_list(std::vector<std::string>{"auto", "file", "estimated"})}, {"default", "auto"}, {"description", "Where they come from."}}},
                                                {"file", file_property("The fiducials file for source file.")}});
    fiducials.result = result_schema("{\"source\", \"file\", \"mri_fiducials_mm\", \"fiducial_distances_mm\"}");
    fiducials.ui_hints = JSONObject{{"file_filters", JSONArray{JSONObject{{"name", "Fiducials"}, {"pattern", "fif"}}}}};
    fiducials.effects = EffectConfigure;
    fiducials.examples = {JSONObject{{"source", "estimated"}}, JSONObject{{"source", "file"}, {"file", "subjects/sample/bem/sample-fiducials.fif"}}};
    add_coreg(std::move(fiducials), "Set MRI fiducials", [this](const JSONObject& params, AnalyzeCoregistration& coreg) -> Outcome {
        if (m_session.subject().empty()) {
            return std::unexpected(CommandError{"not_found", "no subject is open", "open the subject first (analyze.subject.open)"});
        }
        const std::string source = params["source"].to_std_string().empty() ? std::string("auto") : params["source"].to_std_string();
        if (Expected<void> set = analyze_coreg_set_fiducials(coreg, m_session.subject().subjects_dir, m_session.subject().name, source,
                                                             path_from_utf8(params["file"].to_std_string()));
            !set) {
            return std::unexpected(error_of(set.error(), "estimated needs mri/transforms/talairach.xfm and mri/orig.mgz of recon-all"));
        }
        const JSONObject status = coreg.status();
        return JSONValue(JSONObject{{"source", coreg.fiducials_source},
                                    {"file", utf8_from_path(coreg.fiducials_file)},
                                    {"mri_fiducials_mm", status["mri_fiducials_mm"]},
                                    {"fiducial_distances_mm", status["fiducial_distances_mm"]}});
    });

    // One MRI fiducial picked on the scalp or in the MRI
    CommandEntry pick;
    pick.id = "analyze.coreg.fiducial";
    pick.label = "Pick an MRI fiducial";
    pick.description = "Sets one MRI fiducial to a point in MRI surface RAS, as a click on the scalp or in the MRI does while the Alignment panel picks it.";
    pick.kind = CommandKind::Interactive;
    pick.params = object_schema(JSONObject{{"fiducial", JSONObject{{"type", "string"}, {"enum", JSONArray::from_string_list(std::vector<std::string>{"lpa", "nasion", "rpa"})}, {"description", "The fiducial."}}},
                                           {"x", JSONObject{{"type", "number"}, {"x-unit", "mm"}, {"description", "Right, MRI surface RAS."}}},
                                           {"y", JSONObject{{"type", "number"}, {"x-unit", "mm"}, {"description", "Anterior, MRI surface RAS."}}},
                                           {"z", JSONObject{{"type", "number"}, {"x-unit", "mm"}, {"description", "Superior, MRI surface RAS."}}}},
                                {"fiducial", "x", "y", "z"});
    pick.result = result_schema("{\"fiducial\", \"mri_fiducials_mm\"}");
    pick.effects = EffectConfigure;
    pick.examples = {JSONObject{{"fiducial", "nasion"}, {"x", 2.6}, {"y", 99.8}, {"z", 40.8}}};
    add_coreg(std::move(pick), "Pick an MRI fiducial", [](const JSONObject& params, AnalyzeCoregistration& coreg) -> Outcome {
        const std::string name = params["fiducial"].to_std_string();
        const auto found = std::ranges::find(kFiducialNames, name);
        if (found == kFiducialNames.end()) {
            return std::unexpected(CommandError{"invalid_params", std::format("'{}' is no fiducial", name), "lpa, nasion or rpa"});
        }
        Eigen::Matrix3d fiducials = coreg.mri_fiducials.value_or(Eigen::Matrix3d::Zero());
        fiducials.row(found - kFiducialNames.begin()) = Eigen::RowVector3d(params["x"].to_double(), params["y"].to_double(), params["z"].to_double()) / 1000.0;
        coreg.mri_fiducials = fiducials;
        coreg.fiducials_source = "picked";
        if (coreg.fit) {
            coreg.fit->setMriFiducials(fiducials);
        }
        return JSONValue(JSONObject{{"fiducial", name}, {"mri_fiducials_mm", coreg.status()["mri_fiducials_mm"]}});
    });

    // The fit to the fiducials
    CommandEntry fitFiducials;
    fitFiducials.id = "analyze.coreg.fit_fiducials";
    fitFiducials.label = "Fit to the fiducials";
    fitFiducials.menu_path = "Alignment/Fit to the Fiducials";
    fitFiducials.description = "Fits the head to MRI transform to the fiducials as mne.coreg.Coregistration.fit_fiducials: the weighted closed form of Horn "
                               "(1987) maps the MRI fiducials onto the digitized LPA, nasion and RPA.";
    fitFiducials.kind = CommandKind::Command;
    fitFiducials.params = object_schema(weight_properties(false));
    fitFiducials.result = result_schema("{\"distances_mm\", \"fiducial_distances_mm\", \"done\"}");
    fitFiducials.effects = EffectConfigure;
    fitFiducials.examples = {JSONObject{}, JSONObject{{"nasion_weight", 1.0}}};
    add_coreg(std::move(fitFiducials), "Fit to the fiducials", [](const JSONObject& params, AnalyzeCoregistration& coreg) -> Outcome {
        if (!coreg.fit) {
            return std::unexpected(not_started());
        }
        const HeadToMriWeights weights = weights_of(params);
        coreg.fit->fitFiducials(weights.lpa, weights.nasion, weights.rpa);
        coreg.last_fit = "fiducials";
        const JSONObject status = coreg.status();
        return JSONValue(JSONObject{{"distances_mm", status["distances_mm"]}, {"fiducial_distances_mm", status["fiducial_distances_mm"]}});
    });

    // The ICP fit to the head shape, a job
    CommandEntry icp;
    icp.id = "analyze.coreg.fit_icp";
    icp.label = "Fit to the head shape (ICP)";
    icp.group = "Alignment";
    icp.menu_path = "Alignment/Fit to the Head Shape";
    icp.description = "Fits the head to MRI transform to the head shape as mne.coreg.Coregistration.fit_icp, without scaling: every iteration fits the head "
                      "shape, EEG and HPI points and the fiducials to their nearest scalp vertices (or the fiducials to the MRI fiducials with match "
                      "'matched') and it stops once a step moves at most 0.2 mm and turns at most 0.2 degrees. Runs as a job.";
    icp.params = [] {
        JSONObject properties = weight_properties(true);
        properties.insert("iterations", JSONObject{{"type", "integer"}, {"title", "Iterations"}, {"minimum", 1}, {"maximum", 200}, {"default", 20}, {"description", "The most iterations."}});
        properties.insert("match", JSONObject{{"type", "string"}, {"title", "Fiducials to"}, {"enum", JSONArray::from_string_list(std::vector<std::string>{"nearest", "matched"})}, {"default", "nearest"}, {"description", "What the digitized fiducials are fitted to: the nearest scalp vertex or the MRI fiducial."}});
        return object_schema(properties);
    }();
    icp.result = result_schema("{\"job\", \"label\"}; the job's result: {\"iterations\", \"distances_mm\", \"fiducial_distances_mm\", \"head_to_mri\", ...}");
    icp.effects = EffectConfigure;
    icp.examples = {JSONObject{}, JSONObject{{"iterations", 20}, {"nasion_weight", 2.0}}};
    add_job(std::move(icp), [this](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        if (!m_session.coregistration().active()) {
            return std::unexpected(not_started());
        }
        const AnalyzeCoregistration before = m_session.coregistration();
        auto state = std::make_shared<AnalyzeCoregistration>(before);
        const HeadToMriWeights weights = weights_of(params);
        const int iterations = static_cast<int>(params["iterations"].to_integer(20));
        state->fit->setFiducialMatch(params["match"].to_std_string() == "matched" ? HeadToMriFit::FiducialMatch::Matched : HeadToMriFit::FiducialMatch::Nearest);
        viz::JobPlan plan;
        plan.label = std::format("Fitting the head shape to the scalp of {}", m_session.subject().name);
        plan.work = [state, weights, iterations](const viz::JobContext& job) -> Outcome {
            const int done = state->fit->fitIcp(iterations, weights, [&job](int iteration, int most) {
                job.progress(static_cast<double>(iteration) / most, std::format("Iteration {} of at most {}", iteration, most));
                return !job.cancelled();
            });
            if (job.cancelled()) {
                return std::unexpected(CommandError{"cancelled", "the fit was cancelled", {}});
            }
            state->iterations = done;
            state->last_fit = "icp";
            return JSONValue(JSONObject{{"iterations", done}});
        };
        plan.finish = [this, state, before](const JSONValue&) -> Outcome {
            m_session.set_coregistration(*state);
            if (m_session.step() != "alignment") {
                m_session.set_step("alignment");
            }
            push_coreg_undo("analyze.coreg.fit_icp", "Fit to the head shape", before, *state);
            return JSONValue(state->status());
        };
        return plan;
    });

    // Head shape points far from the scalp left out
    CommandEntry omit;
    omit.id = "analyze.coreg.omit";
    omit.label = "Omit distant head shape points";
    omit.menu_path = "Alignment/Omit Distant Points\xE2\x80\xA6";
    omit.description = "Leaves out the head shape points farther from the scalp than a distance, as mne.coreg.Coregistration.omit_head_shape_points: every "
                       "point is measured again, so a larger distance brings points back; 0 takes every point again.";
    omit.kind = CommandKind::Command;
    omit.params = object_schema(JSONObject{{"distance", number_property("Distance", "The distance from the scalp; 0 takes every point.", 5.0, 0.0, 100.0, "mm")}});
    omit.result = result_schema("{\"omitted\", \"distance_mm\", \"distances_mm\"}");
    omit.effects = EffectConfigure;
    omit.examples = {JSONObject{{"distance", 5.0}}, JSONObject{{"distance", 0.0}}};
    add_coreg(std::move(omit), "Omit distant head shape points", [](const JSONObject& params, AnalyzeCoregistration& coreg) -> Outcome {
        if (!coreg.fit) {
            return std::unexpected(not_started());
        }
        const double distance = params["distance"].to_double(5.0) / 1000.0;
        if (distance <= 0.0) {
            coreg.fit->includeAllHeadShapePoints();
        } else {
            coreg.fit->omitHeadShapePoints(distance);
        }
        coreg.omit_distance = std::max(distance, 0.0);
        return JSONValue(JSONObject{{"omitted", coreg.fit->omittedCount()}, {"distance_mm", distance * 1000.0}, {"distances_mm", coreg.status()["distances_mm"]}});
    });

    // A nudge of the parameters
    CommandEntry nudge;
    nudge.id = "analyze.coreg.nudge";
    nudge.label = "Nudge the transform";
    nudge.description = "Moves and turns the MRI in head coordinates by small steps, as the parameters of mne coreg: the translation (mm) and the rotation "
                        "about x (right), y (anterior) and z (superior) in degrees are added to the current ones.";
    nudge.kind = CommandKind::Command;
    nudge.params = object_schema(JSONObject{{"dx", number_property("Right", "Translation to the right.", 0.0, -100.0, 100.0, "mm")},
                                            {"dy", number_property("Front", "Translation to the front.", 0.0, -100.0, 100.0, "mm")},
                                            {"dz", number_property("Up", "Translation up.", 0.0, -100.0, 100.0, "mm")},
                                            {"rx", number_property("Pitch (x)", "Rotation about x.", 0.0, -180.0, 180.0, "deg")},
                                            {"ry", number_property("Roll (y)", "Rotation about y.", 0.0, -180.0, 180.0, "deg")},
                                            {"rz", number_property("Yaw (z)", "Rotation about z.", 0.0, -180.0, 180.0, "deg")}});
    nudge.result = result_schema("{\"parameters\", \"distances_mm\"}");
    nudge.effects = EffectConfigure;
    nudge.examples = {JSONObject{{"dz", 1.0}}, JSONObject{{"rx", -2.0}}};
    add_coreg(std::move(nudge), "Nudge the transform", [](const JSONObject& params, AnalyzeCoregistration& coreg) -> Outcome {
        if (!coreg.fit) {
            return std::unexpected(not_started());
        }
        const Eigen::Vector3d rotation = coreg.fit->rotation() + Eigen::Vector3d(params["rx"].to_double(), params["ry"].to_double(), params["rz"].to_double()) * kDegree;
        const Eigen::Vector3d translation = coreg.fit->translation() + Eigen::Vector3d(params["dx"].to_double(), params["dy"].to_double(), params["dz"].to_double()) / 1000.0;
        coreg.fit->setParameters(rotation, translation);
        coreg.last_fit = "nudge";
        const JSONObject status = coreg.status();
        return JSONValue(JSONObject{{"parameters", status["parameters"]}, {"distances_mm", status["distances_mm"]}});
    });

    // The transform of a -trans.fif as the current one
    CommandEntry fromTrans;
    fromTrans.id = "analyze.coreg.trans";
    fromTrans.label = "Start from a transform";
    fromTrans.description = "Takes the head to MRI transform of a -trans.fif (or of the transform opened last) as the current one, e.g. to compare a fit with it "
                            "or to refine it; without digitized points it places what lies in head coordinates, and the points loaded later start from it.";
    fromTrans.kind = CommandKind::Dialog;
    fromTrans.params = object_schema(JSONObject{{"file", file_property("A -trans.fif; empty for the transform file opened last.")}});
    fromTrans.result = result_schema("{\"file\", \"distances_mm\"}");
    fromTrans.ui_hints = JSONObject{{"file_filters", JSONArray{JSONObject{{"name", "Transforms"}, {"pattern", "fif"}}}}};
    fromTrans.effects = EffectConfigure;
    fromTrans.examples = {JSONObject{{"file", "MEG/sample/sample_audvis_raw-trans.fif"}}};
    add_coreg(std::move(fromTrans), "Start from a transform", [this](const JSONObject& params, AnalyzeCoregistration& coreg) -> Outcome {
        std::filesystem::path file = path_from_utf8(params["file"].to_std_string());
        if (file.empty()) {
            if (const AnalyzeSession::File* trans = m_session.latest_of_subject(AnalyzeFileKind::Transform)) {
                file = trans->content->path;
            }
        }
        if (file.empty()) {
            return std::unexpected(CommandError{"not_found", "no transform file is open", "give a -trans.fif"});
        }
        Expected<Transform> trans = read_trans(file, FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
        if (!trans) {
            return std::unexpected(error_of(trans.error(), "a -trans.fif holds the head to MRI transform"));
        }
        // The fit holds the transform while points are loaded; the distances need them
        if (coreg.fit) {
            coreg.fit->setHeadToMri(trans->trans.cast<double>());
        } else {
            coreg.transform = trans->trans.cast<double>();
        }
        coreg.transform_file = file;
        coreg.last_fit = "trans";
        return JSONValue(JSONObject{{"file", utf8_from_path(file)}, {"distances_mm", coreg.fit ? coreg.status()["distances_mm"] : JSONValue(nullptr)}});
    });

    CommandEntry reset;
    reset.id = "analyze.coreg.reset";
    reset.label = "Reset the transform";
    reset.description = "Resets the head to MRI transform to the identity and takes every head shape point again, as mne.coreg.Coregistration.reset; without "
                        "points it drops the transform taken from a -trans.fif.";
    reset.kind = CommandKind::Command;
    reset.params = object_schema();
    reset.result = result_schema("{\"done\"}");
    reset.effects = EffectConfigure;
    add_coreg(std::move(reset), "Reset the transform", [](const JSONObject&, AnalyzeCoregistration& coreg) -> Outcome {
        if (!coreg.fit && !coreg.transform) {
            return std::unexpected(no_transform());
        }
        coreg.transform.reset();
        coreg.transform_file.clear();
        if (!coreg.fit) {
            coreg.last_fit.clear();
            return JSONValue(JSONObject());
        }
        coreg.fit->reset();
        coreg.omit_distance = 0.0;
        coreg.last_fit.clear();
        return JSONValue(JSONObject());
    });

    // The transform written as -trans.fif and opened
    CommandEntry save;
    save.id = "analyze.coreg.save";
    save.label = "Save the transform";
    save.group = "Alignment";
    save.menu_path = "Alignment/Save -trans.fif\xE2\x80\xA6";
    save.description = "Writes the head to MRI transform as a -trans.fif (mne.write_trans), by default <subject>-trans.fif next to the measurement, and opens it "
                       "for the forward solution.";
    save.kind = CommandKind::Dialog;
    save.params = object_schema(JSONObject{{"file", file_property("The file; empty for <subject>-trans.fif next to the measurement.")}, {"overwrite", overwrite_property()}});
    save.result = result_schema("{\"file\", \"id\"}");
    save.ui_hints = JSONObject{{"file_filters", JSONArray{JSONObject{{"name", "Transforms"}, {"pattern", "fif"}}}}};
    save.effects = EffectWriteFile;
    save.examples = {JSONObject{{"file", "sample-trans.fif"}, {"overwrite", true}}};
    save.handler = [this](const JSONObject& params) -> CommandOutcome {
        const AnalyzeCoregistration& coreg = m_session.coregistration();
        const std::optional<Transform> headToMri = coreg.head_to_mri();
        if (!headToMri) {
            return std::unexpected(no_transform());
        }
        std::filesystem::path file = path_from_utf8(params["file"].to_std_string());
        if (file.empty()) {
            if (coreg.digitization.empty()) {
                return std::unexpected(CommandError{"invalid_params", "no digitized points are loaded to write the transform next to", "give the file"});
            }
            file = coreg.digitization.parent_path() / path_from_utf8(m_session.subject().name + "-trans.fif");
        }
        std::error_code error;
        if (std::filesystem::exists(file, error) && !params["overwrite"].to_bool(false)) {
            return std::unexpected(CommandError{"exists", std::format("{} exists", utf8_from_path(file)), "Allow overwrite, or give another file."});
        }
        if (Expected<void> written = write_trans(file, *headToMri); !written) {
            return std::unexpected(error_of(written.error()));
        }
        JSONObject json{{"file", utf8_from_path(file)}};
        if (Expected<std::vector<std::string>> opened = m_session.open_file(file); opened) {
            json.insert("id", opened->front());
        }
        return JSONValue(json);
    };
    add(std::move(save));

    // The MRI fiducials written
    CommandEntry saveFiducials;
    saveFiducials.id = "analyze.coreg.fiducials.save";
    saveFiducials.label = "Save the MRI fiducials";
    saveFiducials.group = "Alignment";
    saveFiducials.description = "Writes the MRI fiducials as mne.io.write_fiducials does, by default to bem/<subject>-fiducials.fif, which the next "
                                "coregistration of the subject takes.";
    saveFiducials.kind = CommandKind::Dialog;
    saveFiducials.params = object_schema(JSONObject{{"file", file_property("The file; empty for bem/<subject>-fiducials.fif of the subject.")}, {"overwrite", overwrite_property()}});
    saveFiducials.result = result_schema("{\"file\"}");
    saveFiducials.ui_hints = JSONObject{{"file_filters", JSONArray{JSONObject{{"name", "Fiducials"}, {"pattern", "fif"}}}}};
    saveFiducials.effects = EffectWriteFile;
    saveFiducials.examples = {JSONObject{{"file", "subjects/sample/bem/sample-fiducials.fif"}, {"overwrite", true}}};
    saveFiducials.handler = [this, subject_dir](const JSONObject& params) -> CommandOutcome {
        const AnalyzeCoregistration& coreg = m_session.coregistration();
        if (!coreg.mri_fiducials) {
            return std::unexpected(CommandError{"not_found", "the MRI fiducials are not known", "set them first (analyze.coreg.fiducials)"});
        }
        std::filesystem::path file = path_from_utf8(params["file"].to_std_string());
        if (file.empty()) {
            if (m_session.subject().empty()) {
                return std::unexpected(CommandError{"not_found", "no subject is open", "give the file"});
            }
            file = subject_dir() / "bem" / path_from_utf8(m_session.subject().name + "-fiducials.fif");
        }
        std::error_code error;
        if (std::filesystem::exists(file, error) && !params["overwrite"].to_bool(false)) {
            return std::unexpected(CommandError{"exists", std::format("{} exists", utf8_from_path(file)), "Allow overwrite, or give another file."});
        }
        if (Expected<void> written = write_mri_fiducials(file, *coreg.mri_fiducials); !written) {
            return std::unexpected(error_of(written.error()));
        }
        AnalyzeCoregistration updated = coreg;
        updated.fiducials_file = file;
        m_session.set_coregistration(std::move(updated));
        return JSONValue(JSONObject{{"file", utf8_from_path(file)}});
    };
    add(std::move(saveFiducials));

    CommandEntry status;
    status.id = "analyze.coreg.status";
    status.label = "Coregistration status";
    status.group = "Alignment";
    status.description = "The coregistration: its files, the points, the head to MRI transform and its parameters, the distances of the points to the scalp "
                         "(mean, median and maximum, per kind, as Coregistration.compute_dig_mri_distances), the MRI fiducials and where the digitized "
                         "ones land in the MRI; with points, every point with its position and distance.";
    status.kind = CommandKind::Status;
    status.params = object_schema(JSONObject{{"points", JSONObject{{"type", "boolean"}, {"default", false}, {"description", "Whether every point is listed."}}}});
    status.result = result_schema("{\"active\", \"digitization\", \"scalp\", \"head_to_mri\", \"parameters\", \"points\", \"distances_mm\", \"distances_by_kind_mm\", "
                                  "\"mri_fiducials_mm\", \"fiducials_in_mri_mm\", \"fiducial_distances_mm\", \"mri_fiducials_off_scalp_mm\", \"point_list\"}");
    status.effects = EffectObserve;
    status.examples = {JSONObject{}, JSONObject{{"points", true}}};
    status.handler = [this](const JSONObject& params) -> CommandOutcome {
        return JSONValue(m_session.coregistration().status(params["points"].to_bool(false)));
    };
    add(std::move(status));
}
