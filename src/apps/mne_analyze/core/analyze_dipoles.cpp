//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_dipoles.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Dipoles step of MNE Analyze: the analyze.dipoles.* commands on DipoleFit (mne_dipole_fit,
 *           mne.fit_dipole) and the .dip and .bdip files of MNE-C and xfit.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_dipoles.h"
#include "analyze_commands.h"
#include "analyze_inverse.h"
#include "analyze_results.h"
#include "analyze_schema.h"
#include "analyze_session.h"

#include <mne/channels/channels.h>
#include <mne/core/core.h>
#include <mne/engine/engine.h>
#include <mne/fwd/fwd.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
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

JSONArray mm_of(const Eigen::Vector3d& metres)
{
    return JSONArray{metres.x() * 1000.0, metres.y() * 1000.0, metres.z() * 1000.0};
}

/** @return @p values times @p scale. */
JSONArray scaled(const Eigen::RowVectorXd& values, double scale)
{
    std::vector<JSONValue> scaledValues;
    scaledValues.reserve(static_cast<std::size_t>(values.size()));
    for (const double value : values) {
        scaledValues.emplace_back(value * scale);
    }
    JSONArray array;
    for (JSONValue& value : scaledValues) {
        array.append(std::move(value));
    }
    return array;
}

/** A file a step reads: its path and, if it is open, its id. */
struct DipoleInput
{
    std::filesystem::path path;
    std::string id;
};

/** An opened file's id or a file of @p params[key]; else the file of one of @p kinds opened last; else the first fallback that exists. */
std::optional<DipoleInput> input_of(const AnalyzeSession& session, const JSONObject& params, const std::string& key, const std::vector<AnalyzeFileKind>& kinds,
                                    const std::vector<std::filesystem::path>& fallbacks)
{
    const std::string given = params[key].to_std_string();
    if (!given.empty()) {
        if (const AnalyzeSession::File* file = session.file(given)) {
            return DipoleInput{file->content->path, file->id};
        }
        return DipoleInput{path_from_utf8(given), {}};
    }
    for (auto it = session.files().rbegin(); it != session.files().rend(); ++it) {
        if (std::ranges::find(kinds, it->content->kind) != kinds.end()) {
            return DipoleInput{it->content->path, it->id};
        }
    }
    std::error_code error;
    for (const std::filesystem::path& fallback : fallbacks) {
        if (!fallback.empty() && std::filesystem::exists(fallback, error)) {
            return DipoleInput{fallback, {}};
        }
    }
    return std::nullopt;
}

/** The evoked responses a command of the step works on: the file, its conditions and the one chosen. */
struct DipoleResponses
{
    DipoleInput evoked;
    std::shared_ptr<const EvokedSet> set;
    int condition = 0;

    [[nodiscard]] const Evoked& responses() const
    {
        return set->evoked[static_cast<std::size_t>(condition)];
    }
};

/** The responses of @p params "evoked" and "condition": of the file opened, else read here. */
std::expected<DipoleResponses, CommandError> responses_of(const AnalyzeSession& session, const JSONObject& params)
{
    const std::optional<DipoleInput> evoked = input_of(session, params, "evoked", {AnalyzeFileKind::Evoked}, {});
    if (!evoked) {
        return std::unexpected(CommandError{"not_found", "no evoked responses", "open an -ave.fif (analyze.file.open) or the MNE sample data (analyze.sample.open)"});
    }
    DipoleResponses found{.evoked = *evoked, .set = nullptr, .condition = static_cast<int>(params["condition"].to_integer(0))};
    if (const AnalyzeSession::File* open = evoked->id.empty() ? nullptr : session.file(evoked->id); open != nullptr && open->content->evoked) {
        found.set = open->content->evoked;
    } else {
        Expected<EvokedSet> read = read_evokeds(evoked->path);
        if (!read) {
            return std::unexpected(analyze_error_of(read.error(), "give the -ave.fif of the evoked responses"));
        }
        found.set = std::make_shared<const EvokedSet>(std::move(*read));
    }
    if (found.condition < 0 || found.condition >= std::ssize(found.set->evoked)) {
        std::string names;
        for (std::size_t c = 0; c < found.set->evoked.size(); ++c) {
            names += std::format("{}{} '{}'", c == 0 ? "" : ", ", c, found.set->evoked[c].comment);
        }
        return std::unexpected(CommandError{"invalid_params", std::format("{} has no condition {}", utf8_from_path(evoked->path.filename()), found.condition),
                                            std::format("condition is the index of a condition: 0 to {} ({})", std::ssize(found.set->evoked) - 1, names)});
    }
    return found;
}

/** What a fit job computes and its finish shows. */
struct FitOutcome
{
    AnalyzeDipoles dipoles;
    std::vector<double> inner_skull_mm;           /**< Distance of each dipole to the inner skull, negative outside; empty for a sphere. */
    std::optional<Transform> forward_head_to_mri; /**< Of RAP-MUSIC and TRAP-MUSIC: the head to MRI transform of the forward solution. */
};

/** The dipoles with each one's place: what analyze.dipoles.list and the fit return. */
JSONObject dipoles_json(const AnalyzeSession& session, const std::vector<double>& inner_skull_mm = {})
{
    const AnalyzeDipoles* dipoles = session.dipoles();
    if (dipoles == nullptr) {
        return JSONObject{{"count", 0}};
    }
    JSONArray list;
    JSONObject best;
    const int bestIndex = dipoles->best();
    for (int i = 0; i < dipoles->set.size(); ++i) {
        JSONObject entry = analyze_dipole_json(dipoles->set[i], i);
        if (const std::optional<AnalyzeDipolePlace> place = session.dipole_place(i)) {
            for (const auto& [key, value] : place->to_json()) {
                if (key != "head_mm") {
                    entry.insert(key, value);
                }
            }
        }
        if (static_cast<std::size_t>(i) < inner_skull_mm.size()) {
            entry.insert("inner_skull_mm", inner_skull_mm[static_cast<std::size_t>(i)]);
        }
        if (static_cast<std::size_t>(i) < dipoles->courses.size()) {
            // A dipole of RAP-MUSIC or TRAP-MUSIC: where its scan found it and its course; of a refit: its course
            const AnalyzeDipoleCourse& course = dipoles->courses[static_cast<std::size_t>(i)];
            if (dipoles->method == "refit") {
                entry.insert("name", dipoles->parameters["names"][static_cast<std::size_t>(i)].to_std_string());
            } else {
                entry.insert("source", course.source);
                entry.insert("correlation", course.correlation);
            }
            JSONObject courses;
            courses.insert("times_ms", scaled(course.times, 1000.0));
            courses.insert("amplitude_nam", scaled(course.amplitude, 1e9));
            courses.insert("gof", scaled(course.gof, 1.0));
            entry.insert("course", courses);
        }
        if (i == bestIndex) {
            best = entry;
        }
        list.append(std::move(entry));
    }
    JSONObject json{{"method", dipoles->method},
                    {"condition", dipoles->condition},
                    {"nave", dipoles->nave},
                    {"file", utf8_from_path(dipoles->file)},
                    {"count", dipoles->set.size()},
                    {"selected", dipoles->selected},
                    {"best", bestIndex >= 0 ? JSONValue(best) : JSONValue(nullptr)},
                    {"parameters", dipoles->parameters},
                    {"dipoles", list}};
    if (dipoles->explained) {
        json.insert("explained_percent", *dipoles->explained);
    }
    if (dipoles->model_gof.size() > 0 && !dipoles->courses.empty()) {
        json.insert("model", JSONObject{{"times_ms", scaled(dipoles->courses.front().times, 1000.0)}, {"gof", scaled(dipoles->model_gof, 1.0)}});
    }
    json.insert("kept", static_cast<std::int64_t>(dipoles->kept.size()));
    return json;
}

/** @return The distance of each dipole (head coordinates) to the inner skull of @p bem (MRI), m, negative outside; empty if it has none. */
std::vector<double> inner_skull_distances(const std::filesystem::path& bem, const Transform& head_to_mri, const Dipole& set)
{
    const Expected<BEMSurfaceSet> surfaces = BEMSurfaceSet::read(bem, false);
    if (!surfaces) {
        return {};
    }
    const BEMSurface* inner = nullptr;
    for (std::size_t s = 0; s < surfaces->size(); ++s) {
        if ((*surfaces)[s].id == FIFFV_BEM_SURF_ID_BRAIN && (*surfaces)[s].coord_frame == FIFFV_COORD_MRI) {
            inner = &(*surfaces)[s];
        }
    }
    if (inner == nullptr || inner->rr.rows() == 0 || inner->nn.rows() != inner->rr.rows()) {
        return {};
    }
    const Eigen::Matrix4d trans = head_to_mri.trans.cast<double>();
    std::vector<double> distances;
    for (const ECD& ecd : set) {
        const Eigen::Vector3f at = (trans * ecd.rd.cast<double>().homogeneous()).head<3>().cast<float>();
        Eigen::Index nearest = 0;
        const float squared = (inner->rr.rowwise() - at.transpose()).rowwise().squaredNorm().minCoeff(&nearest);
        // The normals of the inner skull point out of the brain
        const bool outside = (at - inner->rr.row(nearest).transpose()).dot(inner->nn.row(nearest).transpose()) > 0.0f;
        distances.push_back((outside ? -1.0 : 1.0) * std::sqrt(static_cast<double>(squared)));
    }
    return distances;
}

/**
 * @return The first and last sample of @p times in the window [tmin, tmax] as mne.Evoked.crop(tmin, tmax) takes it:
 *         from the sample nearest tmin to the sample nearest tmax, both included; nothing for none.
 */
std::optional<std::pair<Eigen::Index, Eigen::Index>> window_of(const Eigen::RowVectorXf& times, double sfreq, double tmin, double tmax)
{
    // As MNE-Python's _time_mask: the bounds go to half a sample around the samples nearest to them
    const double low = std::round(tmin * sfreq) - 0.5;
    const double high = std::round(tmax * sfreq) + 0.5;
    Eigen::Index first = -1;
    Eigen::Index last = -1;
    for (Eigen::Index i = 0; i < times.size(); ++i) {
        const double sample = static_cast<double>(times(i)) * sfreq;
        if (sample >= low && sample <= high) {
            first = first < 0 ? i : first;
            last = i;
        }
    }
    if (first < 0) {
        return std::nullopt;
    }
    return std::make_pair(first, last);
}

/** The channels a fit uses, as MNE-Python picks them from evoked before mne.fit_dipole. */
struct ChannelChoice
{
    StringList names;        /**< The channels in the order of the responses, the bad ones left out. */
    JSONObject json;         /**< meg_type, selection, channels, exclude and the count, for the parameters. */
    bool restricted = false; /**< Whether they are fewer than every channel of the types fitted. */
};

