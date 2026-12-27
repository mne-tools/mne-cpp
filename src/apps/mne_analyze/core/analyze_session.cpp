//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_session.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnalyzeSession: the document of MNE Analyze and the operations of its commands.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_session.h"
#include "analyze_inverse.h"

#include <mne/fs/fs.h>
#include <mne/fwd/fwd.h>
#include <mne/inv/inv.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/LU>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** Layers of the brain scene and whether they are shown at first. */
const std::vector<std::pair<std::string, bool>>& layer_defaults()
{
    static const std::vector<std::pair<std::string, bool>> layers = {
        {"cortex", true}, {"annotation", false}, {"estimate", true}, {"dipoles", true}, {"sensors", false}, {"digitizer", true}, {"helmet", false}, {"bem", false}, {"source_space", false}, {"field", false}, {"network", true}, {"mri", true}, {"electrodes", true}, {"video", true}};
    return layers;
}

JSONArray mm_array(const Eigen::Vector3d& metres)
{
    return JSONArray{metres.x() * 1000.0, metres.y() * 1000.0, metres.z() * 1000.0};
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

const std::vector<AnalyzeStep>& mne::analyze_steps()
{
    static const std::vector<AnalyzeStep> steps = {
        {"data", "Data", "Open a subject, measurements and results, and inspect every file: its structure, metadata and a view of it.", "A1", true,
         "mne.io.read_raw_fif, mne.read_evokeds, mne.read_source_estimate"},
        {"anatomy", "Anatomy",
         "The source space on the white matter surface and the BEM model and solution of the subject's skull and scalp, from the FreeSurfer "
         "reconstruction (mne_setup_source_space, mne_watershed_bem, mne_setup_forward_model).",
         "A2", true, "mne.setup_source_space, mne.make_bem_model, mne.make_bem_solution, mne.bem.make_watershed_bem, mne.bem.make_scalp_surfaces"},
        {"alignment", "Alignment",
         "The head and MRI coordinate frames aligned as mne coreg does: the digitized points of a measurement fitted to the fiducials and the scalp "
         "(MRI fiducials of the subject, picked, or estimated through fsaverage), head shape points far from the scalp left out, nudged, and written "
         "as -trans.fif (the coordinate alignment of MNE-C's mne_analyze; it replaces MNE Align).",
         "A3", true, "mne.coreg.Coregistration, mne.coreg.get_mni_fiducials, mne.gui.coregistration, mne.write_trans"},
        {"forward", "Forward",
         "The forward solution: the MEG and EEG fields of every source of the source space through the BEM, sources closer than 5 mm to the inner "
         "skull omitted (mne_forward_solution, mne_do_forward_solution).",
         "A4", true, "mne.make_forward_solution"},
        {"covariance", "Covariance",
         "The noise covariance of the pre-stimulus part of epochs or of an empty-room recording, regularised (mne_process_raw --cov, mne_inverse_operator --magreg).",
         "A4", true, "mne.compute_covariance, mne.compute_raw_covariance, mne.cov.regularize"},
        {"inverse", "Inverse", "The inverse operator from the forward solution and the noise covariance: loose orientations, depth weighting (mne_inverse_operator).",
         "A4", true, "mne.minimum_norm.make_inverse_operator"},
        {"results", "Results", "Source estimates (MNE, dSPM, sLORETA, eLORETA) on the cortex, evoked responses and the MRI, picked and compared.", "A1", true,
         "mne.minimum_norm.apply_inverse"},
        {"labels", "Labels",
         "The estimate in labels of a parcellation (aparc): the time course of each label as the mean, the mean with the signs of the sources flipped "
         "by their normals, the first principal component or the largest value (mne_label_tc).",
         "A4", true, "mne.read_labels_from_annot, mne.extract_label_time_course"},
        {"morph", "Morph",
         "The estimate morphed to another subject, fsaverage by default: smoothed on the subject's surface and taken to the icosahedron vertices of "
         "the other subject through their registered spheres (mne_make_movie --morph).",
         "A4", true, "mne.compute_source_morph, mne.SourceMorph.apply"},
        {"movie", "Movie", "The estimate over time on the cortex, frame by frame from a start to an end time, written as PNG frames and an animated PNG (mne_make_movie).",
         "A4", true, "mne.viz.Brain.save_movie"},
        {"dipoles", "Dipoles",
         "Equivalent current dipoles fitted to the evoked responses, one at each time of a window, through the BEM or a sphere with the noise covariance "
         "(mne_dipole_fit); their place in the MRI, orientation, amplitude, goodness of fit and confidence volume; .dip and .bdip files; several dipoles "
         "at once with RAP-MUSIC or TRAP-MUSIC.",
         "A5", true, "mne.fit_dipole, mne.read_dipole, mne.Dipole.save, mne.beamformer.rap_music, mne.beamformer.trap_music"},
    };
    return steps;
}

//=============================================================================================================

Expected<BEMSurface> mne::read_analyze_head_surface(const std::filesystem::path& subjects_dir, const std::string& subject)
{
    const std::filesystem::path bem = subjects_dir / path_from_utf8(subject) / "bem";
    const auto head_of = [](const std::filesystem::path& file) -> std::optional<BEMSurface> {
        Expected<BEMSurfaceSet> surfaces = BEMSurfaceSet::read(file);
        if (!surfaces) {
            return std::nullopt;
        }
        for (const BEMSurface& surface : *surfaces) {
            if (surface.id == FIFFV_BEM_SURF_ID_HEAD) {
                return surface;
            }
        }
        return std::nullopt;
    };
    std::error_code error;
    for (const char* source : {"bem", "head"}) {
        // The file of that name, else every <subject>*<source>.fif in sorted order, as MNE-Python's glob
        const std::filesystem::path named = bem / path_from_utf8(std::format("{}-{}.fif", subject, source));
        if (std::filesystem::exists(named, error)) {
            if (std::optional<BEMSurface> head = head_of(named)) {
                return *head;
            }
            continue;
        }
        std::vector<std::filesystem::path> matches;
        for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(bem, error)) {
            const std::string file = utf8_from_path(entry.path().filename());
            if (file.starts_with(subject) && file.ends_with(std::format("{}.fif", source))) {
                matches.push_back(entry.path());
            }
        }
        std::ranges::sort(matches);
        for (const std::filesystem::path& match : matches) {
            if (std::optional<BEMSurface> head = head_of(match)) {
                return *head;
            }
        }
    }
    return fail(ErrorCode::NotFound, "{} has no head surface (<subject>-head.fif or a BEM with the head)", utf8_from_path(bem));
}

//=============================================================================================================

const std::vector<std::string>& mne::analyze_view_directions()
{
    static const std::vector<std::string> directions{"lateral", "medial", "dorsal", "ventral", "rostral", "caudal"};
    return directions;
}

//=============================================================================================================

const std::vector<std::string>& mne::analyze_surface_types()
{
    static const std::vector<std::string> types{"pial", "white", "inflated", "sphere", "orig", "smoothwm"};
    return types;
}

//=============================================================================================================

AnalyzePlaybackStep mne::analyze_playback_step(const AnalyzeViewState& view, const AnalyzeTimeline& timeline, double elapsed)
{
    const double span = timeline.tmax - timeline.tmin;
    if (span <= 0.0 || timeline.tstep <= 0.0) {
        return {timeline.tmin, true};
    }
    // A time outside the timeline starts at its first sample
    if (view.time < timeline.tmin - 0.5 * timeline.tstep || view.time > timeline.tmax + 0.5 * timeline.tstep) {
        return {timeline.tmin, false};
    }
    const double speed = std::clamp(view.speed, 0.25, 4.0);
    const double rate = view.realtime ? speed : kAnalyzePlaybackSamplesPerSecond * speed * timeline.tstep;
    const double next = view.time + std::max(elapsed, 0.0) * rate;
    if (next <= timeline.tmax) {
        return {next, false};
    }
    if (!view.loop) {
        return {timeline.tmax, true};
    }
    // After the last sample comes the first: the period is the span and one step
    return {timeline.tmin + std::fmod(next - timeline.tmin, span + timeline.tstep), false};
}

//=============================================================================================================

const std::vector<std::string>& mne::analyze_layer_names()
{
    static const std::vector<std::string> names = [] {
        std::vector<std::string> list;
        for (const auto& [name, shown] : layer_defaults()) {
            list.push_back(name);
        }
        return list;
    }();
    return names;
}

Expected<AnalyzeSubject> mne::load_analyze_subject(const std::filesystem::path& subjects_dir, const std::string& subject)
{
    const std::filesystem::path folder = subjects_dir / path_from_utf8(subject);
    std::error_code error;
    if (subject.empty() || !std::filesystem::is_directory(folder / "surf", error)) {
        return fail(ErrorCode::NotFound, "{} is no FreeSurfer subject (it has no surf folder)", utf8_from_path(folder));
    }
    AnalyzeSubject opened;
    opened.subjects_dir = subjects_dir;
    opened.name = subject;
    for (int hemi = 0; hemi < 2; ++hemi) {
        const std::string prefix = hemi == 0 ? "lh" : "rh";
        for (const std::string& type : analyze_surface_types()) {
            const std::filesystem::path file = folder / "surf" / path_from_utf8(prefix + "." + type);
            if (!std::filesystem::exists(file, error)) {
                continue;
            }
            auto surface = std::make_shared<FreeSurferSurface>();
            if (FreeSurferSurface::read(file, *surface, true) && !surface->empty()) {
                opened.surfaces[prefix + "_" + type] = std::move(surface);
            }
        }
        const std::filesystem::path aparc = folder / "label" / path_from_utf8(prefix + ".aparc.annot");
        auto annotation = std::make_shared<FreeSurferAnnotation>();
        if (std::filesystem::exists(aparc, error) && FreeSurferAnnotation::read(aparc, *annotation) && !annotation->empty()) {
            opened.aparc.at(static_cast<std::size_t>(hemi)) = std::move(annotation);
        }
    }
    if (opened.surfaces.empty()) {
        return fail(ErrorCode::NotFound, "{} has no pial, white, inflated, sphere, orig or smoothwm surface", utf8_from_path(folder / "surf"));
    }
    // The views face the subject's Talairach-aligned axes, as mne.viz.Brain's; the MRI axes without talairach.xfm
    if (const Expected<Eigen::Matrix4d> rigid = estimate_talairach_rigid(subjects_dir, subject)) {
        opened.talairach_rotation = rigid->topLeftCorner<3, 3>();
    }
    return opened;
}

//=============================================================================================================

JSONObject AnalyzeLabelCourses::to_json() const
{
    JSONArray list;
    for (std::size_t l = 0; l < labels.size(); ++l) {
        for (std::size_t m = 0; m < modes.size(); ++m) {
            const Eigen::RowVectorXd values = course(l, m);
            Eigen::Index first = 0;
            while (first < times.size() && times(first) < 0.0f) {
                ++first;
            }
            Eigen::Index at = first;
            if (first < values.size()) {
                values.tail(values.size() - first).cwiseAbs().maxCoeff(&at);
                at += first;
            }
            list.append(JSONObject{{"label", labels[l]},
                                   {"mode", modes[m]},
                                   {"sources", l < sources.size() ? sources[l] : 0},
                                   {"peak_sample", static_cast<std::int64_t>(at)},
                                   {"peak_time", at < times.size() ? static_cast<double>(times(at)) : 0.0},
                                   {"peak_value", at < values.size() ? values(at) : 0.0}});
        }
    }
    return JSONObject{{"parcellation", parcellation},
                      {"labels", JSONArray::from_string_list(labels)},
                      {"modes", JSONArray::from_string_list(modes)},
                      {"method", method},
                      {"condition", condition},
                      {"pick_ori", normal ? "normal" : "none"},
                      {"samples", static_cast<std::int64_t>(courses.cols())},
                      {"courses", list}};
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

AnalyzeViewState::AnalyzeViewState()
{
    for (const auto& [name, shown] : layer_defaults()) {
        layers[name] = shown;
    }
    for (const char* layer : {"head", "outer_skull", "inner_skull"}) {
        bem_layers[layer] = true;
    }
    for (const char* type : {"meg", "eeg"}) {
        sensor_types[type] = true;
    }
    for (const char* kind : {"cardinal", "hpi", "eeg", "extra"}) {
        digitizer_kinds[kind] = true;
    }
}

//=============================================================================================================

JSONObject AnalyzeViewState::to_json() const
{
    const auto flags = [](const std::map<std::string, bool>& map) {
        JSONObject json;
        for (const auto& [name, shown] : map) {
            json.insert(name, shown);
        }
        return json;
    };
    const JSONObject layerJson = flags(layers);
    return JSONObject{{"surface", surface},
                      {"hemisphere", hemisphere},
                      {"preset", preset},
                      {"time", time},
                      {"auto_thresholds", auto_thresholds},
                      {"thresholds", JSONArray{thresholds[0], thresholds[1], thresholds[2]}},
                      {"colormap", colormap},
                      {"layers", layerJson},
                      {"crosshair", JSONArray{crosshair[0], crosshair[1], crosshair[2]}},
                      {"condition", condition},
                      {"playing", playing},
                      {"speed", speed},
                      {"realtime", realtime},
                      {"loop", loop},
                      {"cortex_shading", cortex_shading},
                      {"bem_shading", bem_shading},
                      {"bem_color", bem_color},
                      {"bem_layers", flags(bem_layers)},
                      {"sensor_types", flags(sensor_types)},
                      {"digitizer_kinds", flags(digitizer_kinds)},
                      {"field_meg", field_meg},
                      {"field_eeg", field_eeg},
                      {"field_meg_surface", field_meg_surface},
                      {"field_contours", field_contours},
                      {"network_threshold", network_threshold},
                      {"network_colormap", network_colormap},
                      {"views", views},
                      {"viewport_presets", JSONArray{viewport_presets[0], viewport_presets[1], viewport_presets[2], viewport_presets[3]}}};
}

//=============================================================================================================

void AnalyzeViewState::merge(const JSONObject& json)
{
    surface = std::string(json["surface"].to_string(surface));
    hemisphere = std::string(json["hemisphere"].to_string(hemisphere));
    preset = std::string(json["preset"].to_string(preset));
    time = json["time"].to_double(time);
    auto_thresholds = json["auto_thresholds"].to_bool(auto_thresholds);
    // A map mne_viz does not have keeps the one shown
    if (const std::string map(json["colormap"].to_string(colormap)); map == "auto" || viz::colormap_from_name(map)) {
        colormap = map;
    }
    condition = static_cast<int>(json["condition"].to_integer(condition));
    // A session opens paused
    playing = false;
    speed = std::clamp(json["speed"].to_double(speed), 0.25, 4.0);
    realtime = json["realtime"].to_bool(realtime);
    loop = json["loop"].to_bool(loop);
    const JSONArray limits = json["thresholds"].to_array(JSONArray());
    for (std::size_t i = 0; i < 3 && i < limits.size(); ++i) {
        thresholds.at(i) = limits.at(i).to_double(thresholds.at(i));
    }
    const JSONArray point = json["crosshair"].to_array(JSONArray());
    for (std::size_t i = 0; i < 3 && i < point.size(); ++i) {
        crosshair.at(i) = point.at(i).to_double(crosshair.at(i));
    }
    // Known flags only, each keeping its value when missing
    const auto merge_flags = [](std::map<std::string, bool>& map, const JSONObject& flags) {
        for (const auto& [name, shown] : flags) {
            if (map.contains(name)) {
                map[name] = shown.to_bool(map[name]);
            }
        }
    };
    merge_flags(layers, json["layers"].to_object(JSONObject()));
    merge_flags(bem_layers, json["bem_layers"].to_object(JSONObject()));
    merge_flags(sensor_types, json["sensor_types"].to_object(JSONObject()));
    merge_flags(digitizer_kinds, json["digitizer_kinds"].to_object(JSONObject()));
    const auto one_of = [&json](const char* key, std::string& value, std::initializer_list<std::string_view> names) {
        const std::string read(json[key].to_string(value));
        if (std::ranges::find(names, std::string_view(read)) != names.end()) {
            value = read;
        }
    };
    one_of("cortex_shading", cortex_shading, {"standard", "holographic", "anatomical", "xray"});
    one_of("bem_shading", bem_shading, {"standard", "holographic", "anatomical", "xray"});
    one_of("bem_color", bem_color, {"layers", "fixed"});
    one_of("field_meg_surface", field_meg_surface, {"helmet", "scalp"});
    field_meg = json["field_meg"].to_bool(field_meg);
    field_eeg = json["field_eeg"].to_bool(field_eeg);
    field_contours = json["field_contours"].to_bool(field_contours);
    network_threshold = std::clamp(json["network_threshold"].to_double(network_threshold), 0.0, 1.0);
    if (const std::string map(json["network_colormap"].to_string(network_colormap)); viz::colormap_from_name(map)) {
        network_colormap = map;
    }
    views = std::clamp(static_cast<int>(json["views"].to_integer(views)), 1, 4);
    const JSONArray presets = json["viewport_presets"].to_array(JSONArray());
    for (std::size_t i = 0; i < viewport_presets.size() && i < presets.size(); ++i) {
        std::string read(presets.at(i).to_string(viewport_presets.at(i)));
        if (std::ranges::find(analyze_view_directions(), read) != analyze_view_directions().end()) {
            viewport_presets.at(i) = std::move(read);
        }
    }
    if (std::ranges::find(analyze_surface_types(), surface) == analyze_surface_types().end()) {
        surface = "inflated";
    }
}

//=============================================================================================================

std::filesystem::path AnalyzeSubject::t1() const
{
    return empty() ? std::filesystem::path() : subjects_dir / path_from_utf8(name) / "mri" / "T1.mgz";
}

//=============================================================================================================

JSONObject AnalyzePeak::to_json() const
{
    return JSONObject{{"time", time},
                      {"sample", sample},
                      {"hemisphere", std::string(hemisphere == 0 ? "lh" : "rh")},
                      {"vertex", vertex},
                      {"value", value},
                      {"label", label},
                      {"position_mm", mm_array(position)},
                      {"frame", "MRI (surface RAS)"}};
}

//=============================================================================================================

JSONObject AnalyzePick::to_json() const
{
    JSONObject json{{"hemisphere", std::string(hemisphere == 0 ? "lh" : "rh")},
                    {"vertex", vertex},
                    {"surface", surface},
                    {"label", label},
                    {"position_mm", mm_array(position)},
                    {"frame", "MRI (surface RAS)"}};
    if (scanner) {
        json.insert("scanner_ras_mm", mm_array(*scanner));
    }
    if (voxel) {
        json.insert("voxel", JSONArray{voxel->x(), voxel->y(), voxel->z()});
    }
    json.insert("value", value ? JSONValue(*value) : JSONValue(nullptr));
    return json;
}

//=============================================================================================================

AnalyzeSession::AnalyzeSession() = default;

//=============================================================================================================

int AnalyzeSession::add_listener(std::function<void(Change change)> listener)
{
    const int id = m_nextListener++;
    m_listeners[id] = std::move(listener);
    return id;
}

//=============================================================================================================

void AnalyzeSession::remove_listener(int id)
{
    m_listeners.erase(id);
}

//=============================================================================================================

void AnalyzeSession::notify(Change change)
{
    ++m_revision;
    if (change == Change::Estimate) {
        m_autoThresholds.reset();
    }
    const auto listeners = m_listeners;
    for (const auto& [id, listener] : listeners) {
        if (listener) {
            listener(change);
        }
    }
}

//=============================================================================================================

Expected<void> AnalyzeSession::open_subject(const std::filesystem::path& subjects_dir, const std::string& subject)
{
    Expected<AnalyzeSubject> opened = load_analyze_subject(subjects_dir, subject);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    const std::string previous = m_subject.name;
    m_subject = std::move(*opened);
    const std::string& name = m_subject.name;
    m_subjectNotes.clear();
    m_t1.reset();
    m_t1Path.clear();
    m_morphOther.reset();
    m_morphShown = false;
    // What was opened before any subject belongs to this one; what belongs to another is not used on it (D45)
    for (File& f : m_files) {
        const AnalyzeFileKind kind = f.content->kind;
        const bool placing = kind == AnalyzeFileKind::Transform || kind == AnalyzeFileKind::Forward || kind == AnalyzeFileKind::Inverse;
        if (placing && f.subject.empty()) {
            f.subject = name;
        } else if (placing && f.subject != name) {
            add_subject_note(std::format("{} belongs to {}: not used for {}", utf8_from_path(f.content->path.filename()), f.subject, name));
        }
    }
    // The coregistration fits the scalp of the subject it was made for
    if (!previous.empty() && previous != name && (m_coreg.active() || m_coreg.transform || m_coreg.mri_fiducials)) {
        m_coreg = AnalyzeCoregistration();
        add_subject_note(std::format("The coregistration of {} is reset for {}", previous, name));
        notify(Change::Coregistration);
    }
    // An estimate on another subject's cortex is not shown on this one; the Morph step morphs it
    const bool otherCortex = m_estimate && m_estimate->subject != name;
    if (otherCortex) {
        add_subject_note(std::format("The {} estimate of {} is not drawn on {}: morph it (Morph step) or open {} again",
                                     m_estimate->method == "file" ? utf8_from_path(m_estimate->files[0].empty() ? m_estimate->files[1].filename() : m_estimate->files[0].filename())
                                                                  : m_estimate->method,
                                     m_estimate->subject, name, m_estimate->subject));
        m_estimate.reset();
        m_labels.reset();
        m_network.reset();
    }
    notify(Change::Subject);
    // An estimate file of this subject shows
    if (!m_estimate) {
        for (auto it = m_files.rbegin(); it != m_files.rend(); ++it) {
            if (it->content->kind == AnalyzeFileKind::SourceEstimate && it->subject == name && load_estimate_files(*it)) {
                return {};
            }
        }
    }
    if (otherCortex) {
        notify(Change::Estimate);
        notify(Change::Labels);
    }
    return {};
}

//=============================================================================================================

std::string AnalyzeSession::add_file(std::shared_ptr<const AnalyzeFileContent> content, const std::string& project, const std::string& subject)
{
    File file;
    file.id = m_reopenedId.empty() ? std::format("f{}", m_nextFile++) : std::exchange(m_reopenedId, {});
    file.subject = subject_of(*content, subject);
    std::error_code error;
    file.modified = std::filesystem::last_write_time(content->path, error);
    file.content = std::move(content);
    file.project = project;
    m_files.push_back(file);
    return file.id;
}

//=============================================================================================================

void AnalyzeSession::add_subject_note(std::string note)
{
    m_subjectNotes.push_back(std::move(note));
    ++m_subjectNotesSerial;
}

//=============================================================================================================

std::string AnalyzeSession::subject_of(const AnalyzeFileContent& content, const std::string& given) const
{
    switch (content.kind) {
        case AnalyzeFileKind::SourceEstimate:
            // As MNE-Python's stc.subject: named by a -stc.h5, given, or unknown (an .stc names none)
            if (content.estimate && !content.estimate->subject.empty()) {
                return content.estimate->subject;
            }
            return given;
        case AnalyzeFileKind::Transform:
        case AnalyzeFileKind::Forward:
        case AnalyzeFileKind::Inverse:
            return given.empty() ? m_subject.name : given;
        default:
            return {};
    }
}

//=============================================================================================================

Expected<std::vector<std::string>> AnalyzeSession::open_file(const std::filesystem::path& path, AnalyzeFileKind kind, const std::string& subject)
{
    m_subjectNotes.clear();
    // A file opened again replaces the one open; a subject given names it
    std::error_code error;
    const std::filesystem::path absolute = std::filesystem::absolute(path, error).lexically_normal();
    for (auto it = m_files.begin(); it != m_files.end(); ++it) {
        if (it->content->path == absolute && (kind == AnalyzeFileKind::Unknown || it->content->kind == kind)) {
            // Written again since it was read, e.g. a BEM model made again with other conductivities: read again, and
            // it is the one opened last
            if (const std::filesystem::file_time_type modified = std::filesystem::last_write_time(absolute, error); !error && modified != it->modified) {
                Expected<AnalyzeFileContent> reread = read_analyze_file(absolute, it->content->kind);
                if (!reread) {
                    return std::unexpected(reread.error());
                }
                File again = *it;
                again.content = std::make_shared<const AnalyzeFileContent>(std::move(*reread));
                again.modified = modified;
                again.processing = {};
                m_files.erase(it);
                m_files.push_back(std::move(again));
                notify(Change::Files);
                it = std::prev(m_files.end());
            }
            const File& open = *it;
            const std::string id = open.id;
            if (!subject.empty() && open.subject != subject) {
                if (Expected<void> named = set_file_subject(id, subject); !named) {
                    return std::unexpected(named.error());
                }
            }
            m_selected = id;
            notify(Change::Selection);
            return std::vector<std::string>{id};
        }
    }
    Expected<AnalyzeFileContent> read = read_analyze_file(absolute, kind);
    if (!read) {
        return std::unexpected(read.error());
    }
    auto content = std::make_shared<const AnalyzeFileContent>(std::move(*read));
    if (content->kind == AnalyzeFileKind::SourceEstimate && content->estimate && !content->estimate->subject.empty() && !subject.empty() && content->estimate->subject != subject) {
        return fail(ErrorCode::InvalidArgument, "{} is an estimate of {}, not of {}", utf8_from_path(absolute.filename()), content->estimate->subject, subject);
    }
    std::vector<std::string> ids{add_file(content, {}, subject)};
    if (content->kind == AnalyzeFileKind::Project) {
        Project project = *content->project;
        std::vector<std::string> missing;
        for (const AnalyzeProjectFile& member : resolve_analyze_project_files(project, absolute, analyze_project_extraction_root(project), &missing)) {
            // A file already open stays as it is, once
            const std::filesystem::path memberPath = std::filesystem::absolute(member.path, error).lexically_normal();
            if (const auto open = std::ranges::find(m_files, memberPath, [](const File& f) { return f.content->path; }); open != m_files.end()) {
                ids.push_back(open->id);
                continue;
            }
            Expected<AnalyzeFileContent> part = read_analyze_file(member.path, analyze_kind_of_role(member.role));
            if (!part) {
                part = read_analyze_file(member.path);
            }
            if (part) {
                ids.push_back(add_file(std::make_shared<const AnalyzeFileContent>(std::move(*part)), ids.front(), subject));
                set_processing(ids.back(), member.processing);
            }
        }
    }
    if (content->kind == AnalyzeFileKind::SourceEstimate) {
        const std::filesystem::path partner = analyze_stc_partner(absolute);
        const bool partnerOpen = std::ranges::any_of(m_files, [&partner](const File& f) { return f.content->path == partner; });
        if (!partner.empty() && !partnerOpen && std::filesystem::exists(partner, error)) {
            if (Expected<AnalyzeFileContent> other = read_analyze_file(partner, AnalyzeFileKind::SourceEstimate)) {
                ids.push_back(add_file(std::make_shared<const AnalyzeFileContent>(std::move(*other)), {}, file(ids.front())->subject));
            }
        }
    }
    m_selected = ids.front();
    notify(Change::Files);
    // The dipoles of a file opened are those of the Dipoles step while it has none (analyze.dipoles.list), as
    // analyze.dipoles.load reads them
    if (content->kind == AnalyzeFileKind::Dipoles && content->dipoles && content->dipoles->size() > 0 && (!m_dipoles || m_dipoles->set.empty())) {
        AnalyzeDipoles fromFile;
        fromFile.set = *content->dipoles;
        fromFile.method = "file";
        fromFile.file = absolute;
        fromFile.selected = fromFile.best();
        set_dipoles(std::move(fromFile));
    }
    // An estimate read from files is shown as it opens, on its own subject; that of a project too
    std::vector<std::filesystem::path> tried;
    for (const std::string& id : ids) {
        const File* opened = file(id);
        // The other hemisphere's file is the same estimate
        if (opened != nullptr && opened->content->kind == AnalyzeFileKind::SourceEstimate && std::ranges::find(tried, opened->content->path) == tried.end()) {
            tried.push_back(analyze_stc_partner(opened->content->path));
            const Expected<void> shown = load_estimate_files(*opened);
            if (shown) {
                break;
            }
            add_subject_note(shown.error().what());
        }
    }
    // What was not drawn, for the window to say
    if (!m_subjectNotes.empty()) {
        notify(Change::Files);
    }
    return ids;
}

//=============================================================================================================

Expected<std::vector<std::string>> AnalyzeSession::reopen_file(const std::filesystem::path& path, const std::string& id)
{
    m_reopenedId = file(id) == nullptr ? id : std::string();
    Expected<std::vector<std::string>> opened = open_file(path);
    m_reopenedId.clear();
    return opened;
}

//=============================================================================================================

void AnalyzeSession::append_results(std::vector<File>& files)
{
    if (files.empty()) {
        return;
    }
    for (auto& result : files) {
        if (result.id.empty()) {
            result.id = std::format("f{}", m_nextFile++);
        }
        m_files.push_back(result);
    }
    m_selected = files.back().id;
    notify(Change::Files);
    notify(Change::Selection);
}

//=============================================================================================================

void AnalyzeSession::set_processing(const std::string& id, const JSONArray& processing)
{
    const auto found = std::ranges::find(m_files, id, &File::id);
    if (found != m_files.end()) {
        const auto kind = found->content->kind;
        if (kind == AnalyzeFileKind::Raw || kind == AnalyzeFileKind::Evoked || kind == AnalyzeFileKind::Covariance || kind == AnalyzeFileKind::Inverse) {
            found->processing = processing;
            ++m_revision;
        }
    }
}

//=============================================================================================================

Expected<void> AnalyzeSession::load_estimate_files(const File& file)
{
    std::array<const File*, 2> halves{nullptr, nullptr};
    const int hemi = file.content->hemisphere;
    const std::string name = utf8_from_path(file.content->path.filename());
    // As MNE-Python's stc.plot(), an estimate needs its subject; it is drawn on that subject's cortex alone (D45)
    if (file.subject.empty()) {
        return fail(ErrorCode::InvalidArgument, "{} names no subject (an .stc does not): it is not drawn until its subject is named (analyze.file.subject){}", name,
                    m_subject.empty() ? std::string() : std::format(", e.g. {}", m_subject.name));
    }
    if (!m_subject.empty() && file.subject != m_subject.name) {
        return fail(ErrorCode::InvalidArgument, "{} is an estimate of {}: not drawn on {}; open {} or morph it", name, file.subject, m_subject.name, file.subject);
    }
    if (hemi < 0 && file.content->estimate && !file.content->estimate->spaceSizes.empty()) {
        // Every source space in one file (MNE-Python's -stc.h5): a surface estimate of both hemispheres is shown
        if (!analyze_is_cortical_pair(*file.content->estimate)) {
            return fail(ErrorCode::Unsupported, "{} is no surface estimate of both hemispheres, which MNE Analyze shows on the cortex", utf8_from_path(file.content->path.filename()));
        }
        AnalyzeEstimate estimate;
        estimate.method = "file";
        estimate.subject = file.subject;
        estimate.files.at(0) = file.content->path;
        estimate.left_rows = file.content->estimate->spaceSizes.front();
        estimate.stc = *file.content->estimate;
        return show_estimate_files(std::move(estimate));
    }
    if (hemi < 0) {
        return fail(ErrorCode::InvalidArgument, "{} names no hemisphere", utf8_from_path(file.content->path.filename()));
    }
    halves.at(static_cast<std::size_t>(hemi)) = &file;
    const std::filesystem::path partner = analyze_stc_partner(file.content->path);
    for (const File& other : m_files) {
        if (other.content->path == partner) {
            halves.at(static_cast<std::size_t>(1 - hemi)) = &other;
        }
    }
    AnalyzeEstimate estimate;
    estimate.method = "file";
    estimate.subject = file.subject;
    std::vector<VertexIndex> vertices;
    std::vector<const Eigen::MatrixXd*> blocks;
    Eigen::Index rows = 0;
    for (std::size_t h = 0; h < 2; ++h) {
        if (halves.at(h) == nullptr) {
            continue;
        }
        const SourceEstimate& part = *halves.at(h)->content->estimate;
        estimate.files.at(h) = halves.at(h)->content->path;
        if (h == 0) {
            estimate.left_rows = part.data.rows();
        }
        vertices.insert(vertices.end(), part.vertices.begin(), part.vertices.end());
        blocks.push_back(&part.data);
        rows += part.data.rows();
        estimate.stc.tmin = part.tmin;
        estimate.stc.tstep = part.tstep;
        estimate.stc.times = part.times;
    }
    Eigen::Index cols = blocks.front()->cols();
    estimate.stc.data.resize(rows, cols);
    Eigen::Index row = 0;
    for (const Eigen::MatrixXd* block : blocks) {
        if (block->cols() != cols) {
            return fail(ErrorCode::InvalidArgument, "the hemispheres of {} have different samples", utf8_from_path(file.content->path.filename()));
        }
        estimate.stc.data.middleRows(row, block->rows()) = *block;
        row += block->rows();
    }
    estimate.stc.vertices = std::move(vertices);
    return show_estimate_files(std::move(estimate));
}

//=============================================================================================================

Expected<void> AnalyzeSession::show_estimate_files(AnalyzeEstimate estimate)
{
    // Sources beyond the vertices of the subject's surfaces are not of this subject ([placement/source-off-mesh])
    if (!m_subject.empty()) {
        for (int hemi = 0; hemi < 2; ++hemi) {
            const auto surface = m_subject.surfaces.find(hemi == 0 ? "lh_white" : "rh_white");
            if (surface == m_subject.surfaces.end()) {
                continue;
            }
            const Eigen::Index first = hemi == 0 ? 0 : estimate.left_rows;
            const Eigen::Index last = hemi == 0 ? estimate.left_rows : static_cast<Eigen::Index>(estimate.stc.vertices.size());
            for (Eigen::Index r = first; r < last; ++r) {
                if (estimate.stc.vertices[static_cast<std::size_t>(r)].value() >= surface->second->rr().rows()) {
                    return fail(ErrorCode::InvalidArgument, "{} the estimate's source at {} vertex {} is no vertex of {} ({} vertices): not drawn",
                                placement_issue_tag(PlacementIssue::SourceOffMesh), hemi == 0 ? "lh" : "rh", estimate.stc.vertices[static_cast<std::size_t>(r)].value(), m_subject.name,
                                surface->second->rr().rows());
                }
            }
        }
    }
    m_estimate = std::move(estimate);
    m_labels.reset();
    m_network.reset();
    if (const std::optional<AnalyzePeak> top = peak()) {
        m_view.time = top->time;
    }
    notify(Change::Estimate);
    return {};
}

//=============================================================================================================

bool AnalyzeSession::close_file(const std::string& id)
{
    const auto found = std::ranges::find(m_files, id, &File::id);
    if (found == m_files.end()) {
        return false;
    }
    const std::filesystem::path closed = found->content->path;
    // The files of a project close with it
    std::erase_if(m_files, [&id](const File& f) { return f.id == id || f.project == id; });
    // An estimate read from files goes with either of them
    const bool filesGone = m_estimate && m_estimate->method == "file" &&
        (closed == m_estimate->files[0] || closed == m_estimate->files[1]);
    if (m_estimate && (m_estimate->inverse_id == id || m_estimate->evoked_id == id || filesGone)) {
        m_estimate.reset();
        m_labels.reset();
        m_network.reset();
        notify(Change::Estimate);
        notify(Change::Labels);
    }
    if (m_selected == id || !file(m_selected)) {
        m_selected = m_files.empty() ? std::string() : m_files.back().id;
    }
    notify(Change::Files);
    return true;
}

//=============================================================================================================

void AnalyzeSession::clear()
{
    m_files.clear();
    m_subject = AnalyzeSubject();
    m_estimate.reset();
    m_labels.reset();
    m_network.reset();
    m_morphOther.reset();
    m_morphShown = false;
    m_pick.reset();
    m_view = AnalyzeViewState();
    m_step = "data";
    m_selected.clear();
    m_t1.reset();
    m_t1Path.clear();
    m_coreg = AnalyzeCoregistration();
    m_dipoles.reset();
    for (const Change change : {Change::Subject, Change::Files, Change::Estimate, Change::View, Change::Step, Change::Pick, Change::Coregistration, Change::Labels, Change::Dipoles}) {
        notify(change);
    }
}

//=============================================================================================================

const AnalyzeSession::File* AnalyzeSession::file(const std::string& id) const
{
    const auto found = std::ranges::find(m_files, id, &File::id);
    return found != m_files.end() ? &*found : nullptr;
}

//=============================================================================================================

const AnalyzeSession::File* AnalyzeSession::displayed_evoked() const
{
    const auto* selected = file(m_selected);
    return selected && selected->content->kind == AnalyzeFileKind::Evoked ? selected : latest(AnalyzeFileKind::Evoked);
}

//=============================================================================================================

const AnalyzeSession::File* AnalyzeSession::latest(AnalyzeFileKind kind) const
{
    for (auto it = m_files.rbegin(); it != m_files.rend(); ++it) {
        if (it->content->kind == kind) {
            return &*it;
        }
    }
    return nullptr;
}

//=============================================================================================================

const AnalyzeSession::File* AnalyzeSession::latest_of_subject(AnalyzeFileKind kind) const
{
    for (auto it = m_files.rbegin(); it != m_files.rend(); ++it) {
        if (it->content->kind == kind && (it->subject == m_subject.name || it->subject.empty())) {
            return &*it;
        }
    }
    return nullptr;
}

//=============================================================================================================

Expected<void> AnalyzeSession::set_file_subject(const std::string& id, const std::string& subject)
{
    m_subjectNotes.clear();
    const auto found = std::ranges::find(m_files, id, &File::id);
    if (found == m_files.end()) {
        return fail(ErrorCode::NotFound, "no file '{}' is open", id);
    }
    const AnalyzeFileContent& content = *found->content;
    if (content.kind == AnalyzeFileKind::SourceEstimate && content.estimate && !content.estimate->subject.empty() && content.estimate->subject != subject) {
        return fail(ErrorCode::InvalidArgument, "{} is an estimate of {}, not of {}", utf8_from_path(content.path.filename()), content.estimate->subject, subject);
    }
    found->subject = subject;
    if (content.kind != AnalyzeFileKind::SourceEstimate) {
        notify(Change::Files);
        return {};
    }
    // The other hemisphere's file belongs to the same subject
    const std::filesystem::path partner = analyze_stc_partner(content.path);
    for (File& other : m_files) {
        if (!partner.empty() && other.content->path == partner) {
            other.subject = subject;
        }
    }
    notify(Change::Files);
    if (!m_subject.empty() && subject != m_subject.name) {
        return {};
    }
    // Shown now that its subject is known, unless its sources are no vertices of it
    const bool shownBefore = m_estimate && m_estimate->method == "file" && (m_estimate->files[0] == content.path || m_estimate->files[1] == content.path);
    if (!shownBefore) {
        if (Expected<void> shown = load_estimate_files(*found); !shown) {
            found->subject.clear();
            for (File& other : m_files) {
                if (!partner.empty() && other.content->path == partner) {
                    other.subject.clear();
                }
            }
            return shown;
        }
    }
    return {};
}

//=============================================================================================================

bool AnalyzeSession::select_file(const std::string& id)
{
    if (file(id) == nullptr) {
        return false;
    }
    m_selected = id;
    notify(Change::Selection);
    return true;
}

//=============================================================================================================

Expected<AnalyzeSession::EstimateState> AnalyzeSession::apply_inverse(const std::string& method, double snr, int condition, bool baseline, bool normal)
{
    return apply_planned_estimate(plan_estimate(method, snr, condition, baseline, normal));
}

//=============================================================================================================

Expected<AnalyzeSession::EstimateState> AnalyzeSession::apply_planned_estimate(Expected<EstimateRequest> request)
{
    if (!request) {
        return std::unexpected(request.error());
    }
    Expected<ComputedEstimate> computed = compute_estimate(*request);
    if (!computed) {
        return std::unexpected(computed.error());
    }
    return show_estimate(*request, std::move(*computed));
}

//=============================================================================================================

Expected<AnalyzeSession::EstimateRequest> AnalyzeSession::plan_estimate(const std::string& method, double snr, int condition, bool baseline, bool normal) const
{
    return plan_estimate_for(latest(AnalyzeFileKind::Inverse), displayed_evoked(), method, snr, condition, baseline, normal);
}

//=============================================================================================================

Expected<AnalyzeSession::EstimateRequest> AnalyzeSession::plan_estimate_for(const File* inverseFile, const File* evokedFile, const std::string& method, double snr, int condition, bool baseline, bool normal) const
{
    if (inverseFile == nullptr || evokedFile == nullptr) {
        return fail(ErrorCode::NotFound, "an inverse operator (-inv.fif) and evoked responses (-ave.fif) must be open");
    }
    const EvokedSet& set = *evokedFile->content->evoked;
    if (condition < 0 || condition >= std::ssize(set.evoked)) {
        return fail(ErrorCode::InvalidArgument, "the evoked responses have {} conditions, not {}", set.evoked.size(), condition + 1);
    }
    if (snr <= 0.0) {
        return fail(ErrorCode::InvalidArgument, "the SNR must be positive");
    }
    // As MNE-Python's apply_inverse(): EEG needs the average reference projector, in the evoked responses and, for it
    // to be applied, in the operator (D45)
    const InverseOperator& inverse = *inverseFile->content->inverse;
    if (const std::string issue = analyze_eeg_reference_error(set.info, inverse.noise_cov.names, utf8_from_path(evokedFile->content->path.filename())); !issue.empty()) {
        return fail(ErrorCode::InvalidArgument, "{}", issue);
    }
    Info operatorProjectors = set.info;
    operatorProjectors.projs = inverse.projs;
    if (analyze_needs_eeg_reference(operatorProjectors, inverse.noise_cov.names)) {
        return fail(ErrorCode::InvalidArgument, "{}: {} was made without the EEG average reference projector", kAnalyzeEegReferenceMessage,
                    utf8_from_path(inverseFile->content->path.filename()));
    }
    EstimateRequest request;
    request.method = method;
    request.snr = snr;
    request.condition = condition;
    request.baseline = baseline;
    request.normal = normal;
    request.inverse_id = inverseFile->id;
    request.inverse = inverseFile->content;
    request.evoked_id = evokedFile->id;
    request.evoked = evokedFile->content;
    // The estimate goes on the cortex of the subject the inverse operator was made for, not on a morph's
    request.subject = m_morphShown && m_morphOther ? m_morphOther->first : m_subject;
    // eLORETA weights depend on the operator and lambda2 only, not on the condition
    const auto lambda2 = static_cast<float>(1.0 / (snr * snr));
    for (const auto& [content, weights] : m_eloreta) {
        if (content.lock() == request.inverse && weights->lambda2 == lambda2) {
            request.eloreta = weights;
        }
    }
    return request;
}

//=============================================================================================================

Expected<AnalyzeSession::ComputedEstimate> AnalyzeSession::compute_estimate(const EstimateRequest& request)
{
    // As mne.read_evokeds(baseline=(None, 0)): the mean from the first sample to the stimulus is subtracted
    const Evoked& stored = request.evoked->evoked->evoked[static_cast<std::size_t>(request.condition)];
    Evoked::Baseline interval;
    if (request.baseline && stored.times.size() > 0 && stored.times(0) < 0.0f) {
        interval = std::pair<float, float>{stored.times(0), 0.0f};
    }
    Expected<Evoked> evoked = read_evoked(request.evoked->path, request.condition, interval);
    if (!evoked) {
        return std::unexpected(evoked.error());
    }
    const InverseOperator& inverse = *request.inverse->inverse;
    const AnalyzeSubject& subject = request.subject;
    // Its source space must lie on the subject's surfaces: as many vertices per hemisphere (D45)
    for (std::int32_t s = 0; s < inverse.src.size() && !subject.empty(); ++s) {
        const SourceSpaceHemisphere* hemisphere = inverse.src.hemisphereAt(s);
        const int hemi = inverse.src.hemiOf(s);
        if (hemisphere == nullptr || hemi < 0) {
            continue;
        }
        const auto surface = subject.surfaces.find(std::string(hemi == 0 ? "lh" : "rh") + "_white");
        if (surface != subject.surfaces.end() && surface->second->rr().rows() != hemisphere->np) {
            return fail(ErrorCode::InvalidArgument, "{} the source space of the inverse operator has {} vertices in the {} hemisphere, the white surface of {} has {}: it was made for another subject",
                        placement_issue_tag(PlacementIssue::SourceOffMesh), hemisphere->np, hemi == 0 ? "left" : "right", subject.name, surface->second->rr().rows());
        }
    }
    const auto lambda2 = static_cast<float>(1.0 / (request.snr * request.snr));
    MinimumNorm minimumNorm(inverse, lambda2, request.method);
    minimumNorm.setELoretaWeights(request.eloreta);
    SourceEstimate stc = minimumNorm.calculateInverse(*evoked, request.normal);
    if (stc.empty()) {
        return fail(ErrorCode::InvalidArgument, "the inverse operator does not apply to {}", stored.comment);
    }
    ComputedEstimate computed;
    computed.eloreta = request.method == "eLORETA" ? minimumNorm.eLoretaWeights() : nullptr;
    AnalyzeEstimate& estimate = computed.estimate;
    estimate.src = std::make_shared<const SourceSpaces>(inverse.src);
    // The vertices of the sources, the left hemisphere first, as the rows of the estimate
    std::vector<VertexIndex> vertices;
    for (std::int32_t s = 0; s < inverse.src.size(); ++s) {
        const SourceSpaceHemisphere* hemisphere = inverse.src.hemisphereAt(s);
        if (hemisphere == nullptr) {
            continue;
        }
        if (inverse.src.hemiOf(s) == 0) {
            estimate.left_rows = std::ssize(hemisphere->vertno);
        }
        vertices.insert(vertices.end(), hemisphere->vertno.begin(), hemisphere->vertno.end());
    }
    if (stc.vertices.empty() && std::ssize(vertices) == stc.data.rows()) {
        stc.vertices = std::move(vertices);
    }
    estimate.stc = std::move(stc);
    estimate.method = request.method;
    estimate.condition = stored.comment;
    estimate.condition_index = request.condition;
    estimate.baseline = request.baseline;
    estimate.snr = request.snr;
    estimate.inverse_id = request.inverse_id;
    estimate.evoked_id = request.evoked_id;
    estimate.subject = subject.name;
    estimate.normal = request.normal;
    return computed;
}

//=============================================================================================================

Expected<AnalyzeSession::EstimateState> AnalyzeSession::show_estimate(const EstimateRequest& request, ComputedEstimate computed)
{
    // What the estimate was computed from must still be what the session shows
    const File* inverseFile = file(request.inverse_id);
    const File* evokedFile = file(request.evoked_id);
    if (inverseFile == nullptr || inverseFile->content != request.inverse || evokedFile == nullptr || evokedFile->content != request.evoked) {
        return fail(ErrorCode::InvalidArgument, "the inverse operator or the evoked responses were closed while the estimate was computed");
    }
    const AnalyzeSubject& subject = m_morphShown && m_morphOther ? m_morphOther->first : m_subject;
    if (subject.name != request.subject.name || subject.subjects_dir != request.subject.subjects_dir) {
        return fail(ErrorCode::InvalidArgument, "the subject changed while the estimate was computed");
    }
    if (computed.eloreta) {
        // One set of weights per operator and lambda2; those of closed operators go
        std::erase_if(m_eloreta, [&](const auto& entry) {
            const std::shared_ptr<const AnalyzeFileContent> content = entry.first.lock();
            return !content || (content == request.inverse && entry.second->lambda2 == computed.eloreta->lambda2);
        });
        m_eloreta.emplace_back(request.inverse, std::move(computed.eloreta));
    }
    // Nothing has changed so far: what the estimate replaces goes to the caller, moved, not copied
    EstimateState replaced;
    replaced.labels = std::exchange(m_labels, std::nullopt);
    replaced.network = std::exchange(m_network, nullptr);
    replaced.pick = m_pick;
    replaced.view = m_view;
    replaced.morph_shown = m_morphShown;
    const bool sides = m_morphShown && m_morphOther;
    if (sides) {
        // The pick was on the morph's subject
        swap_morph_sides();
        m_pick.reset();
    }
    replaced.estimate = std::exchange(m_estimate, std::optional<AnalyzeEstimate>(std::move(computed.estimate)));
    // The first estimate is shown on the inflated cortex, as mne.SourceEstimate.plot shows it: the white matter surface
    // the Anatomy step leaves would show it among the BEM, the sources and the digitized points of the steps before
    if (!replaced.estimate && m_view.surface != "inflated" && subject.surfaces.contains("lh_inflated") && subject.surfaces.contains("rh_inflated")) {
        m_view.surface = "inflated";
    }
    // The views go to the peak: its time and, in the MRI, its source
    if (const std::optional<AnalyzePeak> top = peak()) {
        m_view.time = top->time;
        m_view.crosshair = {top->position.x(), top->position.y(), top->position.z()};
        m_view.condition = request.condition;
    }
    if (sides) {
        notify(Change::Subject);
        notify(Change::Pick);
    }
    notify(Change::Estimate);
    notify(Change::View);
    if (replaced.labels) {
        notify(Change::Labels);
    }
    return replaced;
}

//=============================================================================================================

bool AnalyzeSession::step_done(std::string_view step) const
{
    if (step == "data") {
        return !m_files.empty() || !m_subject.empty();
    }
    if (step == "anatomy") {
        return latest(AnalyzeFileKind::SourceSpace) != nullptr && latest(AnalyzeFileKind::BemSolution) != nullptr;
    }
    if (step == "alignment") {
        return head_to_mri().has_value();
    }
    const std::map<std::string_view, AnalyzeFileKind> made = {
        {"forward", AnalyzeFileKind::Forward}, {"covariance", AnalyzeFileKind::Covariance}, {"inverse", AnalyzeFileKind::Inverse}};
    if (const auto kind = made.find(step); kind != made.end()) {
        // An operator of another subject is not this subject's step done
        return latest_of_subject(kind->second) != nullptr;
    }
    return (step == "results" && estimate() != nullptr) || (step == "labels" && label_courses() != nullptr) || (step == "morph" && !morph_other_subject().empty()) ||
        (step == "dipoles" && dipoles() != nullptr);
}

//=============================================================================================================

void AnalyzeSession::exchange_estimate(EstimateState& state)
{
    // The subject's own estimate lies on the side not shown while a morph is
    std::optional<AnalyzeEstimate>& own = m_morphShown && m_morphOther ? m_morphOther->second : m_estimate;
    // An estimate of a subject closed since (undone after a change of subject) is not brought back onto another (D45)
    const std::string& ownSubject = m_morphShown && m_morphOther ? m_morphOther->first.name : m_subject.name;
    if (state.estimate && !ownSubject.empty() && state.estimate->subject != ownSubject) {
        m_subjectNotes.clear();
        add_subject_note(std::format("The {} estimate of {} is not drawn on {}", state.estimate->method, state.estimate->subject, ownSubject));
        notify(Change::Files);
        return;
    }
    std::swap(own, state.estimate);
    std::swap(m_labels, state.labels);
    std::swap(m_network, state.network);
    std::swap(m_pick, state.pick);
    std::swap(m_view, state.view);
    const bool sides = state.morph_shown != m_morphShown && m_morphOther.has_value();
    if (sides) {
        swap_morph_sides();
        state.morph_shown = !state.morph_shown;
        notify(Change::Subject);
    }
    for (const Change change : {Change::Estimate, Change::Labels, Change::Pick, Change::View}) {
        notify(change);
    }
}

//=============================================================================================================

std::optional<AnalyzePeak> AnalyzeSession::peak() const
{
    if (!m_estimate || m_estimate->stc.data.size() == 0) {
        return std::nullopt;
    }
    const SourceEstimate& stc = m_estimate->stc;
    Eigen::Index first = 0;
    while (first < stc.times.size() && stc.times(first) < 0.0f) {
        ++first;
    }
    if (first >= stc.data.cols()) {
        first = 0;
    }
    Eigen::Index row = 0;
    Eigen::Index col = 0;
    stc.data.rightCols(stc.data.cols() - first).cwiseAbs().maxCoeff(&row, &col);
    col += first;
    AnalyzePeak top;
    top.sample = static_cast<int>(col);
    top.time = col < stc.times.size() ? stc.times(col) : stc.tmin + stc.tstep * static_cast<float>(col);
    top.value = stc.data(row, col);
    top.hemisphere = row < m_estimate->left_rows ? 0 : 1;
    top.vertex = row < std::ssize(stc.vertices) ? stc.vertices[static_cast<std::size_t>(row)].value() : -1;
    top.label = label_of(top.hemisphere, top.vertex);
    // The source's position in MRI surface RAS: the white surface it lies on, else its point of the source space -
    // which an inverse operator keeps in head coordinates (D45)
    if (const std::optional<Eigen::Vector3d> white = vertex_position(top.hemisphere, top.vertex, "white")) {
        top.position = *white;
        return top;
    }
    top.position = Eigen::Vector3d::Zero();
    if (m_estimate->src) {
        for (std::int32_t s = 0; s < m_estimate->src->size(); ++s) {
            const SourceSpaceHemisphere* hemisphere = m_estimate->src->hemisphereAt(s);
            if (hemisphere == nullptr || m_estimate->src->hemiOf(s) != top.hemisphere || top.vertex < 0 || top.vertex >= hemisphere->rr.rows()) {
                continue;
            }
            const Eigen::MatrixX3f point = hemisphere->rr.row(top.vertex);
            if (hemisphere->coord_frame == FIFFV_COORD_MRI) {
                top.position = point.row(0).transpose().cast<double>();
            } else if (const std::optional<Transform> headToMri = head_to_mri(); hemisphere->coord_frame == FIFFV_COORD_HEAD && headToMri) {
                top.position = headToMri->apply_trans(point).row(0).transpose().cast<double>();
            }
            break;
        }
    }
    return top;
}

//=============================================================================================================

Expected<std::vector<std::string>> AnalyzeSession::label_names(const std::string& parcellation) const
{
    Expected<std::vector<Label>> labels = parcellation_labels(parcellation);
    if (!labels) {
        return std::unexpected(labels.error());
    }
    std::vector<std::string> names;
    for (const Label& label : *labels) {
        names.push_back(label.name);
    }
    return names;
}

//=============================================================================================================

Expected<std::vector<Label>> AnalyzeSession::parcellation_labels(const std::string& parcellation) const
{
    if (m_subject.empty()) {
        return fail(ErrorCode::NotFound, "no subject is open");
    }
    std::vector<Label> labels;
    std::vector<Eigen::RowVector4i> colors;
    for (int hemi = 0; hemi < 2; ++hemi) {
        const std::string prefix = hemi == 0 ? "lh" : "rh";
        const auto white = m_subject.surfaces.find(prefix + "_white");
        if (white == m_subject.surfaces.end()) {
            return fail(ErrorCode::NotFound, "{} has no {}.white", m_subject.name, prefix);
        }
        FreeSurferAnnotation annotation;
        const std::filesystem::path file = m_subject.subjects_dir / path_from_utf8(m_subject.name) / "label" / path_from_utf8(std::format("{}.{}.annot", prefix, parcellation));
        if (parcellation == "aparc" && m_subject.aparc.at(static_cast<std::size_t>(hemi))) {
            annotation = *m_subject.aparc.at(static_cast<std::size_t>(hemi));
        } else if (!FreeSurferAnnotation::read(file, annotation)) {
            return fail(ErrorCode::NotFound, "{} cannot be read", utf8_from_path(file));
        }
        if (!annotation.toLabels(*white->second, labels, colors)) {
            return fail(ErrorCode::Format, "{} holds no labels", utf8_from_path(file));
        }
    }
    // As mne.read_labels_from_annot: sorted by name
    std::ranges::stable_sort(labels, {}, &Label::name);
    return labels;
}

//=============================================================================================================

Expected<const AnalyzeLabelCourses*> AnalyzeSession::extract_label_courses(const std::vector<std::string>& labels, const std::vector<std::string>& modes, const std::string& parcellation)
{
    if (!m_estimate || m_estimate->stc.data.size() == 0) {
        return fail(ErrorCode::NotFound, "no source estimate is shown");
    }
    if (modes.empty()) {
        return fail(ErrorCode::InvalidArgument, "no mode");
    }
    for (const std::string& mode : modes) {
        if (mode != "mean" && mode != "mean_flip" && mode != "pca_flip" && mode != "max" && mode != "auto") {
            return fail(ErrorCode::InvalidArgument, "unknown mode '{}': mean, mean_flip, pca_flip, max or auto", mode);
        }
        if ((mode == "mean_flip" || mode == "pca_flip" || mode == "auto") && !m_estimate->src) {
            return fail(ErrorCode::InvalidArgument, "mode '{}' flips signs by the source normals, and the estimate shown has no source space (read from files or morphed)", mode);
        }
    }
    Expected<std::vector<Label>> parcels = parcellation_labels(parcellation);
    if (!parcels) {
        return std::unexpected(parcels.error());
    }
    std::vector<std::string> wanted = labels;
    if (wanted.empty()) {
        const std::optional<AnalyzePeak> top = peak();
        if (!top || top->label == "unknown") {
            return fail(ErrorCode::NotFound, "the peak lies in no label; name the labels");
        }
        wanted.push_back(std::format("{}-{}", top->label, top->hemisphere == 0 ? "lh" : "rh"));
    }
    std::vector<Label> picked;
    for (const std::string& name : wanted) {
        const auto found = std::ranges::find(*parcels, name, &Label::name);
        if (found == parcels->end()) {
            return fail(ErrorCode::InvalidArgument, "{} has no label '{}' in {}", m_subject.name, name, parcellation);
        }
        picked.push_back(*found);
    }
    const SourceEstimate& stc = m_estimate->stc;
    // The sources of the estimate inside each label
    AnalyzeLabelCourses result;
    result.parcellation = parcellation;
    result.labels = wanted;
    result.method = m_estimate->method;
    result.condition = m_estimate->condition;
    result.normal = m_estimate->normal;
    result.times = stc.times;
    std::vector<std::vector<Eigen::Index>> rowsOf;
    for (const Label& label : picked) {
        std::vector<Eigen::Index> rows;
        const Eigen::Index begin = label.hemi == 0 ? 0 : m_estimate->left_rows;
        const Eigen::Index end = label.hemi == 0 ? m_estimate->left_rows : std::ssize(stc.vertices);
        for (Eigen::Index r = begin; r < end; ++r) {
            if ((label.vertices.array() == stc.vertices[static_cast<std::size_t>(r)].value()).any()) {
                rows.push_back(r);
            }
        }
        if (rows.empty()) {
            return fail(ErrorCode::InvalidArgument, "{} label '{}' holds no source of the estimate", placement_issue_tag(PlacementIssue::EmptyCluster), label.name);
        }
        result.sources.push_back(static_cast<int>(rows.size()));
        rowsOf.push_back(std::move(rows));
    }
    for (const std::string& mode : modes) {
        result.modes.push_back(mode == "auto" ? std::string("mean_flip") : mode);
    }
    result.courses = Eigen::MatrixXd::Zero(std::ssize(picked) * std::ssize(result.modes), stc.data.cols());
    for (std::size_t m = 0; m < result.modes.size(); ++m) {
        const std::string& mode = result.modes[m];
        Eigen::MatrixXd courses;
        if (m_estimate->src) {
            Expected<Eigen::MatrixXd> extracted = LabelTimeCourse::extract(stc, picked, *m_estimate->src, mode);
            if (!extracted) {
                return std::unexpected(extracted.error());
            }
            courses = std::move(*extracted);
        } else {
            // mean and max need no source space, as in MNE-Python
            courses = Eigen::MatrixXd::Zero(std::ssize(picked), stc.data.cols());
            for (std::size_t l = 0; l < picked.size(); ++l) {
                Eigen::MatrixXd block(std::ssize(rowsOf[l]), stc.data.cols());
                for (Eigen::Index i = 0; i < block.rows(); ++i) {
                    block.row(i) = stc.data.row(rowsOf[l][static_cast<std::size_t>(i)]);
                }
                courses.row(static_cast<Eigen::Index>(l)) = mode == "max" ? Eigen::RowVectorXd(block.cwiseAbs().colwise().maxCoeff()) : Eigen::RowVectorXd(block.colwise().mean());
            }
        }
        for (std::size_t l = 0; l < picked.size(); ++l) {
            result.courses.row(static_cast<Eigen::Index>(l * result.modes.size() + m)) = courses.row(static_cast<Eigen::Index>(l));
        }
    }
    m_labels = std::move(result);
    m_network.reset();
    notify(Change::Labels);
    return &*m_labels;
}

//=============================================================================================================

void AnalyzeSession::set_label_courses(std::optional<AnalyzeLabelCourses> courses)
{
    m_labels = std::move(courses);
    m_network.reset();
    notify(Change::Labels);
}

//=============================================================================================================

void AnalyzeSession::show_morph(AnalyzeSubject subject, AnalyzeEstimate estimate)
{
    if (!m_morphShown) {
        m_morphOther = std::pair<AnalyzeSubject, std::optional<AnalyzeEstimate>>{std::move(m_subject), std::move(m_estimate)};
    }
    m_subject = std::move(subject);
    m_estimate = std::move(estimate);
    m_morphShown = true;
    m_labels.reset();
    m_network.reset();
    m_pick.reset();
    m_t1.reset();
    m_t1Path.clear();
    if (const std::optional<AnalyzePeak> top = peak()) {
        m_view.time = top->time;
        m_view.crosshair = {top->position.x(), top->position.y(), top->position.z()};
    }
    for (const Change change : {Change::Subject, Change::Estimate, Change::Labels, Change::Pick, Change::View}) {
        notify(change);
    }
}

//=============================================================================================================

void AnalyzeSession::swap_morph_sides()
{
    std::swap(m_subject, m_morphOther->first);
    std::swap(m_estimate, m_morphOther->second);
    m_morphShown = !m_morphShown;
    m_t1.reset();
    m_t1Path.clear();
}

//=============================================================================================================

bool AnalyzeSession::swap_morph()
{
    if (!m_morphOther) {
        return false;
    }
    swap_morph_sides();
    m_labels.reset();
    m_network.reset();
    m_pick.reset();
    if (const std::optional<AnalyzePeak> top = peak()) {
        m_view.time = top->time;
        m_view.crosshair = {top->position.x(), top->position.y(), top->position.z()};
    }
    for (const Change change : {Change::Subject, Change::Estimate, Change::Labels, Change::Pick, Change::View}) {
        notify(change);
    }
    return true;
}

//=============================================================================================================

std::string AnalyzeSession::label_of(int hemisphere, int vertex) const
{
    if (hemisphere < 0 || hemisphere > 1 || vertex < 0) {
        return "unknown";
    }
    const std::shared_ptr<const FreeSurferAnnotation>& annotation = m_subject.aparc.at(static_cast<std::size_t>(hemisphere));
    if (!annotation) {
        return "unknown";
    }
    const Eigen::VectorXi labels = annotation->getLabelIds();
    if (vertex >= labels.size()) {
        return "unknown";
    }
    const FreeSurferColorTable table = annotation->getColortable();
    const Eigen::VectorXi ids = table.getLabelIds();
    for (Eigen::Index i = 0; i < ids.size(); ++i) {
        if (ids(i) == labels(vertex)) {
            return table.getNames()[static_cast<std::size_t>(i)];
        }
    }
    return "unknown";
}

//=============================================================================================================

std::optional<Eigen::Vector3d> AnalyzeSession::vertex_position(int hemisphere, int vertex, const std::string& surface) const
{
    const auto found = m_subject.surfaces.find(std::string(hemisphere == 0 ? "lh_" : "rh_") + surface);
    if (found == m_subject.surfaces.end() || vertex < 0 || vertex >= found->second->rr().rows()) {
        return std::nullopt;
    }
    return found->second->rr().row(vertex).transpose().cast<double>();
}

//=============================================================================================================

void AnalyzeSession::set_dipoles(std::optional<AnalyzeDipoles> dipoles)
{
    m_dipoles = std::move(dipoles);
    notify(Change::Dipoles);
}

//=============================================================================================================

bool AnalyzeSession::select_dipole(int index)
{
    if (!m_dipoles || index < -1 || index >= m_dipoles->set.size()) {
        return false;
    }
    m_dipoles->selected = index;
    notify(Change::Dipoles);
    return true;
}

//=============================================================================================================

std::optional<AnalyzeDipolePlace> AnalyzeSession::dipole_place(int index) const
{
    if (!m_dipoles || index < 0 || index >= m_dipoles->set.size()) {
        return std::nullopt;
    }
    return place_of(m_dipoles->set[index]);
}

//=============================================================================================================

AnalyzeDipolePlace AnalyzeSession::place_of(const ECD& ecd) const
{
    AnalyzeDipolePlace place;
    place.head = ecd.rd.cast<double>();
    const std::optional<Transform> headToMri = head_to_mri();
    if (!headToMri || headToMri->from != FIFFV_COORD_HEAD || headToMri->to != FIFFV_COORD_MRI) {
        return place;
    }
    const Eigen::Matrix4d trans = headToMri->trans.cast<double>();
    place.mri = (trans * place.head.homogeneous()).head<3>();
    const Eigen::Vector3d moment = trans.topLeftCorner<3, 3>() * ecd.Q.cast<double>();
    if (moment.norm() > 0.0) {
        place.mri_moment.emplace(moment.normalized());
    }
    // The nearest vertex of the white matter surfaces of both hemispheres, as MNE-Python's tutorial names the place
    double best = std::numeric_limits<double>::max();
    for (int hemi = 0; hemi < 2; ++hemi) {
        const auto white = m_subject.surfaces.find(hemi == 0 ? "lh_white" : "rh_white");
        if (white == m_subject.surfaces.end()) {
            continue;
        }
        const Eigen::MatrixX3f& rr = white->second->rr();
        const Eigen::Vector3f at = place.mri->cast<float>();
        Eigen::Index nearest = 0;
        const double squared = static_cast<double>((rr.rowwise() - at.transpose()).rowwise().squaredNorm().minCoeff(&nearest));
        if (squared < best) {
            best = squared;
            place.hemisphere = hemi;
            place.vertex = static_cast<int>(nearest);
            place.distance = std::sqrt(squared);
        }
    }
    if (place.vertex >= 0) {
        place.label = label_of(place.hemisphere, place.vertex);
    }
    return place;
}

//=============================================================================================================

Expected<AnalyzePick> AnalyzeSession::pick(int hemisphere, int vertex)
{
    if (m_subject.empty()) {
        return fail(ErrorCode::NotFound, "no subject is open");
    }
    if (hemisphere < 0 || hemisphere > 1) {
        return fail(ErrorCode::InvalidArgument, "hemisphere {} is neither 0 (left) nor 1 (right)", hemisphere);
    }
    AnalyzePick result;
    result.hemisphere = hemisphere;
    result.vertex = vertex;
    // The inflated surface is no place in the head: its vertices stand where they lie on the pial surface
    result.surface = m_view.surface == "white" ? "white" : "pial";
    std::optional<Eigen::Vector3d> position = vertex_position(hemisphere, vertex, result.surface);
    if (!position) {
        result.surface = "white";
        position = vertex_position(hemisphere, vertex, "white");
    }
    if (!position) {
        return fail(ErrorCode::InvalidArgument, "vertex {} is no vertex of the {} hemisphere of {}", vertex, hemisphere == 0 ? "left" : "right", m_subject.name);
    }
    result.position = *position;
    result.label = label_of(hemisphere, vertex);
    if (const std::shared_ptr<const MRIVolume> volume = mri()) {
        const Eigen::Matrix4d tkr = volume->computeVox2RasTkr().cast<double>();
        const Eigen::Vector4d voxel = tkr.inverse() * result.position.homogeneous();
        result.voxel = Eigen::Vector3i(static_cast<int>(std::lround(voxel.x())), static_cast<int>(std::lround(voxel.y())), static_cast<int>(std::lround(voxel.z())));
        // vox2ras and vox2ras-tkr are both in metres
        const Eigen::Vector4d scanner = volume->computeVox2Ras().cast<double>() * voxel;
        result.scanner = scanner.head<3>();
    }
    if (m_estimate && m_estimate->stc.data.cols() > 0) {
        const SourceEstimate& stc = m_estimate->stc;
        const Eigen::Index begin = hemisphere == 0 ? 0 : m_estimate->left_rows;
        const Eigen::Index end = hemisphere == 0 ? m_estimate->left_rows : std::ssize(stc.vertices);
        for (Eigen::Index r = begin; r < end; ++r) {
            if (stc.vertices[static_cast<std::size_t>(r)].value() == vertex) {
                const auto column = static_cast<Eigen::Index>(std::clamp<double>(std::round((m_view.time - stc.tmin) / std::max(stc.tstep, 1e-9f)), 0.0,
                                                                                 static_cast<double>(stc.data.cols() - 1)));
                result.value = stc.data(r, column);
                break;
            }
        }
    }
    m_pick = result;
    m_view.crosshair = {result.position.x(), result.position.y(), result.position.z()};
    notify(Change::Pick);
    notify(Change::View);
    return result;
}

//=============================================================================================================

void AnalyzeSession::set_view(AnalyzeViewState view)
{
    m_view = std::move(view);
    notify(Change::View);
}

//=============================================================================================================

std::array<double, 3> AnalyzeSession::effective_thresholds() const
{
    if (!m_view.auto_thresholds || !m_estimate || m_estimate->stc.data.size() == 0) {
        return m_view.thresholds;
    }
    // The percentiles of millions of values are computed once per estimate and side, not in every frame of playback
    const bool twoSided = viz::is_two_sided_colormap(shown_colormap());
    if (m_autoThresholds && std::get<0>(*m_autoThresholds) == m_estimate->stc.data.data() && std::get<1>(*m_autoThresholds) == twoSided) {
        return std::get<2>(*m_autoThresholds);
    }
    const Eigen::MatrixXd& data = m_estimate->stc.data;
    const viz::SourceColorLimits limits = viz::auto_source_color_limits(std::span<const double>(data.data(), static_cast<std::size_t>(data.size())), twoSided);
    const std::array<double, 3> values{limits.lower, limits.middle, limits.upper};
    m_autoThresholds.emplace(data.data(), twoSided, values);
    return values;
}

//=============================================================================================================

std::string AnalyzeSession::shown_colormap() const
{
    if (m_view.colormap != "auto") {
        return m_view.colormap;
    }
    return std::string(viz::auto_source_colormap(m_estimate && m_estimate->stc.data.size() > 0 && m_estimate->stc.data.minCoeff() < 0.0));
}

//=============================================================================================================

Expected<AnalyzeLabelEpochsRequest> AnalyzeSession::plan_label_epochs(const std::filesystem::path& raw, const std::vector<int>& events, const EpochParameters& epochs) const
{
    AnalyzeLabelEpochsRequest request;
    request.raw = raw;
    if (request.raw.empty()) {
        const File* latestRaw = latest(AnalyzeFileKind::Raw);
        if (latestRaw == nullptr) {
            return fail(ErrorCode::NotFound,
                        "spectral connectivity is computed over single trials and no raw data is open: of one averaged time course the phase locking value "
                        "and the coherence are 1 by construction");
        }
        request.raw = latestRaw->content->path;
    }
    if (!m_labels || m_labels->labels.size() < 2 || m_labels->modes.empty()) {
        return fail(ErrorCode::NotFound, "the connectivity needs the time courses of two labels or more");
    }
    // The epochs' estimates are those of the estimate shown: its operator, method, SNR and orientation
    const File* inverseFile = m_estimate ? file(m_estimate->inverse_id) : nullptr;
    if (inverseFile == nullptr || !inverseFile->content->inverse || m_morphShown) {
        return fail(ErrorCode::NotFound, "the connectivity needs an estimate computed here (analyze.results.apply_inverse): its inverse operator is applied to the epochs");
    }
    Expected<std::vector<Label>> parcels = parcellation_labels(m_labels->parcellation);
    if (!parcels) {
        return std::unexpected(parcels.error());
    }
    for (const std::string& name : m_labels->labels) {
        const auto found = std::ranges::find(*parcels, name, &Label::name);
        if (found == parcels->end()) {
            return fail(ErrorCode::NotFound, "{} has no label '{}'", m_subject.name, name);
        }
        request.labels.push_back(*found);
    }
    request.events = events;
    request.epochs = epochs;
    request.inverse = inverseFile->content->inverse;
    request.method = m_estimate->method;
    request.snr = m_estimate->snr;
    request.normal = m_estimate->normal;
    request.label_mode = m_labels->modes.front();
    return request;
}

//=============================================================================================================

Expected<Eigen::MatrixX3f> AnalyzeSession::label_centroids() const
{
    if (!m_labels || m_labels->labels.empty()) {
        return fail(ErrorCode::NotFound, "no label time courses");
    }
    Expected<std::vector<Label>> parcels = parcellation_labels(m_labels->parcellation);
    if (!parcels) {
        return std::unexpected(parcels.error());
    }
    const auto count = static_cast<Eigen::Index>(m_labels->labels.size());
    Eigen::MatrixX3f centroids(count, 3);
    for (Eigen::Index l = 0; l < count; ++l) {
        const auto found = std::ranges::find(*parcels, m_labels->labels[static_cast<std::size_t>(l)], &Label::name);
        if (found == parcels->end() || found->vertices.size() == 0) {
            return fail(ErrorCode::NotFound, "{} has no label '{}'", m_subject.name, m_labels->labels[static_cast<std::size_t>(l)]);
        }
        // The centroid of the label's vertices on the white matter surface, in MRI surface RAS
        Eigen::Vector3d sum = Eigen::Vector3d::Zero();
        int used = 0;
        for (Eigen::Index v = 0; v < found->vertices.size(); ++v) {
            if (const std::optional<Eigen::Vector3d> position = vertex_position(found->hemi, found->vertices(v), "white")) {
                sum += *position;
                ++used;
            }
        }
        if (used == 0) {
            return fail(ErrorCode::NotFound, "{} has no white matter surface for the label '{}'", m_subject.name, found->name);
        }
        centroids.row(l) = (sum / used).transpose().cast<float>();
    }
    return centroids;
}

//=============================================================================================================

void AnalyzeSession::set_network(ConnectivityNetwork network)
{
    m_network = std::make_shared<const ConnectivityNetwork>(std::move(network));
    notify(Change::Labels);
}

//=============================================================================================================

std::optional<AnalyzeTimeline> AnalyzeSession::timeline() const
{
    const auto* evoked = displayed_evoked();
    const bool comparing = evoked && evoked->id == m_selected && m_estimate && m_estimate->evoked_id != m_selected;
    if (!comparing && m_estimate && m_estimate->stc.times.size() > 0) {
        const SourceEstimate& stc = m_estimate->stc;
        const double tstep = stc.times.size() > 1 ? static_cast<double>(stc.times(1) - stc.times(0)) : static_cast<double>(stc.tstep);
        return AnalyzeTimeline{static_cast<double>(stc.times(0)), static_cast<double>(stc.times(stc.times.size() - 1)), tstep, "estimate"};
    }
    if (evoked) {
        const std::vector<Evoked>& conditions = evoked->content->evoked->evoked;
        const std::size_t condition = std::clamp<std::size_t>(static_cast<std::size_t>(std::max(m_view.condition, 0)), 0, conditions.empty() ? 0 : conditions.size() - 1);
        if (!conditions.empty() && conditions[condition].times.size() > 1) {
            const Eigen::RowVectorXf& times = conditions[condition].times;
            return AnalyzeTimeline{static_cast<double>(times(0)), static_cast<double>(times(times.size() - 1)), static_cast<double>(times(1) - times(0)), "evoked"};
        }
    }
    return std::nullopt;
}

//=============================================================================================================

bool AnalyzeSession::advance_playback(double elapsed)
{
    if (!m_view.playing) {
        return false;
    }
    const std::optional<AnalyzeTimeline> times = timeline();
    if (!times) {
        m_view.playing = false;
    } else {
        const AnalyzePlaybackStep step = analyze_playback_step(m_view, *times, elapsed);
        m_view.time = step.time;
        m_view.playing = !step.ended;
    }
    notify(Change::View);
    return true;
}

//=============================================================================================================

Expected<AnalyzeSession::EstimateState> AnalyzeSession::show_estimate_file(const std::string& id)
{
    const File* chosen = file(id);
    if (chosen == nullptr) {
        return fail(ErrorCode::NotFound, "no file '{}' is open", id);
    }
    if (chosen->content->kind != AnalyzeFileKind::SourceEstimate) {
        return fail(ErrorCode::InvalidArgument, "{} is no source estimate", utf8_from_path(chosen->content->path.filename()));
    }
    if (m_morphShown) {
        return fail(ErrorCode::InvalidArgument, "a morph to {} is shown", m_subject.name);
    }
    EstimateState replaced;
    replaced.estimate = m_estimate;
    replaced.labels = m_labels;
    replaced.network = m_network;
    replaced.pick = m_pick;
    replaced.view = m_view;
    if (Expected<void> loaded = load_estimate_files(*chosen); !loaded) {
        return std::unexpected(loaded.error());
    }
    if (replaced.labels) {
        notify(Change::Labels);
    }
    return replaced;
}

//=============================================================================================================

bool AnalyzeSession::set_step(const std::string& step)
{
    if (std::ranges::none_of(analyze_steps(), [&step](const AnalyzeStep& s) { return s.id == step; })) {
        return false;
    }
    m_step = step;
    notify(Change::Step);
    return true;
}

//=============================================================================================================

void AnalyzeSession::set_coregistration(AnalyzeCoregistration coreg)
{
    m_coreg = std::move(coreg);
    notify(Change::Coregistration);
}

//=============================================================================================================

std::optional<Transform> AnalyzeSession::head_to_mri() const
{
    // The head of the measurement belongs to the subject a morph came from, not to the one it is shown on
    if (m_morphShown) {
        return std::nullopt;
    }
    if (std::optional<Transform> coregistered = m_coreg.head_to_mri()) {
        return coregistered;
    }
    // A transform or operator of another subject places nothing on this one
    if (const File* trans = latest_of_subject(AnalyzeFileKind::Transform)) {
        if (Expected<Transform> read = read_trans(trans->content->path, FIFFV_COORD_HEAD, FIFFV_COORD_MRI)) {
            return *read;
        }
    }
    for (const AnalyzeFileKind kind : {AnalyzeFileKind::Inverse, AnalyzeFileKind::Forward}) {
        if (const File* operatorFile = latest_of_subject(kind)) {
            const Transform& mriHead = kind == AnalyzeFileKind::Inverse ? operatorFile->content->inverse->mri_head_t : operatorFile->content->forward->mri_head_t;
            if (mriHead.from == FIFFV_COORD_MRI && mriHead.to == FIFFV_COORD_HEAD) {
                return mriHead.inverted();
            }
            if (mriHead.from == FIFFV_COORD_HEAD && mriHead.to == FIFFV_COORD_MRI) {
                return mriHead;
            }
        }
    }
    return std::nullopt;
}

//=============================================================================================================

std::string AnalyzeSession::head_to_mri_source() const
{
    if (m_morphShown) {
        return {};
    }
    if (m_coreg.active()) {
        return "coregistration";
    }
    if (m_coreg.transform) {
        return utf8_from_path(m_coreg.transform_file.filename());
    }
    if (const File* trans = latest_of_subject(AnalyzeFileKind::Transform)) {
        return utf8_from_path(trans->content->path.filename());
    }
    for (const AnalyzeFileKind kind : {AnalyzeFileKind::Inverse, AnalyzeFileKind::Forward}) {
        if (const File* operatorFile = latest_of_subject(kind)) {
            const Transform& mriHead = kind == AnalyzeFileKind::Inverse ? operatorFile->content->inverse->mri_head_t : operatorFile->content->forward->mri_head_t;
            if (!mriHead.empty()) {
                return utf8_from_path(operatorFile->content->path.filename());
            }
        }
    }
    return {};
}

//=============================================================================================================

std::shared_ptr<const MRIVolume> AnalyzeSession::mri() const
{
    // A morph is shown on its subject's own T1, not on a volume opened for the subject it came from
    if (const File* volume = latest(AnalyzeFileKind::MriVolume); volume != nullptr && !m_morphShown) {
        return volume->content->volume;
    }
    const std::filesystem::path t1 = m_subject.t1();
    std::error_code error;
    if (t1.empty() || !std::filesystem::exists(t1, error)) {
        return nullptr;
    }
    if (m_t1Path != t1) {
        m_t1Path = t1;
        auto volume = std::make_shared<MRIVolume>();
        m_t1 = volume->read(utf8_from_path(t1)) && volume->isValid() ? std::move(volume) : nullptr;
    }
    return m_t1;
}

//=============================================================================================================

std::shared_ptr<const Project> AnalyzeSession::project() const
{
    const File* project = latest(AnalyzeFileKind::Project);
    return project != nullptr ? project->content->project : nullptr;
}

//=============================================================================================================

Expected<void> AnalyzeSession::write_project(const std::filesystem::path& path) const
{
    std::vector<AnalyzeExportFile> files;
    for (const File& f : m_files) {
        if (f.content->kind != AnalyzeFileKind::Project) {
            files.push_back(AnalyzeExportFile{f.content->path, analyze_role_of_kind(f.content->kind), f.processing});
        }
    }
    const std::shared_ptr<const Project> opened = project();
    const bool embed = to_lower(utf8_from_path(path.extension())) == ".mnx";
    const Project written = build_analyze_export_project(opened ? *opened : Project(), files, path, embed, m_subject.empty() ? std::string("subject") : m_subject.name);
    return MnaFile::write(written, path);
}

//=============================================================================================================

JSONObject AnalyzeSession::to_json() const
{
    JSONArray fileList;
    for (const File& f : m_files) {
        if (f.project.empty()) {
            JSONObject entry{{"path", utf8_from_path(f.content->path)}, {"kind", std::string(analyze_file_kind_name(f.content->kind))}, {"subject", f.subject}};
            if (!f.processing.empty()) {
                entry.insert("analyze_processing", f.processing);
            }
            fileList.append(entry);
        }
    }
    JSONObject json{{"subject", JSONObject{{"subjects_dir", utf8_from_path(m_subject.subjects_dir)}, {"name", m_subject.name}}},
                    {"files", fileList},
                    {"view", m_view.to_json()},
                    {"step", m_step}};
    if (m_estimate && m_estimate->method != "file") {
        JSONObject estimate{{"method", m_estimate->method}, {"snr", m_estimate->snr}, {"condition", m_estimate->condition_index}, {"baseline", m_estimate->baseline}, {"pick_ori", m_estimate->normal ? "normal" : "none"}};
        const auto* inverse = file(m_estimate->inverse_id);
        const auto* evoked = file(m_estimate->evoked_id);
        if (inverse && evoked) {
            estimate.insert("inverse", utf8_from_path(inverse->content->path));
            estimate.insert("evoked", utf8_from_path(evoked->content->path));
        }
        json.insert("estimate", estimate);
    }
    if (m_pick) {
        json.insert("pick", JSONObject{{"hemisphere", m_pick->hemisphere}, {"vertex", m_pick->vertex}});
    }
    if (m_coreg.active() || m_coreg.transform || m_coreg.mri_fiducials) {
        json.insert("coregistration", m_coreg.to_json());
    }
    if (m_dipoles) {
        // Each dipole as a row: time, position, moment, goodness of fit, khi^2, degrees of freedom, confidence volume
        JSONArray rows;
        for (const ECD& ecd : m_dipoles->set) {
            rows.append(JSONArray{static_cast<double>(ecd.time), static_cast<double>(ecd.rd.x()), static_cast<double>(ecd.rd.y()), static_cast<double>(ecd.rd.z()),
                                  static_cast<double>(ecd.Q.x()), static_cast<double>(ecd.Q.y()), static_cast<double>(ecd.Q.z()), static_cast<double>(ecd.good),
                                  static_cast<double>(ecd.khi2), static_cast<double>(ecd.nfree), static_cast<double>(ecd.conf_vol)});
        }
        // Member by member: GCC 14 at -O1 takes a temporary of an initializer list for uninitialized
        JSONObject saved;
        saved.insert("method", m_dipoles->method);
        saved.insert("condition", m_dipoles->condition);
        saved.insert("file", utf8_from_path(m_dipoles->file));
        saved.insert("nave", m_dipoles->nave);
        saved.insert("parameters", m_dipoles->parameters);
        saved.insert("selected", m_dipoles->selected);
        saved.insert("rows", rows);
        JSONArray kept;
        for (const AnalyzeKeptDipole& dipole : m_dipoles->kept) {
            const ECD& ecd = dipole.dipole;
            kept.append(JSONObject{{"name", dipole.name},
                                   {"condition", dipole.condition},
                                   {"channels", dipole.channels},
                                   {"row", JSONArray{static_cast<double>(ecd.time), static_cast<double>(ecd.rd.x()), static_cast<double>(ecd.rd.y()), static_cast<double>(ecd.rd.z()), static_cast<double>(ecd.Q.x()), static_cast<double>(ecd.Q.y()), static_cast<double>(ecd.Q.z()), static_cast<double>(ecd.good), static_cast<double>(ecd.khi2), static_cast<double>(ecd.nfree), static_cast<double>(ecd.conf_vol)}}});
        }
        saved.insert("kept", kept);
        json.insert("dipoles", saved);
    }
    return json;
}

//=============================================================================================================

std::vector<std::string> AnalyzeSession::from_json(const JSONObject& json)
{
    clear();
    std::vector<std::string> problems;
    const JSONObject subject = json["subject"].to_object(JSONObject());
    if (!subject["name"].to_std_string().empty()) {
        if (Expected<void> opened = open_subject(path_from_utf8(subject["subjects_dir"].to_std_string()), subject["name"].to_std_string()); !opened) {
            problems.push_back(opened.error().what());
        }
    }
    for (const JSONValue& entry : json["files"].to_array(JSONArray())) {
        const std::string path = entry["path"].to_std_string();
        const AnalyzeFileKind kind = analyze_file_kind_from_name(entry["kind"].to_std_string()).value_or(AnalyzeFileKind::Unknown);
        if (Expected<std::vector<std::string>> opened = open_file(path_from_utf8(path), kind, entry["subject"].to_std_string()); !opened) {
            problems.push_back(std::format("{}: {}", path, opened.error().what()));
        } else if (entry["analyze_processing"].is_array()) {
            set_processing(opened->front(), entry["analyze_processing"].to_array());
        }
    }
    AnalyzeViewState view;
    view.merge(json["view"].to_object(JSONObject()));
    if (const JSONObject estimate = json["estimate"].to_object(JSONObject()); !estimate.empty()) {
        const auto dependency = [&](const char* key, AnalyzeFileKind kind) -> const File* {
            if (!estimate.contains("inverse") && !estimate.contains("evoked")) {
                return latest(kind);
            }
            const auto path = path_from_utf8(estimate[key].to_string());
            const auto found = std::ranges::find_if(m_files, [&](const File& f) { return f.content->kind == kind && f.content->path == path; });
            return found == m_files.end() ? nullptr : &*found;
        };
        const auto* evoked = dependency("evoked", AnalyzeFileKind::Evoked);
        auto request = plan_estimate_for(dependency("inverse", AnalyzeFileKind::Inverse), evoked, std::string(estimate["method"].to_string("dSPM")), estimate["snr"].to_double(3.0),
                                         static_cast<int>(estimate["condition"].to_integer(0)), estimate["baseline"].to_bool(true), estimate["pick_ori"].to_std_string() == "normal");
        if (auto made = apply_planned_estimate(std::move(request)); !made) {
            problems.push_back(made.error().what());
        } else if (evoked && evoked != displayed_evoked()) {
            select_file(evoked->id);
        }
    }
    set_view(view);
    if (const JSONObject picked = json["pick"].to_object(JSONObject()); !picked.empty()) {
        static_cast<void>(pick(static_cast<int>(picked["hemisphere"].to_integer(0)), static_cast<int>(picked["vertex"].to_integer(0))));
        set_view(view);
    }
    if (const JSONObject coreg = json["coregistration"].to_object(JSONObject()); !coreg.empty()) {
        if (Expected<AnalyzeCoregistration> restored = analyze_coreg_from_json(m_subject.subjects_dir, m_subject.name, coreg); restored) {
            set_coregistration(std::move(*restored));
        } else {
            problems.push_back(std::format("coregistration: {}", restored.error().what()));
        }
    }
    if (const JSONObject saved = json["dipoles"].to_object(JSONObject()); !saved.empty()) {
        AnalyzeDipoles restored;
        restored.method = saved["method"].to_std_string();
        restored.condition = saved["condition"].to_std_string();
        restored.file = path_from_utf8(saved["file"].to_std_string());
        restored.nave = static_cast<int>(saved["nave"].to_integer(0));
        restored.parameters = saved["parameters"].to_object(JSONObject());
        // Each dipole as a row of 11 values, as to_json writes it
        const auto dipole_of = [&problems](const JSONValue& row) -> std::optional<ECD> {
            const JSONArray values = row.to_array(JSONArray());
            if (values.size() != 11) {
                problems.emplace_back("dipoles: a row has not 11 values");
                return std::nullopt;
            }
            const auto value = [&values](std::size_t i) {
                return static_cast<float>(values.at(i).to_double());
            };
            ECD ecd;
            ecd.valid = true;
            ecd.time = value(0);
            ecd.rd = Eigen::Vector3f(value(1), value(2), value(3));
            ecd.Q = Eigen::Vector3f(value(4), value(5), value(6));
            ecd.good = value(7);
            ecd.khi2 = value(8);
            ecd.nfree = static_cast<int>(std::lround(values.at(9).to_double()));
            ecd.conf_vol = value(10);
            return ecd;
        };
        for (const JSONValue& row : saved["rows"].to_array(JSONArray())) {
            if (const std::optional<ECD> ecd = dipole_of(row)) {
                restored.set.push_back(*ecd);
            }
        }
        for (const JSONValue& entry : saved["kept"].to_array(JSONArray())) {
            if (const std::optional<ECD> ecd = dipole_of(entry["row"])) {
                restored.kept.push_back(AnalyzeKeptDipole{.dipole = *ecd, .name = entry["name"].to_std_string(), .condition = entry["condition"].to_std_string(), .channels = entry["channels"].to_object(JSONObject())});
            }
        }
        const int selected = static_cast<int>(saved["selected"].to_integer(-1));
        restored.selected = selected >= -1 && selected < restored.set.size() ? selected : -1;
        set_dipoles(std::move(restored));
    }
    set_step(std::string(json["step"].to_string("data")));
    return problems;
}

//=============================================================================================================

JSONObject AnalyzeSession::status() const
{
    JSONArray fileList;
    for (const File& f : m_files) {
        fileList.append(JSONObject{{"id", f.id},
                                   {"path", utf8_from_path(f.content->path)},
                                   {"name", utf8_from_path(f.content->path.filename())},
                                   {"kind", std::string(analyze_file_kind_name(f.content->kind))},
                                   {"project", f.project},
                                   {"subject", f.subject}});
    }
    JSONObject json{{"subject", JSONObject{{"subjects_dir", utf8_from_path(m_subject.subjects_dir)}, {"name", m_subject.name}, {"surfaces", static_cast<std::int64_t>(m_subject.surfaces.size())}, {"parcellation", m_subject.aparc[0] != nullptr || m_subject.aparc[1] != nullptr}}},
                    {"files", fileList},
                    {"selected", m_selected},
                    {"step", m_step},
                    {"view", m_view.to_json()},
                    {"head_to_mri", head_to_mri_source()}};
    if (m_estimate) {
        const std::array<double, 3> limits = effective_thresholds();
        json.insert("estimate", JSONObject{{"method", m_estimate->method}, {"condition", m_estimate->condition}, {"snr", m_estimate->snr}, {"pick_ori", m_estimate->normal ? "normal" : "none"}, {"subject", m_estimate->subject}, {"sources", static_cast<std::int64_t>(m_estimate->stc.data.rows())}, {"samples", static_cast<std::int64_t>(m_estimate->stc.data.cols())}, {"thresholds", JSONArray{limits[0], limits[1], limits[2]}}});
    }
    if (m_labels) {
        json.insert("labels", m_labels->to_json());
    }
    if (m_morphOther) {
        json.insert("morph", JSONObject{{"shown", m_morphShown}, {"other_subject", m_morphOther->first.name}});
    }
    if (const std::optional<AnalyzePeak> top = peak()) {
        json.insert("peak", top->to_json());
    }
    if (m_pick) {
        json.insert("pick", m_pick->to_json());
    }
    if (m_coreg.active() || m_coreg.transform || m_coreg.mri_fiducials) {
        json.insert("coregistration", m_coreg.status());
    }
    if (m_dipoles) {
        const int best = m_dipoles->best();
        json.insert("dipoles", JSONObject{{"method", m_dipoles->method}, {"condition", m_dipoles->condition}, {"count", m_dipoles->set.size()}, {"selected", m_dipoles->selected}, {"best", best}, {"best_gof", best >= 0 ? JSONValue(100.0 * m_dipoles->set[best].good) : JSONValue(nullptr)}, {"file", utf8_from_path(m_dipoles->file)}, {"kept", static_cast<std::int64_t>(m_dipoles->kept.size())}});
    }
    return json;
}