/** @return The groups of the Vectorview selection file (mne.read_vectorview_selection), empty if it cannot be read. */
std::vector<ChannelSelection> vectorview_selections()
{
    return ChannelSelectionFile::read_sel(resource_path("general/selectionGroups/mne_browse_raw_vv.sel")).value_or(std::vector<ChannelSelection>{});
}

/** The channels of @p params: of the types asked for, in the selections and channels given, the bad and excluded ones left out. */
std::expected<ChannelChoice, CommandError> channels_of(const Info& info, const JSONObject& params)
{
    const auto list_of = [&params](const char* key) {
        const JSONValue& value = params[key];
        return value.is_string() ? (value.to_string().empty() ? StringList{} : StringList{value.to_std_string()}) : value.to_array(JSONArray()).to_string_list();
    };
    const bool meg = params["meg"].to_bool(true);
    const bool eeg = params["eeg"].to_bool(false);
    const std::string megType(params["meg_type"].to_string("all"));
    if (megType != "all" && megType != "grad" && megType != "mag") {
        return std::unexpected(CommandError{"invalid_params", std::format("meg_type '{}' is none of all, grad and mag", megType), "meg_type all, grad or mag"});
    }
    StringList types;
    if (meg) {
        types.push_back(megType == "all" ? "meg" : megType);
    }
    if (eeg) {
        types.emplace_back("eeg");
    }
    StringList names;
    for (const std::string& type : types) {
        if (const Expected<Eigen::RowVectorXi> picked = info.pick(StringList{type}, true)) {
            for (const int index : *picked) {
                names.push_back(info.ch_names[static_cast<std::size_t>(index)]);
            }
        }
    }
    // In channel order, as mne.pick keeps it for types
    std::ranges::sort(names, {}, [&info](const std::string& name) { return index_of(info.ch_names, name); });
    const StringList selections = list_of("selection");
    const StringList explicitChannels = list_of("channels");
    const StringList excluded = list_of("exclude");
    if (!selections.empty()) {
        const std::vector<ChannelSelection> groups = vectorview_selections();
        StringList inGroups;
        for (const std::string& selection : selections) {
            bool found = false;
            for (const ChannelSelection& group : groups) {
                if (group.name.find(selection) != std::string::npos) {
                    found = true;
                    inGroups.insert(inGroups.end(), group.channels.begin(), group.channels.end());
                }
            }
            if (!found) {
                std::string known;
                for (const ChannelSelection& group : groups) {
                    known += (known.empty() ? "" : ", ") + group.name;
                }
                return std::unexpected(CommandError{"invalid_params", std::format("no channel selection is named like '{}'", selection), std::format("selection is one of {} or a part of a name", known)});
            }
        }
        std::erase_if(names, [&inGroups](const std::string& name) { return !has_channel(inGroups, name); });
    }
    if (!explicitChannels.empty()) {
        for (const std::string& name : explicitChannels) {
            if (!has_channel(info.ch_names, name)) {
                return std::unexpected(CommandError{"invalid_params", std::format("the responses have no channel {}", name), "channels are names of the responses' channels, e.g. MEG 1332"});
            }
        }
        std::erase_if(names, [&explicitChannels](const std::string& name) { return !has_channel(explicitChannels, name); });
    }
    std::erase_if(names, [&excluded](const std::string& name) { return has_channel(excluded, name); });
    if (names.empty()) {
        return std::unexpected(CommandError{"invalid_params", "no good channel is left to fit to", "choose channel types, selections and channels that share good channels"});
    }
    ChannelChoice choice;
    choice.restricted = megType != "all" || !selections.empty() || !explicitChannels.empty() || !excluded.empty();
    choice.json = JSONObject{{"meg_type", megType},
                             {"selection", JSONArray::from_string_list(selections)},
                             {"channels", JSONArray::from_string_list(explicitChannels)},
                             {"exclude", JSONArray::from_string_list(excluded)},
                             {"count", static_cast<std::int64_t>(names.size())}};
    choice.names = std::move(names);
    return choice;
}

/** @return A kept dipole's name: its condition, its channels and its time, e.g. "Left Auditory, Right-temporal, 69.9 ms". */
std::string kept_name(const std::string& condition, const JSONObject& channels, const ECD& ecd)
{
    std::string what;
    const StringList selections = channels["selection"].to_array(JSONArray()).to_string_list();
    if (!selections.empty()) {
        what = join(selections, "+");
    } else if (!channels["channels"].to_array(JSONArray()).empty()) {
        what = std::format("{} channels", channels["count"].to_integer());
    }
    if (channels["meg_type"].to_string("all") != "all") {
        what += std::string(what.empty() ? "" : " ") + channels["meg_type"].to_std_string();
    }
    std::string name = condition.empty() ? std::string("file") : condition;
    if (!what.empty()) {
        name += ", " + what;
    }
    return std::format("{}, {:.1f} ms", name, ecd.time * 1000.0f);
}

/** What a fit and a refit share: the settings of DipoleFit and what the step shows of them. */
struct PreparedFit
{
    std::shared_ptr<DipoleFitSettings> settings;
    std::string condition;
    int nave = 0;
    JSONObject channels;
    JSONObject parameters;
    double first_ms = 0.0;
    double last_ms = 0.0;
    std::filesystem::path bem;
    std::optional<Transform> head_to_mri;
};

/** The session's head to MRI transform written for DipoleFit to read; the file goes with it. */
class TransformFile
{
public:
    /**
     * @return The file, named in @p settings mriname; nothing without a transform or if it cannot be written.
     */
    static std::optional<TransformFile> write(const std::optional<Transform>& head_to_mri, const void* owner, DipoleFitSettings& settings)
    {
        if (!head_to_mri) {
            return std::nullopt;
        }
        static std::atomic<int> counter{0};
        std::error_code error;
        TransformFile file;
        file.m_path = std::filesystem::temp_directory_path(error) / path_from_utf8(std::format("mne_analyze_dipoles_{}_{}-trans.fif", reinterpret_cast<std::uintptr_t>(owner), counter++));
        if (Expected<void> written = write_trans(file.m_path, *head_to_mri); !written) {
            Log::warning("{}", written.error().what());
            file.m_path.clear();
            return std::nullopt;
        }
        settings.mriname = utf8_from_path(file.m_path);
        return file;
    }

    TransformFile() = default;
    TransformFile(const TransformFile&) = delete;
    TransformFile& operator=(const TransformFile&) = delete;
    TransformFile(TransformFile&& other) noexcept
    : m_path(std::exchange(other.m_path, {}))
    {
    }
    TransformFile& operator=(TransformFile&&) = delete;
    ~TransformFile()
    {
        std::error_code error;
        if (!m_path.empty()) {
            std::filesystem::remove(m_path, error);
        }
    }

private:
    std::filesystem::path m_path;
};

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int AnalyzeDipoles::best() const
{
    int best = -1;
    for (int i = 0; i < set.size(); ++i) {
        if (best < 0 || set[i].good > set[best].good) {
            best = i;
        }
    }
    return best;
}

//=============================================================================================================

JSONObject AnalyzeDipolePlace::to_json() const
{
    const bool onSubject = vertex >= 0;
    return JSONObject{{"frame", mri ? "MRI (surface RAS)" : "head"},
                      {"position_mm", mm_of(mri ? *mri : head)},
                      {"head_mm", mm_of(head)},
                      {"orientation_mri", mri_moment ? JSONValue(JSONArray{mri_moment->x(), mri_moment->y(), mri_moment->z()}) : JSONValue(nullptr)},
                      {"hemisphere", onSubject ? JSONValue(std::string(hemisphere == 0 ? "lh" : "rh")) : JSONValue(nullptr)},
                      {"vertex", onSubject ? JSONValue(vertex) : JSONValue(nullptr)},
                      {"label", label},
                      {"white_distance_mm", onSubject ? JSONValue(distance * 1000.0) : JSONValue(nullptr)}};
}

//=============================================================================================================

JSONObject mne::analyze_dipole_json(const ECD& ecd, int index)
{
    const Eigen::Vector3d moment = ecd.Q.cast<double>();
    const double amplitude = moment.norm();
    const Eigen::Vector3d orientation = amplitude > 0.0 ? Eigen::Vector3d(moment / amplitude) : Eigen::Vector3d::Zero();
    // Member by member: GCC 14 at -O1 takes a temporary of an initializer list for uninitialized
    JSONObject json;
    json.insert("index", index);
    json.insert("time_ms", static_cast<double>(ecd.time) * 1000.0);
    json.insert("head_mm", mm_of(ecd.rd.cast<double>()));
    json.insert("orientation", JSONArray{orientation.x(), orientation.y(), orientation.z()});
    json.insert("amplitude_nam", amplitude * 1e9);
    json.insert("gof", static_cast<double>(ecd.good) * 100.0);
    json.insert("khi2", static_cast<double>(ecd.khi2));
    json.insert("nfree", ecd.nfree);
    if (ecd.conf_vol > 0.0f) {
        json.insert("conf_vol_mm3", static_cast<double>(ecd.conf_vol) * 1e9);
    } else {
        json.insert("conf_vol_mm3", JSONValue(nullptr));
    }
    return json;
}

//=============================================================================================================

std::filesystem::path mne::analyze_dipole_file(const std::filesystem::path& evoked, const std::string& condition, const std::string& method, bool binary)
{
    const std::string slug = analyze_file_slug(condition);
    return evoked.parent_path() / path_from_utf8(std::format("{}{}{}-{}.{}", analyze_fiff_stem(evoked), slug.empty() ? "" : "-", slug, method, binary ? "bdip" : "dip"));
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void AnalyzeCommands::push_dipoles_undo(const std::string& command, const std::string& label, std::optional<AnalyzeDipoles> before, AnalyzeViewState view_before)
{
    std::optional<AnalyzeDipoles> after;
    if (const AnalyzeDipoles* now = m_session.dipoles()) {
        after = *now;
    }
    m_application.history().push(viz::UndoableChange{.command = command,
                                                     .label = label,
                                                     .undo =
                                                         [this, before = std::move(before), view_before]() {
                                                             m_session.set_dipoles(before);
                                                             m_session.set_view(view_before);
                                                             m_application.session().set_dirty();
                                                         },
                                                     .redo =
                                                         [this, after = std::move(after), view_after = m_session.view()]() {
                                                             m_session.set_dipoles(after);
                                                             m_session.set_view(view_after);
                                                             m_application.session().set_dirty();
                                                         }});
    m_application.session().set_dirty();
}

//=============================================================================================================

void AnalyzeCommands::show_dipole(int index, bool face)
{
    // The views go to the dipole: the MRI crosshair to where it lies, the time to when it was fitted; facing it, the
    // brain turns to the side of its hemisphere
    m_session.select_dipole(index);
    const AnalyzeDipoles* dipoles = m_session.dipoles();
    if (dipoles == nullptr || index < 0 || index >= dipoles->set.size()) {
        return;
    }
    AnalyzeViewState view = m_session.view();
    view.time = dipoles->set[index].time;
    if (const std::optional<AnalyzeDipolePlace> place = m_session.dipole_place(index); place && place->mri) {
        view.crosshair = {place->mri->x(), place->mri->y(), place->mri->z()};
        if (face && place->vertex >= 0) {
            view.hemisphere = place->hemisphere == 0 ? "lh" : "rh";
            view.preset = "lateral";
        }
    }
    m_session.set_view(std::move(view));
}

//=============================================================================================================

void AnalyzeCommands::register_dipole_commands()
{
    const auto bem_folder = [this]() {
        return m_session.subject().empty() ? std::filesystem::path() : m_session.subject().subjects_dir / path_from_utf8(m_session.subject().name) / "bem";
    };

    // The channel choice of a fit or refit, as MNE-Python picks the channels of evoked before mne.fit_dipole
    const JSONObject channelProperties{
        {"meg", analyze_bool_property("MEG", "Fit to the MEG channels.", true)},
        {"eeg", analyze_bool_property("EEG", "Fit to the EEG channels (the BEM needs three layers).", false)},
        {"meg_type", [] {
             JSONObject schema = analyze_enum_schema({"all", "grad", "mag"}, "The MEG sensors: all, the gradiometers or the magnetometers (evoked.pick(\"grad\")).", "all");
             schema.insert("title", "MEG sensors");
             return schema;
         }()},
        {"selection", JSONObject{{"type", "array"}, {"title", "Selection"}, {"items", JSONObject{{"type", "string"}}}, {"description", "Regions of the Vectorview channel selections, as mne.read_vectorview_selection names them (Vertex, Left-temporal, Right-temporal, "
                                                                                                                                       "Left-parietal, Right-parietal, Left-occipital, Right-occipital, Left-frontal, Right-frontal, EEG 1-32, ...; a part of a name picks "
                                                                                                                                       "every region it is in, e.g. temporal); empty for all channels."}}},
        {"channels", JSONObject{{"type", "array"}, {"title", "Channels"}, {"items", JSONObject{{"type", "string"}}}, {"description", "Only these channels, e.g. MEG 1332; empty for all."}}},
        {"exclude", JSONObject{{"type", "array"}, {"title", "Exclude"}, {"items", JSONObject{{"type", "string"}}}, {"description", "Channels to leave out besides the bad ones, which are always left out."}}}};

    // What a fit and a refit share: the responses, the window, the channels, the noise covariance, the head model
    const auto prepare = [this, bem_folder](const JSONObject& params, double defaultTmin, double defaultTmax) -> std::expected<PreparedFit, CommandError> {
        std::expected<DipoleResponses, CommandError> chosen = responses_of(m_session, params);
        if (!chosen) {
            return std::unexpected(chosen.error());
        }
        const DipoleInput* evoked = &chosen->evoked;
        const int condition = chosen->condition;
        const Evoked& responses = chosen->responses();
        const double tmin = params["tmin"].to_double(defaultTmin);
        const double tmax = params["tmax"].to_double(defaultTmax);
        if (tmax < tmin) {
            return std::unexpected(CommandError{"invalid_params", std::format("the window ends at {:g} s before it starts at {:g} s", tmax, tmin),
                                                "tmin <= tmax, in seconds, e.g. 0.07 and 0.08 for the auditory N100"});
        }
        const auto window = window_of(responses.times, responses.info.sfreq, tmin, tmax);
        if (!window || responses.times.size() < 2) {
            return std::unexpected(CommandError{"invalid_params", std::format("no sample of '{}' lies between {:g} and {:g} s", responses.comment, tmin, tmax),
                                                std::format("the responses run from {:.4f} to {:.4f} s", responses.times.size() > 0 ? responses.times(0) : 0.0f,
                                                            responses.times.size() > 0 ? responses.times(responses.times.size() - 1) : 0.0f)});
        }
        const bool meg = params["meg"].to_bool(true);
        const bool eeg = params["eeg"].to_bool(false);
        if (!meg && !eeg) {
            return std::unexpected(CommandError{"invalid_params", "neither MEG nor EEG", "fit to at least one of them"});
        }
        std::expected<ChannelChoice, CommandError> channels = channels_of(responses.info, params);
        if (!channels) {
            return std::unexpected(channels.error());
        }
        const std::optional<DipoleInput> cov =
            input_of(m_session, params, "covariance", {AnalyzeFileKind::Covariance}, {evoked->path.parent_path() / path_from_utf8(analyze_fiff_stem(evoked->path) + "-cov.fif")});
        std::error_code error;
        if (!cov || !std::filesystem::exists(cov->path, error)) {
            return std::unexpected(CommandError{"not_found", "no noise covariance", "compute one in the Covariance step (analyze.covariance.compute) or open a -cov.fif"});
        }
        // Checked here, not in the fit: the noise of every channel type of the fit (an empty-room covariance has no EEG)
        if (Expected<Covariance> noise = read_cov(cov->path); !noise) {
            return std::unexpected(analyze_error_of(noise.error(), "give a noise covariance (-cov.fif) of these responses"));
        } else {
            const auto type_of = [&responses](const std::string& channel) {
                const int k = responses.info.channelIndex(channel);
                try {
                    return k >= 0 ? responses.info.channel_type(k) : std::string();
                } catch (const std::invalid_argument&) {
                    return std::string();
                }
            };
            for (const auto& [wanted, type, name] : {std::tuple{meg, std::string_view("meg"), "MEG"}, std::tuple{eeg, std::string_view("eeg"), "EEG"}}) {
                const bool covered = std::ranges::any_of(noise->names, [&](const std::string& channel) {
                    const std::string kind = type_of(channel);
                    return type == "eeg" ? kind == "eeg" : (kind == "grad" || kind == "mag");
                });
                if (wanted && !covered) {
                    return std::unexpected(CommandError{"invalid_params", std::format("the noise covariance {} has no {} channel of the responses", utf8_from_path(cov->path.filename()), name),
                                                        std::format("fit without {} ({}: false) or give a covariance with them (covariance)", name, type)});
                }
            }
        }
        const std::string model(params["model"].to_string("bem"));
        const std::string subject = m_session.subject().name;
        std::optional<DipoleInput> bem;
        if (model == "bem") {
            const std::filesystem::path single = bem_folder() / path_from_utf8(subject + "-5120-bem-sol.fif");
            const std::filesystem::path layered = bem_folder() / path_from_utf8(subject + "-5120-5120-5120-bem-sol.fif");
            bem = input_of(m_session, params, "bem_solution", {AnalyzeFileKind::BemSolution}, eeg ? std::vector<std::filesystem::path>{layered} : std::vector<std::filesystem::path>{single, layered});
            if (!bem || !std::filesystem::exists(bem->path, error)) {
                return std::unexpected(CommandError{"not_found", "no BEM solution", "compute one in the Anatomy step (analyze.anatomy.bem_solution), open a -bem-sol.fif or use model sphere"});
            }
        }
        // The fit runs in head coordinates; the BEM and the guesses lie in the MRI and need the session's transform
        const std::optional<Transform> headToMri = m_session.head_to_mri();
        if (model == "bem" && !headToMri) {
            return std::unexpected(CommandError{"not_found", std::format("{} no head to MRI transform: the BEM cannot be placed in the head", placement_issue_tag(PlacementIssue::MissingTransform)),
                                                "align the head and the MRI (the Alignment step) or open a -trans.fif, or use model sphere"});
        }
        std::array<double, 3> origin{0.0, 0.0, 40.0};
        if (const JSONArray given = params["origin"].to_array(JSONArray()); given.size() == 3) {
            for (std::size_t k = 0; k < 3; ++k) {
                origin.at(k) = given.at(k).to_double();
            }
        }

        PreparedFit prepared;
        auto settings = std::make_shared<DipoleFitSettings>();
        prepared.settings = settings;
        settings->measname = utf8_from_path(evoked->path);
        settings->setno = condition + 1;
        settings->include_meg = meg;
        settings->include_eeg = eeg;
        if (channels->restricted) {
            settings->ch_names = channels->names;
        }
        // Every sample of the window: from the first one to just after the last
        const float sfreq = static_cast<float>(responses.info.sfreq);
        settings->tstep = 1.0f / sfreq;
        settings->tmin = responses.times(window->first);
        settings->tmax = responses.times(window->second) + 0.5f * settings->tstep;
        if (params["baseline"].to_bool(true) && responses.times(0) < 0.0f) {
            settings->bmin = responses.times(0);
            settings->bmax = 0.0f;
            settings->do_baseline = true;
        }
        settings->noisename = utf8_from_path(cov->path);
        settings->bemname = bem ? utf8_from_path(bem->path) : std::string();
        settings->r0 = Eigen::Vector3f(static_cast<float>(origin[0] / 1000.0), static_cast<float>(origin[1] / 1000.0), static_cast<float>(origin[2] / 1000.0));
        settings->guess_grid = static_cast<float>(params["guess_grid"].to_double(20.0) / 1000.0);
        settings->guess_mindist = static_cast<float>(params["guess_mindist"].to_double(5.0) / 1000.0);
        settings->guess_exclude = static_cast<float>(params["guess_exclude"].to_double(20.0) / 1000.0);
        settings->mag_reg = static_cast<float>(params["mag_reg"].to_double(0.0));
        settings->grad_reg = static_cast<float>(params["grad_reg"].to_double(0.0));
        settings->eeg_reg = static_cast<float>(params["eeg_reg"].to_double(0.0));
        settings->fit_tol = static_cast<float>(params["tol"].to_double(0.05) / 1000.0);
        // mne.fit_dipole uses the normal coil definitions
        settings->accurate = false;

        prepared.condition = responses.comment;
        prepared.nave = responses.nave;
        prepared.channels = channels->json;
        prepared.first_ms = static_cast<double>(responses.times(window->first)) * 1000.0;
        prepared.last_ms = static_cast<double>(responses.times(window->second)) * 1000.0;
        prepared.parameters = JSONObject{{"evoked", utf8_from_path(evoked->path)},
                                         {"condition", condition},
                                         {"tmin", static_cast<double>(settings->tmin)},
                                         {"tmax", static_cast<double>(responses.times(window->second))},
                                         {"samples", static_cast<std::int64_t>(window->second - window->first + 1)},
                                         {"baseline", settings->bmax < BIG_TIME},
                                         {"covariance", utf8_from_path(cov->path)},
                                         {"model", model},
                                         {"bem_solution", bem ? JSONValue(utf8_from_path(bem->path)) : JSONValue(nullptr)},
                                         {"origin_mm", model == "sphere" ? JSONValue(JSONArray{origin[0], origin[1], origin[2]}) : JSONValue(nullptr)},
                                         {"transform", m_session.head_to_mri_source()},
                                         {"meg", meg},
                                         {"eeg", eeg},
                                         {"channel_selection", channels->json},
                                         {"guess_grid_mm", params["guess_grid"].to_double(20.0)},
                                         {"guess_mindist_mm", params["guess_mindist"].to_double(5.0)},
                                         {"guess_exclude_mm", params["guess_exclude"].to_double(20.0)},
                                         {"regularization", JSONObject{{"mag", static_cast<double>(settings->mag_reg)}, {"grad", static_cast<double>(settings->grad_reg)}, {"eeg", static_cast<double>(settings->eeg_reg)}}},
                                         {"tol_mm", params["tol"].to_double(0.05)}};
        prepared.bem = bem ? bem->path : std::filesystem::path();
        prepared.head_to_mri = headToMri;
        return prepared;
    };

    //=========================================================================================================
    // Fit
    //=========================================================================================================

    CommandEntry fit;
    fit.id = "analyze.dipoles.fit";
    fit.label = "Fit dipoles";
    fit.group = "Dipoles";
    fit.menu_path = "Dipoles/Fit Dipoles\xE2\x80\xA6";
    fit.description = "Fits an equivalent current dipole to the evoked responses at every sample of a time window, as mne.fit_dipole(evoked, cov, bem, trans) "
                      "and MNE-C's mne_dipole_fit do: the data and the fields whitened with the noise covariance (scaled by the number of averages) "
                      "and projected with the projectors of the responses, the best point of a guess grid inside the inner skull refined by simplex "
                      "searches until the position is accurate to tol; the moment, goodness of fit, khi^2 and the volume of the 95 % confidence "
                      "ellipsoid. The channels are those of the types asked for (meg, eeg, meg_type), in the selections and channels given, the bad and "
                      "excluded ones left out, as mne.fit_dipole(evoked.pick(channels), ...). The BEM model needs the head to MRI transform of the "
                      "session (Alignment step or a -trans.fif). Shows the dipoles in the brain and the MRI and their time courses, the best one "
                      "selected; keep keeps the best one for comparison and refits (analyze.dipoles.kept, analyze.dipoles.refit).";
    JSONObject fitProperties{
        {"evoked", analyze_file_property("Evoked responses", "An opened file's id or an -ave.fif; empty for the one opened last.")},
        {"condition", JSONObject{{"type", "integer"}, {"title", "Condition"}, {"minimum", 0}, {"default", 0}, {"description", "The index of the condition, e.g. 0 for 'Left Auditory' of the sample data."}}},
        {"tmin", analyze_number_property("Start", "Start of the window, s: every sample from it to tmax is fitted.", 0.07, -10.0, 60.0, "s")},
        {"tmax", analyze_number_property("End", "End of the window, s.", 0.08, -10.0, 60.0, "s")},
        {"baseline", analyze_bool_property("Baseline", "Subtract the mean before the stimulus, as baseline=(None, 0).", true)},
        {"covariance", analyze_file_property("Noise covariance", "An opened file's id or a -cov.fif; empty for the one opened last or <stem>-cov.fif next to the responses.")},
        {"model", analyze_enum_schema({"bem", "sphere"}, "The head model: the BEM solution, or a sphere around origin.", "bem")},
        {"bem_solution",
         analyze_file_property("BEM solution", "An opened file's id or a -bem-sol.fif; empty for the one opened last or the subject's 5120 solution (three layers with EEG).")},
        {"origin", JSONObject{{"type", "array"}, {"title", "Sphere origin"}, {"items", JSONObject{{"type", "number"}}}, {"minItems", 3}, {"maxItems", 3}, {"default", JSONArray{0.0, 0.0, 40.0}}, {"x-unit", "mm"}, {"description", "The origin of the sphere model in head coordinates, mm."}}},
        {"guess_grid", analyze_number_property("Guess grid", "Spacing of the grid of first guesses inside the inner skull, mm (mne.fit_dipole: 20, MNE-C: 10).", 20.0, 2.0, 50.0, "mm")},
        {"guess_mindist", analyze_number_property("Guess distance", "Leave out guesses closer than this to the inner skull, mm.", 5.0, 0.0, 30.0, "mm")},
        {"guess_exclude", analyze_number_property("Guess exclusion", "Leave out guesses closer than this to the centre of the inner skull, mm.", 20.0, 0.0, 60.0, "mm")},
        {"mag_reg", analyze_number_property("Magnetometer regularisation", "Fraction of the mean magnetometer variance added to the noise covariance (mne.fit_dipole: 0, MNE-C: 0.1).", 0.0, 0.0, 1.0)},
        {"grad_reg", analyze_number_property("Gradiometer regularisation", "Fraction of the mean gradiometer variance added (mne.fit_dipole: 0, MNE-C: 0.1).", 0.0, 0.0, 1.0)},
        {"eeg_reg", analyze_number_property("EEG regularisation", "Fraction of the mean EEG variance added (mne.fit_dipole: 0, MNE-C: 0.1).", 0.0, 0.0, 1.0)},
        {"tol", analyze_number_property("Accuracy", "Accuracy of the positions, mm (the tol of mne.fit_dipole, 0.05); 0 for MNE-C's two simplex passes alone.", 0.05, 0.0, 5.0, "mm")},
        {"keep", analyze_bool_property("Keep the best", "Keep the best dipole of the fit for comparison and refits (analyze.dipoles.keep).", false)}};
    for (const auto& [key, value] : channelProperties) {
        fitProperties.insert(key, value);
    }
    fit.params = analyze_object_schema(fitProperties);
    fit.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"method\", \"condition\", \"nave\", \"count\", \"selected\", \"best\", \"parameters\", \"kept\", \"dipoles\": "
                                       "[{\"index\", \"time_ms\", \"head_mm\", \"orientation\", \"amplitude_nam\", \"gof\", \"khi2\", \"nfree\", \"conf_vol_mm3\", \"frame\", "
                                       "\"position_mm\", \"orientation_mri\", \"hemisphere\", \"vertex\", \"label\", \"white_distance_mm\", \"inner_skull_mm\"}]}");
    fit.effects = EffectConfigure;
    fit.examples = {JSONObject{{"condition", 0}, {"tmin", 0.07}, {"tmax", 0.08}},
                    JSONObject{{"condition", 0}, {"tmin", 0.07}, {"tmax", 0.09}, {"selection", JSONArray{"Right-temporal"}}, {"keep", true}},
                    JSONObject{{"condition", 1}, {"model", "sphere"}, {"origin", JSONArray{0.0, 0.0, 40.0}}, {"meg", true}, {"eeg", true}, {"covariance", "MEG/sample/sample_audvis-cov.fif"}}};
    add_job(std::move(fit), [this, prepare](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        std::expected<PreparedFit, CommandError> prepared = prepare(params, 0.07, 0.08);
        if (!prepared) {
            return std::unexpected(prepared.error());
        }
        const std::shared_ptr<DipoleFitSettings> settings = prepared->settings;
        auto outcome = std::make_shared<FitOutcome>();
        AnalyzeDipoles& dipoles = outcome->dipoles;
        dipoles.method = "ecd";
        dipoles.condition = prepared->condition;
        dipoles.nave = prepared->nave;
        dipoles.parameters = prepared->parameters;
        const std::optional<Transform> headToMri = prepared->head_to_mri;
        const std::filesystem::path bemFile = prepared->bem;
        const bool keep = params["keep"].to_bool(false);
        const JSONObject channels = prepared->channels;
        viz::JobPlan plan;
        plan.label = std::format("Fitting dipoles to '{}' from {:.1f} to {:.1f} ms", prepared->condition, prepared->first_ms, prepared->last_ms);
        plan.work = [settings, outcome, headToMri, bemFile](const viz::JobContext& job) -> Outcome {
            // The session's transform, whatever it comes from (the Alignment step, a -trans.fif or an operator), for the fit to read
            const std::optional<TransformFile> trans = TransformFile::write(headToMri, outcome.get(), *settings);
            if (headToMri && !trans) {
                return std::unexpected(CommandError{"io_error", "the head to MRI transform cannot be written for the fit", "see the log"});
            }
            if (!settings->checkIntegrity()) {
                return std::unexpected(CommandError{"invalid_params", "the fit's settings are incomplete", "see the log"});
            }
            DipoleFit fitter(settings.get());
            Dipole fitted = fitter.calculateFit([&job](float fraction, const std::string& message) {
                job.progress(0.02 + 0.93 * static_cast<double>(fraction), message);
                return !job.cancelled();
            });
            if (job.cancelled()) {
                return std::unexpected(CommandError{"cancelled", "cancelled", {}});
            }
            if (fitted.size() == 0) {
                return std::unexpected(CommandError{"failed", "no dipole could be fitted",
                                                    "the responses, the noise covariance and the BEM must belong together (EEG needs a three-layer BEM); see the log"});
            }
            job.progress(0.97, "Placing the dipoles");
            if (headToMri && !bemFile.empty()) {
                outcome->inner_skull_mm.clear();
                for (const double distance : inner_skull_distances(bemFile, *headToMri, fitted)) {
                    outcome->inner_skull_mm.push_back(distance * 1000.0);
                }
                for (std::size_t i = 0; i < outcome->inner_skull_mm.size(); ++i) {
                    if (outcome->inner_skull_mm[i] < 0.0) {
                        Log::warning("{} the dipole at {:.1f} ms lies {:.1f} mm outside the inner skull", placement_issue_tag(PlacementIssue::SourceOffMesh),
                                     fitted[static_cast<int>(i)].time * 1000.0f, -outcome->inner_skull_mm[i]);
                    }
                }
            }
            outcome->dipoles.set = std::move(fitted);
            return JSONValue(JSONObject{{"count", outcome->dipoles.set.size()}});
        };
        plan.finish = [this, outcome, keep, channels](const JSONValue&) -> Outcome {
            std::optional<AnalyzeDipoles> before;
            if (const AnalyzeDipoles* shown = m_session.dipoles()) {
                before = *shown;
            }
            const AnalyzeViewState viewBefore = m_session.view();
            AnalyzeDipoles after = outcome->dipoles;
            after.kept = before ? before->kept : std::vector<AnalyzeKeptDipole>{};
            const int best = after.best();
            if (keep && best >= 0) {
                after.kept.push_back(AnalyzeKeptDipole{.dipole = after.set[best], .name = kept_name(after.condition, channels, after.set[best]), .condition = after.condition, .channels = channels});
            }
            m_session.set_dipoles(std::move(after));
            show_dipole(best, true);
            m_session.set_step("dipoles");
            push_dipoles_undo("analyze.dipoles.fit", keep ? "Fit dipoles and keep the best" : "Fit dipoles", std::move(before), viewBefore);
            return JSONValue(dipoles_json(m_session, outcome->inner_skull_mm));
        };
        return plan;
    });

    //=========================================================================================================
    // RAP-MUSIC and TRAP-MUSIC
    //=========================================================================================================

    CommandEntry music;
    music.id = "analyze.dipoles.music";
    music.label = "Find dipoles with MUSIC";
    music.group = "Dipoles";
    music.menu_path = "Dipoles/Find Dipoles with MUSIC\xE2\x80\xA6";
    music.description = "Finds a number of dipoles of fixed place and orientation that explain the evoked responses over a time window together, as "
                        "mne.beamformer.rap_music(evoked, forward, noise_cov, n_dipoles) and mne.beamformer.trap_music do: the responses and the gain "
                        "matrix of the forward solution whitened with the noise covariance, the signal subspace spanned by the n_dipoles strongest "
                        "eigenvectors of the data, every source scanned for its subspace correlation with it, the topography found projected out before "
                        "the next scan (TRAP-MUSIC truncates the subspace after each); the amplitudes fitted by least squares. Each dipole lies at a "
                        "source of the forward solution (head coordinates, placed in the MRI by the session's head to MRI transform) and is shown at "
                        "its largest amplitude, with its subspace correlation, its amplitude and share of the goodness of fit over the window, and the "
                        "variance the dipoles explain together.";
    music.params = analyze_object_schema(JSONObject{
        {"method", analyze_enum_schema({"rap_music", "trap_music"}, "rap_music: RAP-MUSIC (mne.beamformer.rap_music); trap_music: TRAP-MUSIC, more robust to correlated sources.", "rap_music")},
        {"n_dipoles", JSONObject{{"type", "integer"}, {"title", "Dipoles"}, {"minimum", 1}, {"maximum", 10}, {"default", 2}, {"description", "How many dipoles to find."}}},
        {"evoked", analyze_file_property("Evoked responses", "An opened file's id or an -ave.fif; empty for the one opened last.")},
        {"condition", JSONObject{{"type", "integer"}, {"title", "Condition"}, {"minimum", 0}, {"default", 0}, {"description", "The index of the condition, e.g. 0 for 'Left Auditory' of the sample data."}}},
        {"tmin", analyze_number_property("Start", "Start of the window, s (MNE-Python's example: 0.05).", 0.05, -10.0, 60.0, "s")},
        {"tmax", analyze_number_property("End", "End of the window, s (MNE-Python's example: 0.15).", 0.15, -10.0, 60.0, "s")},
        {"baseline", analyze_bool_property("Baseline", "Subtract the mean before the stimulus, as baseline=(None, 0).", true)},
        {"forward", analyze_file_property("Forward solution", "An opened file's id or a -fwd.fif with free orientations; empty for the one opened last or <stem>-meg-eeg-oct-6-fwd.fif "
                                                              "(or -meg-oct-6-fwd.fif) next to the responses.")},
        {"covariance", analyze_file_property("Noise covariance", "An opened file's id or a -cov.fif; empty for the one opened last or <stem>-cov.fif next to the responses.")},
        {"meg", analyze_bool_property("MEG", "Scan with the MEG channels.", true)},
        {"eeg", analyze_bool_property("EEG", "Scan with the EEG channels.", false)}});
    music.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"method\", \"condition\", \"nave\", \"count\", \"selected\", \"best\", \"parameters\", "
                                         "\"explained_percent\", \"dipoles\": [{\"index\", \"time_ms\", \"head_mm\", \"orientation\", \"amplitude_nam\", \"gof\", \"frame\", "
                                         "\"position_mm\", \"orientation_mri\", \"hemisphere\", \"vertex\", \"label\", \"white_distance_mm\", \"source\", \"correlation\", "
                                         "\"course\": {\"times_ms\", \"amplitude_nam\", \"gof\"}}]}");
    music.effects = EffectConfigure;
    music.examples = {JSONObject{{"method", "rap_music"}, {"n_dipoles", 2}, {"condition", 0}, {"tmin", 0.05}, {"tmax", 0.15}},
                      JSONObject{{"method", "trap_music"}, {"n_dipoles", 3}, {"condition", 1}}};
    add_job(std::move(music), [this](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        std::expected<DipoleResponses, CommandError> chosen = responses_of(m_session, params);
        if (!chosen) {
            return std::unexpected(chosen.error());
        }
        const Evoked& responses = chosen->responses();
        const double tmin = params["tmin"].to_double(0.05);
        const double tmax = params["tmax"].to_double(0.15);
        if (tmax < tmin || !window_of(responses.times, responses.info.sfreq, tmin, tmax)) {
            return std::unexpected(CommandError{"invalid_params", std::format("no samples of '{}' lie from {:g} to {:g} s", responses.comment, tmin, tmax),
                                                std::format("tmin <= tmax, in seconds within {:.4f} to {:.4f}, e.g. 0.05 and 0.15 for the auditory N100",
                                                            responses.times.size() > 0 ? responses.times(0) : 0.0f,
                                                            responses.times.size() > 0 ? responses.times(responses.times.size() - 1) : 0.0f)});
        }
        const bool meg = params["meg"].to_bool(true);
        const bool eeg = params["eeg"].to_bool(false);
        if (!meg && !eeg) {
            return std::unexpected(CommandError{"invalid_params", "neither MEG nor EEG", "scan with at least one of them"});
        }
        const std::filesystem::path near = chosen->evoked.path.parent_path();
        const std::string stem = analyze_fiff_stem(chosen->evoked.path);
        const std::optional<DipoleInput> fwd = input_of(m_session, params, "forward", {AnalyzeFileKind::Forward},
                                                        {near / path_from_utf8(stem + "-meg-eeg-oct-6-fwd.fif"), near / path_from_utf8(stem + "-meg-oct-6-fwd.fif")});
        std::error_code error;
        if (!fwd || !std::filesystem::exists(fwd->path, error)) {
            return std::unexpected(CommandError{"not_found", "no forward solution", "compute one in the Forward step (analyze.forward.compute) or open a -fwd.fif"});
        }
        const std::optional<DipoleInput> cov = input_of(m_session, params, "covariance", {AnalyzeFileKind::Covariance}, {near / path_from_utf8(stem + "-cov.fif")});
        if (!cov || !std::filesystem::exists(cov->path, error)) {
            return std::unexpected(CommandError{"not_found", "no noise covariance", "compute one in the Covariance step (analyze.covariance.compute) or open a -cov.fif"});
        }
        // What is open already is not read again
        std::shared_ptr<const Forward> openForward;
        if (const AnalyzeSession::File* open = fwd->id.empty() ? nullptr : m_session.file(fwd->id); open != nullptr) {
            openForward = open->content->forward;
        }
        std::shared_ptr<const Covariance> openCov;
        if (const AnalyzeSession::File* open = cov->id.empty() ? nullptr : m_session.file(cov->id); open != nullptr) {
            openCov = open->content->covariance;
        }
        const std::string method(params["method"].to_string("rap_music"));
        const MusicScan scan = method == "trap_music" ? MusicScan::Trap : MusicScan::Rap;
        const int nDipoles = static_cast<int>(params["n_dipoles"].to_integer(2));
        const bool baseline = params["baseline"].to_bool(true) && responses.times.size() > 0 && responses.times(0) < 0.0f;

        auto outcome = std::make_shared<FitOutcome>();
        AnalyzeDipoles& dipoles = outcome->dipoles;
        dipoles.method = method;
        dipoles.condition = responses.comment;
        dipoles.nave = responses.nave;
        dipoles.parameters = JSONObject{{"evoked", utf8_from_path(chosen->evoked.path)},
                                        {"condition", chosen->condition},
                                        {"tmin", tmin},
                                        {"tmax", tmax},
                                        {"baseline", baseline},
                                        {"forward", utf8_from_path(fwd->path)},
                                        {"covariance", utf8_from_path(cov->path)},
                                        {"transform", m_session.head_to_mri_source()},
                                        {"n_dipoles", nDipoles},
                                        {"meg", meg},
                                        {"eeg", eeg}};
        viz::JobPlan plan;
        plan.label = std::format("{} of '{}' from {:.0f} to {:.0f} ms", scan == MusicScan::Trap ? "TRAP-MUSIC" : "RAP-MUSIC", responses.comment, tmin * 1000.0, tmax * 1000.0);
        plan.work = [outcome, set = chosen->set, condition = chosen->condition, fwdFile = fwd->path, covFile = cov->path, openForward, openCov, tmin, tmax, baseline, meg, eeg,
                     scan, nDipoles](const viz::JobContext& job) -> Outcome {
            job.progress(0.02, "Reading the forward solution and the noise covariance");
            Forward forward;
            if (openForward) {
                forward = *openForward;
            } else if (Expected<Forward> read = Forward::read(fwdFile); read) {
                forward = std::move(*read);
            } else {
                return std::unexpected(analyze_error_of(read.error(), "give a -fwd.fif"));
            }
            if (forward.coord_frame != FIFFV_COORD_HEAD) {
                return std::unexpected(CommandError{"invalid_params", std::format("{} the sources of {} are not in head coordinates", placement_issue_tag(PlacementIssue::FrameMismatch), utf8_from_path(fwdFile.filename())),
                                                    "give a forward solution in head coordinates, as mne.make_forward_solution writes it"});
            }
            if (forward.info.pick_types(meg, eeg, false).size() == 0) {
                return std::unexpected(CommandError{"invalid_params", std::format("{} has no {} channels", utf8_from_path(fwdFile.filename()), meg && eeg ? "MEG or EEG" : (meg ? "MEG" : "EEG")),
                                                    "give a forward solution of the channels scanned (meg, eeg)"});
            }
            forward = forward.pick_types(meg, eeg);
            Covariance noise;
            if (openCov) {
                noise = *openCov;
            } else if (Expected<Covariance> read = read_cov(covFile); read) {
                noise = std::move(*read);
            } else {
                return std::unexpected(analyze_error_of(read.error(), "give a -cov.fif"));
            }
            // As mne.read_evokeds(baseline=(None, 0)).crop(tmin, tmax)
            Evoked scanned = set->evoked[static_cast<std::size_t>(condition)];
            if (baseline) {
                std::pair<float, float> prestimulus{scanned.times(0), 0.0f};
                scanned.applyBaselineCorrection(prestimulus);
            }
            Expected<Evoked> window = scanned.crop(tmin, tmax);
            if (!window) {
                return std::unexpected(analyze_error_of(window.error()));
            }
            if (job.cancelled()) {
                return std::unexpected(CommandError{"cancelled", "cancelled", {}});
            }
            const Expected<MusicDipoles> found = fit_music_dipoles(forward, *window, noise, nDipoles, scan, [&job](double fraction) {
                job.progress(0.05 + 0.9 * fraction, "Scanning the sources");
                return !job.cancelled();
            });
            if (!found) {
                if (found.error().code == ErrorCode::Cancelled) {
                    return std::unexpected(CommandError{"cancelled", "cancelled", {}});
                }
                return std::unexpected(analyze_error_of(found.error(), "the responses, the forward solution and the noise covariance must share their channels"));
            }
            // Each dipole at its largest amplitude, its course kept
            for (const MusicDipole& dipole : found->dipoles) {
                Eigen::Index peak = 0;
                dipole.amplitude.cwiseAbs().maxCoeff(&peak);
                ECD ecd;
                ecd.valid = true;
                ecd.time = static_cast<float>(found->times(peak));
                ecd.rd = dipole.position.cast<float>();
                ecd.Q = (dipole.orientation * dipole.amplitude(peak)).cast<float>();
                ecd.good = static_cast<float>(dipole.gof(peak) / 100.0);
                outcome->dipoles.set.push_back(ecd);
                outcome->dipoles.courses.push_back(AnalyzeDipoleCourse{.source = dipole.source, .correlation = dipole.correlation, .times = found->times, .amplitude = dipole.amplitude, .gof = dipole.gof});
            }
            outcome->dipoles.explained = found->explained;
            outcome->dipoles.parameters.insert("channels", static_cast<std::int64_t>(found->channels.size()));
            if (!forward.mri_head_t.empty()) {
                outcome->forward_head_to_mri = forward.mri_head_t.from == FIFFV_COORD_HEAD ? forward.mri_head_t : forward.mri_head_t.inverted();
            }
            return JSONValue(JSONObject{{"count", outcome->dipoles.set.size()}});
        };
        plan.finish = [this, outcome](const JSONValue&) -> Outcome {
            // The sources lie in the MRI of the forward solution: another head to MRI transform misplaces them
            if (const std::optional<Transform> headToMri = m_session.head_to_mri(); headToMri && outcome->forward_head_to_mri && !outcome->dipoles.set.empty()) {
                const Eigen::Matrix4d session = headToMri->trans.cast<double>();
                const Eigen::Matrix4d forward = outcome->forward_head_to_mri->trans.cast<double>();
                for (const ECD& ecd : outcome->dipoles.set) {
                    const Eigen::Vector4d at = ecd.rd.cast<double>().homogeneous();
                    if (const double apart = ((session - forward) * at).head<3>().norm(); apart > 0.001) {
                        Log::warning("{} the head to MRI transform of the session places the dipole at {:.1f} ms {:.1f} mm from where the forward solution's does",
                                     placement_issue_tag(PlacementIssue::FrameMismatch), ecd.time * 1000.0f, apart * 1000.0);
                    }
                }
            }
            std::optional<AnalyzeDipoles> before;
            if (const AnalyzeDipoles* shown = m_session.dipoles()) {
                before = *shown;
            }
            const AnalyzeViewState viewBefore = m_session.view();
            AnalyzeDipoles after = outcome->dipoles;
            after.kept = before ? before->kept : std::vector<AnalyzeKeptDipole>{};
            const int best = after.best();
            const int count = after.set.size();
            m_session.set_dipoles(std::move(after));
            // Dipoles in both hemispheres are seen together from above, one hemisphere's from its side
            std::array<bool, 2> sides{false, false};
            for (int i = 0; i < count; ++i) {
                if (const std::optional<AnalyzeDipolePlace> place = m_session.dipole_place(i); place && place->vertex >= 0) {
                    sides.at(place->hemisphere == 0 ? 0 : 1) = true;
                }
            }
            show_dipole(best, !(sides[0] && sides[1]));
            if (sides[0] && sides[1]) {
                AnalyzeViewState view = m_session.view();
                view.hemisphere = "both";
                view.preset = "dorsal";
                m_session.set_view(std::move(view));
            }
            m_session.set_step("dipoles");
            push_dipoles_undo("analyze.dipoles.music", outcome->dipoles.method == "trap_music" ? "Find dipoles with TRAP-MUSIC" : "Find dipoles with RAP-MUSIC", std::move(before), viewBefore);
            return JSONValue(dipoles_json(m_session));
        };
        return plan;
    });

    //=========================================================================================================
    // List, inspect, select
    //=========================================================================================================

    CommandEntry list;
    list.id = "analyze.dipoles.list";
    list.label = "Dipoles";
    list.group = "Dipoles";
    list.description = "The dipoles of the Dipoles step: each one's time, position in head and MRI coordinates (MRI surface RAS through the session's head to MRI "
                       "transform), orientation, amplitude, goodness of fit, khi^2, degrees of freedom and confidence volume, with the nearest vertex of the "
                       "white matter surface and its aparc label; the selected and the best one.";
    list.kind = CommandKind::Status;
    list.params = analyze_object_schema();
    list.result = analyze_result_schema("{\"method\", \"condition\", \"nave\", \"file\", \"count\", \"selected\", \"best\", \"parameters\", \"dipoles\": [...]} (count 0 without dipoles)");
    list.effects = EffectObserve;
    list.handler = [this](const JSONObject&) -> Outcome {
        return JSONValue(dipoles_json(m_session));
    };
    add(std::move(list));

    CommandEntry inspect;
    inspect.id = "analyze.dipoles.inspect";
    inspect.label = "Inspect a dipole";
    inspect.group = "Dipoles";
    inspect.description = "One dipole in detail: its fit and where it lies in the head, in the MRI (surface RAS, scanner RAS and voxel of the T1) and next to "
                          "which white matter vertex and label.";
    inspect.kind = CommandKind::Status;
    inspect.params = analyze_object_schema(
        JSONObject{{"index", JSONObject{{"type", "integer"}, {"minimum", -1}, {"default", -1}, {"description", "The dipole (analyze.dipoles.list); -1 for the selected one, else the best."}}}});
    inspect.result = analyze_result_schema("{\"index\", \"time_ms\", ..., \"position_mm\", \"scanner_ras_mm\", \"voxel\", \"label\"}");
    inspect.effects = EffectObserve;
    inspect.examples = {JSONObject{}, JSONObject{{"index", 0}}};
    inspect.handler = [this](const JSONObject& params) -> Outcome {
        const AnalyzeDipoles* dipoles = m_session.dipoles();
        if (dipoles == nullptr || dipoles->set.empty()) {
            return std::unexpected(CommandError{"not_found", "no dipoles", "fit them (analyze.dipoles.fit) or load a .dip or .bdip file (analyze.dipoles.load)"});
        }
        int index = static_cast<int>(params["index"].to_integer(-1));
        if (index < 0) {
            index = dipoles->selected >= 0 ? dipoles->selected : dipoles->best();
        }
        if (index >= dipoles->set.size()) {
            return std::unexpected(CommandError{"invalid_params", std::format("there is no dipole {}", index), std::format("index is 0 to {} (analyze.dipoles.list)", dipoles->set.size() - 1)});
        }
        JSONObject json = analyze_dipole_json(dipoles->set[index], index);
        if (const std::optional<AnalyzeDipolePlace> place = m_session.dipole_place(index)) {
            for (const auto& [key, value] : place->to_json()) {
                if (key != "head_mm") {
                    json.insert(key, value);
                }
            }
            if (const std::shared_ptr<const MRIVolume> volume = m_session.mri(); volume && place->mri) {
                const Eigen::Vector4d voxel = volume->computeVox2RasTkr().cast<double>().inverse() * place->mri->homogeneous();
                const Eigen::Vector4d scanner = volume->computeVox2Ras().cast<double>() * voxel;
                json.insert("scanner_ras_mm", mm_of(scanner.head<3>()));
                json.insert("voxel", JSONArray{std::lround(voxel.x()), std::lround(voxel.y()), std::lround(voxel.z())});
            }
        }
        json.insert("selected", index == dipoles->selected);
        json.insert("best", index == dipoles->best());
        return JSONValue(json);
    };
    add(std::move(inspect));

    CommandEntry select;
    select.id = "analyze.dipoles.select";
    select.ui_hints = JSONObject{{"reveals", "brain"}};
    select.label = "Select a dipole";
    select.group = "Dipoles";
    select.description = "Selects a dipole: the brain marks it, the MRI crosshair goes to where it lies and the views to its time.";
    select.kind = CommandKind::Command;
    select.params = analyze_object_schema(
        JSONObject{{"index", JSONObject{{"type", "integer"}, {"minimum", -1}, {"description", "The dipole (analyze.dipoles.list); -1 for the one of the best goodness of fit."}}}}, {"index"});
    select.result = analyze_result_schema("{\"index\", \"time_ms\", ..., \"frame\", \"position_mm\", \"hemisphere\", \"label\"}: the dipole selected");
    select.effects = EffectConfigure;
    select.examples = {JSONObject{{"index", -1}}, JSONObject{{"index", 3}}};
    select.handler = [this](const JSONObject& params) -> Outcome {
        const AnalyzeDipoles* dipoles = m_session.dipoles();
        if (dipoles == nullptr || dipoles->set.empty()) {
            return std::unexpected(CommandError{"not_found", "no dipoles", "fit them (analyze.dipoles.fit) or load a .dip or .bdip file (analyze.dipoles.load)"});
        }
        int index = static_cast<int>(params["index"].to_integer(-1));
        index = index < 0 ? dipoles->best() : index;
        if (index >= dipoles->set.size()) {
            return std::unexpected(CommandError{"invalid_params", std::format("there is no dipole {}", index), std::format("index is 0 to {} (analyze.dipoles.list)", dipoles->set.size() - 1)});
        }
        const std::optional<AnalyzeDipoles> before = *dipoles;
        const AnalyzeViewState viewBefore = m_session.view();
        show_dipole(index);
        m_session.set_step("dipoles");
        push_dipoles_undo("analyze.dipoles.select", std::format("Select the dipole at {:.1f} ms", m_session.dipoles()->set[index].time * 1000.0f), before, viewBefore);
        JSONObject json = analyze_dipole_json(m_session.dipoles()->set[index], index);
        if (const std::optional<AnalyzeDipolePlace> place = m_session.dipole_place(index)) {
            for (const auto& [key, value] : place->to_json()) {
                if (key != "head_mm") {
                    json.insert(key, value);
                }
            }
        }
        return JSONValue(json);
    };
    add(std::move(select));

    //=========================================================================================================
    // Keep, compare and refit together
    //=========================================================================================================

    const auto kept_entry = [this](const AnalyzeKeptDipole& kept, int index) {
        JSONObject entry = analyze_dipole_json(kept.dipole, index);
        for (const auto& [key, value] : m_session.place_of(kept.dipole).to_json()) {
            if (key != "head_mm") {
                entry.insert(key, value);
            }
        }
        entry.insert("name", kept.name);
        entry.insert("condition", kept.condition);
        entry.insert("channels", kept.channels);
        return entry;
    };
    const auto kept_json = [this, kept_entry]() {
        const AnalyzeDipoles* dipoles = m_session.dipoles();
        const std::vector<AnalyzeKeptDipole> none;
        const std::vector<AnalyzeKeptDipole>& kept = dipoles != nullptr ? dipoles->kept : none;
        JSONArray entries;
        JSONArray distances;
        JSONArray angles;
        for (std::size_t i = 0; i < kept.size(); ++i) {
            entries.append(kept_entry(kept[i], static_cast<int>(i)));
            Eigen::RowVectorXd distanceRow(static_cast<Eigen::Index>(kept.size()));
            Eigen::RowVectorXd angleRow(static_cast<Eigen::Index>(kept.size()));
            for (std::size_t j = 0; j < kept.size(); ++j) {
                const auto at = static_cast<Eigen::Index>(j);
                distanceRow(at) = (kept[i].dipole.rd - kept[j].dipole.rd).cast<double>().norm() * 1000.0;
                const double cosine = kept[i].dipole.Q.cast<double>().normalized().dot(kept[j].dipole.Q.cast<double>().normalized());
                angleRow(at) = std::acos(std::clamp(cosine, -1.0, 1.0)) * 180.0 / std::numbers::pi;
            }
            distances.append(scaled(distanceRow, 1.0));
            angles.append(scaled(angleRow, 1.0));
        }
        return JSONObject{{"count", static_cast<std::int64_t>(kept.size())}, {"dipoles", entries}, {"distances_mm", distances}, {"angles_deg", angles}};
    };

    CommandEntry keepDipole;
    keepDipole.id = "analyze.dipoles.keep";
    keepDipole.label = "Keep a dipole";
    keepDipole.group = "Dipoles";
    keepDipole.description = "Keeps a dipole of the step - fitted at a chosen time or window, to chosen channels - among the kept dipoles, which stay when other "
                             "dipoles are fitted: compare them (analyze.dipoles.kept) or fit their amplitudes together (analyze.dipoles.refit).";
    keepDipole.kind = CommandKind::Command;
    keepDipole.params = analyze_object_schema(JSONObject{
        {"index", JSONObject{{"type", "integer"}, {"minimum", -1}, {"default", -1}, {"description", "The dipole (analyze.dipoles.list); -1 for the selected one, else the best."}}},
        {"name", JSONObject{{"type", "string"}, {"title", "Name"}, {"description", "Its name; empty for its condition, channels and time, e.g. 'Left Auditory, Right-temporal, 69.9 ms'."}}}});
    keepDipole.result = analyze_result_schema("{\"count\", \"dipoles\": [{\"index\", \"name\", \"condition\", \"channels\", \"time_ms\", ..., \"position_mm\", \"hemisphere\", \"label\"}], "
                                              "\"distances_mm\", \"angles_deg\"}: the kept dipoles");
    keepDipole.effects = EffectConfigure;
    keepDipole.examples = {JSONObject{{"index", -1}}, JSONObject{{"index", 2}, {"name", "right auditory"}}};
    keepDipole.handler = [this, kept_json](const JSONObject& params) -> Outcome {
        const AnalyzeDipoles* dipoles = m_session.dipoles();
        if (dipoles == nullptr || dipoles->set.empty()) {
            return std::unexpected(CommandError{"not_found", "no dipoles", "fit them (analyze.dipoles.fit) or load a .dip or .bdip file (analyze.dipoles.load)"});
        }
        int index = static_cast<int>(params["index"].to_integer(-1));
        if (index < 0) {
            index = dipoles->selected >= 0 ? dipoles->selected : dipoles->best();
        }
        if (index >= dipoles->set.size()) {
            return std::unexpected(CommandError{"invalid_params", std::format("there is no dipole {}", index), std::format("index is 0 to {} (analyze.dipoles.list)", dipoles->set.size() - 1)});
        }
        const std::optional<AnalyzeDipoles> before = *dipoles;
        const AnalyzeViewState viewBefore = m_session.view();
        AnalyzeDipoles after = *dipoles;
        const JSONObject channels = after.method == "file" ? JSONObject() : after.parameters["channel_selection"].to_object(JSONObject());
        const std::string given = params["name"].to_std_string();
        after.kept.push_back(AnalyzeKeptDipole{.dipole = after.set[index], .name = given.empty() ? kept_name(after.condition, channels, after.set[index]) : given, .condition = after.condition, .channels = channels});
        const std::string name = after.kept.back().name;
        m_session.set_dipoles(std::move(after));
        push_dipoles_undo("analyze.dipoles.keep", std::format("Keep {}", name), before, viewBefore);
        return JSONValue(kept_json());
    };
    add(std::move(keepDipole));

    CommandEntry listKept;
    listKept.id = "analyze.dipoles.kept";
    listKept.label = "Kept dipoles";
    listKept.group = "Dipoles";
    listKept.description = "The kept dipoles compared: each one's name, condition and channels, time, position in head and MRI coordinates, orientation, "
                           "amplitude and goodness of fit, the white matter vertex nearest to it and its aparc label; the distances between them (mm) and the "
                           "angles between their orientations (degrees).";
    listKept.kind = CommandKind::Status;
    listKept.params = analyze_object_schema();
    listKept.result = analyze_result_schema("{\"count\", \"dipoles\": [...], \"distances_mm\": [[...]], \"angles_deg\": [[...]]}");
    listKept.effects = EffectObserve;
    listKept.handler = [kept_json](const JSONObject&) -> Outcome {
        return JSONValue(kept_json());
    };
    add(std::move(listKept));

    CommandEntry forget;
    forget.id = "analyze.dipoles.forget";
    forget.label = "Forget kept dipoles";
    forget.group = "Dipoles";
    forget.description = "Removes a kept dipole, or all of them.";
    forget.kind = CommandKind::Command;
    forget.params = analyze_object_schema(
        JSONObject{{"index", JSONObject{{"type", "integer"}, {"minimum", -1}, {"default", -1}, {"description", "The kept dipole (analyze.dipoles.kept); -1 for all."}}}});
    forget.result = analyze_result_schema("{\"count\", \"dipoles\": [...], \"distances_mm\", \"angles_deg\"}: the dipoles still kept");
    forget.effects = EffectConfigure;
    forget.examples = {JSONObject{{"index", 0}}, JSONObject{{"index", -1}}};
    forget.handler = [this, kept_json](const JSONObject& params) -> Outcome {
        const AnalyzeDipoles* dipoles = m_session.dipoles();
        if (dipoles == nullptr || dipoles->kept.empty()) {
            return std::unexpected(CommandError{"not_found", "no dipoles are kept", "keep one (analyze.dipoles.keep, or analyze.dipoles.fit with keep)"});
        }
        const std::int64_t index = params["index"].to_integer(-1);
        if (index >= std::ssize(dipoles->kept)) {
            return std::unexpected(CommandError{"invalid_params", std::format("there is no kept dipole {}", index), std::format("index is -1 for all or 0 to {} (analyze.dipoles.kept)", dipoles->kept.size() - 1)});
        }
        const std::optional<AnalyzeDipoles> before = *dipoles;
        const AnalyzeViewState viewBefore = m_session.view();
        AnalyzeDipoles after = *dipoles;
        if (index < 0) {
            after.kept.clear();
        } else {
            after.kept.erase(after.kept.begin() + index);
        }
        m_session.set_dipoles(std::move(after));
        push_dipoles_undo("analyze.dipoles.forget", index < 0 ? std::string("Forget the kept dipoles") : std::format("Forget kept dipole {}", index), before, viewBefore);
        return JSONValue(kept_json());
    };
    add(std::move(forget));

    CommandEntry refit;
    refit.id = "analyze.dipoles.refit";
    refit.label = "Refit the kept dipoles";
    refit.group = "Dipoles";
    refit.menu_path = "Dipoles/Refit Kept Dipoles\xE2\x80\xA6";
    refit.description = "Fits the amplitudes of the kept dipoles together, their places and orientations fixed, at every sample of a window of the evoked "
                        "responses: a multi-dipole model as xfit's. The data and each dipole's field are whitened and projected as for analyze.dipoles.fit "
                        "(the channels chosen the same way), and the amplitudes are the least-squares fit of the fields to the data; with one dipole they are "
                        "those of mne.fit_dipole(evoked, cov, bem, trans, pos=pos, ori=ori). Shows each dipole at its largest amplitude, its amplitude and "
                        "share of the goodness of fit over the window (MNE-Python's _split_gof), the goodness of fit of the model at every time and the "
                        "variance it explains.";
    JSONObject refitProperties{
        {"evoked", analyze_file_property("Evoked responses", "An opened file's id or an -ave.fif; empty for the one opened last.")},
        {"condition", JSONObject{{"type", "integer"}, {"title", "Condition"}, {"minimum", 0}, {"default", 0}, {"description", "The index of the condition, e.g. 0 for 'Left Auditory' of the sample data."}}},
        {"tmin", analyze_number_property("Start", "Start of the window, s.", 0.05, -10.0, 60.0, "s")},
        {"tmax", analyze_number_property("End", "End of the window, s.", 0.15, -10.0, 60.0, "s")},
        {"baseline", analyze_bool_property("Baseline", "Subtract the mean before the stimulus, as baseline=(None, 0).", true)},
        {"covariance", analyze_file_property("Noise covariance", "An opened file's id or a -cov.fif; empty for the one opened last or <stem>-cov.fif next to the responses.")},
        {"model", analyze_enum_schema({"bem", "sphere"}, "The head model: the BEM solution, or a sphere around origin.", "bem")},
        {"bem_solution", analyze_file_property("BEM solution", "An opened file's id or a -bem-sol.fif; empty for the one opened last or the subject's 5120 solution.")},
        {"origin", JSONObject{{"type", "array"}, {"title", "Sphere origin"}, {"items", JSONObject{{"type", "number"}}}, {"minItems", 3}, {"maxItems", 3}, {"default", JSONArray{0.0, 0.0, 40.0}}, {"x-unit", "mm"}, {"description", "The origin of the sphere model in head coordinates, mm."}}}};
    for (const auto& [key, value] : channelProperties) {
        refitProperties.insert(key, value);
    }
    refit.params = analyze_object_schema(refitProperties);
    refit.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"method\": \"refit\", \"condition\", \"count\", \"best\", \"parameters\", \"explained_percent\", "
                                         "\"model\": {\"times_ms\", \"gof\"}, \"dipoles\": [{\"index\", \"name\", \"time_ms\", \"amplitude_nam\", \"gof\", \"position_mm\", "
                                         "\"hemisphere\", \"label\", \"course\": {\"times_ms\", \"amplitude_nam\", \"gof\"}}]}");
    refit.effects = EffectConfigure;
    refit.examples = {JSONObject{{"condition", 0}, {"tmin", 0.05}, {"tmax", 0.15}}, JSONObject{{"condition", 0}, {"meg_type", "grad"}}};
    add_job(std::move(refit), [this, prepare](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const AnalyzeDipoles* shown = m_session.dipoles();
        if (shown == nullptr || shown->kept.empty()) {
            return std::unexpected(CommandError{"not_found", "no dipoles are kept", "fit dipoles and keep them (analyze.dipoles.fit with keep, analyze.dipoles.keep)"});
        }
        std::expected<PreparedFit, CommandError> prepared = prepare(params, 0.05, 0.15);
        if (!prepared) {
            return std::unexpected(prepared.error());
        }
        const std::shared_ptr<DipoleFitSettings> settings = prepared->settings;
        auto kept = std::make_shared<const std::vector<AnalyzeKeptDipole>>(shown->kept);
        auto outcome = std::make_shared<FitOutcome>();
        AnalyzeDipoles& dipoles = outcome->dipoles;
        dipoles.method = "refit";
        dipoles.condition = prepared->condition;
        dipoles.nave = prepared->nave;
        dipoles.parameters = prepared->parameters;
        JSONArray names;
        for (const AnalyzeKeptDipole& dipole : *kept) {
            names.append(dipole.name);
        }
        dipoles.parameters.insert("names", names);
        const std::optional<Transform> headToMri = prepared->head_to_mri;
        viz::JobPlan plan;
        plan.label = std::format("Refitting {} dipole{} to '{}' from {:.1f} to {:.1f} ms", kept->size(), kept->size() == 1 ? "" : "s", prepared->condition, prepared->first_ms, prepared->last_ms);
        plan.work = [settings, outcome, kept, headToMri](const viz::JobContext& job) -> Outcome {
            const std::optional<TransformFile> trans = TransformFile::write(headToMri, outcome.get(), *settings);
            if (headToMri && !trans) {
                return std::unexpected(CommandError{"io_error", "the head to MRI transform cannot be written for the fit", "see the log"});
            }
            Dipole fixed;
            for (const AnalyzeKeptDipole& dipole : *kept) {
                fixed.push_back(dipole.dipole);
            }
            const DipoleFit fitter(settings.get());
            const Expected<DipoleCourses> courses = fitter.calculateFixedFit(fixed, [&job](float fraction, const std::string& message) {
                job.progress(0.02 + 0.95 * static_cast<double>(fraction), message);
                return !job.cancelled();
            });
            if (!courses) {
                if (courses.error().code == ErrorCode::Cancelled) {
                    return std::unexpected(CommandError{"cancelled", "cancelled", {}});
                }
                return std::unexpected(analyze_error_of(courses.error(), "the responses, the noise covariance and the BEM must belong together; see the log"));
            }
            // Each dipole at its largest amplitude, its course kept
            for (Eigen::Index d = 0; d < courses->amplitude.rows(); ++d) {
                Eigen::Index peak = 0;
                for (Eigen::Index t = 1; t < courses->amplitude.cols(); ++t) {
                    if (std::abs(courses->amplitude(d, t)) > std::abs(courses->amplitude(d, peak))) {
                        peak = t;
                    }
                }
                ECD ecd = fixed[static_cast<int>(d)];
                ecd.valid = true;
                ecd.time = static_cast<float>(courses->times(peak));
                ecd.Q = (ecd.Q.cast<double>().normalized() * courses->amplitude(d, peak)).cast<float>();
                ecd.good = static_cast<float>(courses->gof(d, peak) / 100.0);
                ecd.khi2 = 0.0f;
                ecd.nfree = 0;
                ecd.conf_vol = 0.0f;
                outcome->dipoles.set.push_back(ecd);
                outcome->dipoles.courses.push_back(AnalyzeDipoleCourse{.source = -1, .correlation = 0.0, .times = courses->times, .amplitude = courses->amplitude.row(d), .gof = courses->gof.row(d)});
            }
            outcome->dipoles.model_gof = courses->total_gof;
            outcome->dipoles.explained = courses->explained;
            outcome->dipoles.parameters.insert("channels", static_cast<std::int64_t>(courses->channels.size()));
            return JSONValue(JSONObject{{"count", outcome->dipoles.set.size()}});
        };
        plan.finish = [this, outcome](const JSONValue&) -> Outcome {
            std::optional<AnalyzeDipoles> before;
            if (const AnalyzeDipoles* now = m_session.dipoles()) {
                before = *now;
            }
            const AnalyzeViewState viewBefore = m_session.view();
            AnalyzeDipoles after = outcome->dipoles;
            after.kept = before ? before->kept : std::vector<AnalyzeKeptDipole>{};
            const int best = after.best();
            const int count = after.set.size();
            m_session.set_dipoles(std::move(after));
            // Dipoles in both hemispheres are seen together from above, one hemisphere's from its side
            std::array<bool, 2> sides{false, false};
            for (int i = 0; i < count; ++i) {
                if (const std::optional<AnalyzeDipolePlace> place = m_session.dipole_place(i); place && place->vertex >= 0) {
                    sides.at(place->hemisphere == 0 ? 0 : 1) = true;
                }
            }
            show_dipole(best, !(sides[0] && sides[1]));
            if (sides[0] && sides[1]) {
                AnalyzeViewState view = m_session.view();
                view.hemisphere = "both";
                view.preset = "dorsal";
                m_session.set_view(std::move(view));
            }
            m_session.set_step("dipoles");
            push_dipoles_undo("analyze.dipoles.refit", std::format("Refit {} kept dipole{}", count, count == 1 ? "" : "s"), std::move(before), viewBefore);
            return JSONValue(dipoles_json(m_session));
        };
        return plan;
    });

    //=========================================================================================================
    // Files
    //=========================================================================================================

    CommandEntry save;
    save.id = "analyze.dipoles.save";
    save.label = "Save the dipoles";
    save.group = "Dipoles";
    save.menu_path = "Dipoles/Save Dipoles\xE2\x80\xA6";
    save.description = "Writes the dipoles as MNE-C and mne.Dipole.save write them: .dip (mrilab's text: times, position in head coordinates, moment and "
                       "goodness of fit) or .bdip (xfit's binary records, with khi^2 and the confidence volume).";
    save.kind = CommandKind::Dialog;
    save.params = analyze_object_schema(JSONObject{{"file", analyze_file_property("File", "A .dip or .bdip file; empty for <stem>-<condition>-ecd.dip next to the evoked responses.")},
                                                   {"overwrite", analyze_overwrite_property()}});
    save.result = analyze_result_schema("{\"file\", \"format\", \"count\"}");
    save.ui_hints = JSONObject{{"file_filters", JSONArray{JSONObject{{"name", "Dipoles"}, {"pattern", "dip;bdip"}}}}};
    save.effects = EffectWriteFile;
    save.examples = {JSONObject{{"file", "sample_audvis-left_auditory-ecd.bdip"}, {"overwrite", true}}};
    save.handler = [this](const JSONObject& params) -> Outcome {
        const AnalyzeDipoles* dipoles = m_session.dipoles();
        if (dipoles == nullptr || dipoles->set.empty()) {
            return std::unexpected(CommandError{"not_found", "no dipoles", "fit them (analyze.dipoles.fit) or load a .dip or .bdip file (analyze.dipoles.load)"});
        }
        const std::filesystem::path evoked = path_from_utf8(dipoles->parameters["evoked"].to_std_string());
        auto file = analyze_output_file(params, analyze_dipole_file(evoked.empty() ? std::filesystem::current_path() / "dipoles" : evoked, dipoles->condition, dipoles->method, false));
        if (!file) {
            return std::unexpected(file.error());
        }
        const std::string extension = to_lower(utf8_from_path(file->extension()));
        if (extension != ".dip" && extension != ".bdip") {
            return std::unexpected(CommandError{"invalid_params", std::format("{} is neither .dip nor .bdip", utf8_from_path(file->filename())), "name the file .dip or .bdip"});
        }
        const bool binary = extension == ".bdip";
        if (!(binary ? dipoles->set.save_dipoles_bdip(*file) : dipoles->set.save_dipoles_dip(*file))) {
            return std::unexpected(CommandError{"io_error", std::format("{} could not be written", utf8_from_path(*file)), "choose a folder you may write to"});
        }
        AnalyzeDipoles saved = *dipoles;
        saved.file = *file;
        m_session.set_dipoles(std::move(saved));
        return JSONValue(JSONObject{{"file", utf8_from_path(*file)}, {"format", binary ? "bdip" : "dip"}, {"count", dipoles->set.size()}});
    };
    add(std::move(save));

    CommandEntry load;
    load.id = "analyze.dipoles.load";
    load.label = "Load dipoles";
    load.group = "Dipoles";
    load.menu_path = "Dipoles/Load Dipoles\xE2\x80\xA6";
    load.description = "Reads dipoles of MNE-C, xfit or MNE-Python (.dip or .bdip, positions in head coordinates) into the Dipoles step and selects the best; "
                       "shown in the MRI through the session's head to MRI transform.";
    load.kind = CommandKind::Dialog;
    load.params = analyze_object_schema(JSONObject{{"file", JSONObject{{"type", "string"}, {"title", "File"}, {"description", "A .dip or .bdip file."}}}}, {"file"});
    load.result = analyze_result_schema("{\"method\": \"file\", \"file\", \"count\", \"selected\", \"best\", \"dipoles\": [...]}");
    load.ui_hints = JSONObject{{"file_filters", JSONArray{JSONObject{{"name", "Dipoles"}, {"pattern", "dip;bdip"}}}}};
    load.effects = EffectConfigure;
    load.examples = {JSONObject{{"file", "MEG/sample/sample_audvis_set1.dip"}}};
    load.handler = [this](const JSONObject& params) -> Outcome {
        const std::filesystem::path file = path_from_utf8(params["file"].to_std_string());
        const std::string extension = to_lower(utf8_from_path(file.extension()));
        std::error_code error;
        if (!std::filesystem::exists(file, error)) {
            return std::unexpected(CommandError{"not_found", std::format("{} does not exist", utf8_from_path(file)), "give a .dip or .bdip file"});
        }
        if (extension != ".dip" && extension != ".bdip") {
            return std::unexpected(CommandError{"invalid_params", std::format("{} is neither .dip nor .bdip", utf8_from_path(file.filename())), "give a .dip or .bdip file"});
        }
        AnalyzeDipoles read;
        read.set = extension == ".bdip" ? Dipole::read_dipoles_bdip(file) : Dipole::read_dipoles_dip(file);
        if (read.set.empty()) {
            return std::unexpected(CommandError{"invalid_params", std::format("{} holds no dipoles", utf8_from_path(file.filename())), "give a .dip or .bdip file of MNE-C, xfit or MNE-Python"});
        }
        read.method = "file";
        read.file = file;
        std::optional<AnalyzeDipoles> before;
        if (const AnalyzeDipoles* shown = m_session.dipoles()) {
            before = *shown;
        }
        const AnalyzeViewState viewBefore = m_session.view();
        read.kept = before ? before->kept : std::vector<AnalyzeKeptDipole>{};
        const int best = read.best();
        m_session.set_dipoles(std::move(read));
        show_dipole(best, true);
        m_session.set_step("dipoles");
        push_dipoles_undo("analyze.dipoles.load", std::format("Load {}", utf8_from_path(file.filename())), std::move(before), viewBefore);
        return JSONValue(dipoles_json(m_session));
    };
    add(std::move(load));
}
