//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_inverse.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Forward, Covariance and Inverse steps of MNE Analyze: the analyze.forward.*, analyze.covariance.*,
 *           analyze.evoked.* and analyze.inverse.* commands on ForwardSolver, the raw processing of mne_dsp, the
 *           covariance estimators of mne_stats and InverseOperator.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_inverse.h"
#include "analyze_commands.h"
#include "analyze_schema.h"
#include "analyze_session.h"

#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
#include <mne/engine/engine.h>
#include <mne/fwd/fwd.h>
#include <mne/inv/inv.h>
#include <mne/io/io.h>
#include <mne/ml/model_store.h>
#include <mne/mna/mna.h>
#include <mne/stats/stats.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <system_error>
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

/** A file a step reads: its path and, if it is open, its id. */
struct InputFile
{
    std::filesystem::path path;
    std::string id;
};

/** @return The path without the given ending, if it has it. */
std::string without_suffix(std::string name, std::string_view suffix)
{
    if (name.size() > suffix.size() && name.ends_with(suffix)) {
        name.resize(name.size() - suffix.size());
    }
    return name;
}

/** @return {"id", "file"} of an input, null for none. */
JSONValue input_json(const std::optional<InputFile>& input)
{
    if (!input) {
        return JSONValue(nullptr);
    }
    return JSONValue(JSONObject{{"id", input->id}, {"file", utf8_from_path(input->path)}});
}

/** @return Limits by channel type ("grad", "mag", "eeg", "eog") from an object parameter, or @p fallback. */
std::map<std::string, double> limits_of(const JSONValue& value, std::map<std::string, double> fallback)
{
    if (!value.is_object()) {
        return fallback;
    }
    std::map<std::string, double> limits;
    for (const auto& [type, limit] : value.to_object()) {
        if (limit.is_number() && limit.to_double() > 0.0) {
            limits[type] = limit.to_double();
        }
    }
    return limits;
}

/** @return The schema of limits by channel type. */
JSONObject limits_property(const std::string& title, const std::string& description)
{
    JSONObject number{{"type", "number"}, {"exclusiveMinimum", 0.0}};
    return JSONObject{{"type", "object"},
                      {"title", title},
                      {"description", description},
                      {"properties", JSONObject{{"grad", number}, {"mag", number}, {"eeg", number}, {"eog", number}}},
                      {"additionalProperties", false}};
}

/** @return The number of channels of a type in the rows of a forward solution. */
int count_channels(const Forward& fwd, bool meg)
{
    int n = 0;
    for (const ChannelInfo& ch : fwd.info.chs) {
        n += (ch.kind == FIFFV_MEG_CH) == meg && (ch.kind == FIFFV_MEG_CH || ch.kind == FIFFV_EEG_CH) ? 1 : 0;
    }
    return n;
}

/** @return The Frobenius norm of the MEG and of the EEG rows of the gain matrix of a forward solution. */
JSONObject gain_norm_json(const Forward& fwd)
{
    std::map<std::string, std::int32_t> kinds;
    for (const ChannelInfo& ch : fwd.info.chs) {
        kinds[ch.ch_name] = ch.kind;
    }
    double meg = 0.0;
    double eeg = 0.0;
    for (Eigen::Index r = 0; r < fwd.sol.data.rows() && static_cast<std::size_t>(r) < fwd.sol.row_names.size(); ++r) {
        const auto kind = kinds.find(fwd.sol.row_names[static_cast<std::size_t>(r)]);
        const double squared = fwd.sol.data.row(r).squaredNorm();
        if (kind != kinds.end() && kind->second == FIFFV_MEG_CH) {
            meg += squared;
        } else if (kind != kinds.end() && kind->second == FIFFV_EEG_CH) {
            eeg += squared;
        }
    }
    return JSONObject{{"meg", std::sqrt(meg)}, {"eeg", std::sqrt(eeg)}};
}

/** @return The mean of the diagonal of a covariance per channel type of @p info (grad, mag, eeg): the noise variances. */
JSONObject diagonal_mean_json(const Covariance& cov, const Info& info)
{
    std::map<std::string, std::int32_t> index;
    for (std::size_t i = 0; i < info.chs.size(); ++i) {
        index[info.chs[i].ch_name] = static_cast<std::int32_t>(i);
    }
    std::map<std::string, std::pair<double, int>> sums;
    for (std::size_t i = 0; i < cov.names.size() && static_cast<Eigen::Index>(i) < cov.data.rows(); ++i) {
        // A channel the recording does not name counts as none of the types
        const auto found = index.find(cov.names[i]);
        const std::string type = found == index.end() ? std::string() : info.channel_type(found->second);
        const auto at = static_cast<Eigen::Index>(i);
        sums[type].first += cov.diag ? cov.data(at, 0) : cov.data(at, at);
        sums[type].second += 1;
    }
    JSONObject json;
    for (const char* type : {"grad", "mag", "eeg"}) {
        const auto found = sums.find(type);
        if (found != sums.end() && found->second.second > 0) {
            json.insert(type, found->second.first / found->second.second);
        }
    }
    return json;
}

JSONObject covariance_json(const Covariance& cov)
{
    int meg = 0;
    int eeg = 0;
    for (const std::string& name : cov.names) {
        meg += name.starts_with("MEG") ? 1 : 0;
        eeg += name.starts_with("EEG") ? 1 : 0;
    }
    JSONArray projs;
    for (const Projection& proj : cov.projs) {
        projs.append(JSONObject{{"desc", proj.desc}, {"active", proj.active}});
    }
    return JSONObject{{"channels", static_cast<std::int64_t>(cov.names.size())},
                      {"meg", meg},
                      {"eeg", eeg},
                      {"nfree", cov.nfree},
                      {"bads", JSONArray::from_string_list(cov.bads)},
                      {"projs", projs}};
}

/** The names of the methods of mne.compute_covariance and "auto". */
const std::vector<std::string>& covariance_method_names()
{
    static const std::vector<std::string> names{"empirical", "diagonal_fixed", "shrinkage", "shrunk", "ledoit_wolf", "oas", "pca", "factor_analysis", "auto"};
    return names;
}

/** @return The estimators of the parameters method, rank, mag, grad and eeg of analyze.covariance.compute. */
std::expected<CovarianceEstimation, CommandError> estimation_of(const JSONObject& params)
{
    CovarianceEstimation estimation;
    const std::string rank = params["rank"].to_std_string().empty() ? std::string("data") : params["rank"].to_std_string();
    if (rank == "info") {
        estimation.rank.kind = CovarianceRank::Kind::Info;
    } else if (rank == "full") {
        estimation.rank.kind = CovarianceRank::Kind::Full;
    } else if (rank != "data") {
        return std::unexpected(CommandError{"invalid_params", std::format("unknown rank '{}'", rank), "data, info or full"});
    }
    std::vector<std::string> names;
    if (params["method"].is_array()) {
        const JSONArray given = params["method"].to_array(JSONArray());
        for (std::size_t i = 0; i < given.size(); ++i) {
            names.push_back(given.at(i).to_std_string());
        }
    } else if (!params["method"].to_std_string().empty()) {
        names.push_back(params["method"].to_std_string());
    }
    if (names.empty()) {
        names.emplace_back("empirical");
    }
    estimation.methods.clear();
    for (const std::string& name : names) {
        if (name == "auto" && names.size() == 1) {
            estimation.methods = auto_covariance_methods(estimation.rank);
        } else if (const std::optional<CovarianceMethod> method = covariance_method_of(name); method && !std::ranges::contains(estimation.methods, *method)) {
            estimation.methods.push_back(*method);
        } else if (!method) {
            return std::unexpected(CommandError{"invalid_params", std::format("unknown covariance method '{}'", name), "auto alone, or a list of empirical, diagonal_fixed, "
                                                                                                                       "shrinkage, shrunk, ledoit_wolf, oas, pca, factor_analysis"});
        }
    }
    for (const CovarianceMethod method : estimation.methods) {
        if ((method == CovarianceMethod::Pca || method == CovarianceMethod::FactorAnalysis) && estimation.rank.kind != CovarianceRank::Kind::Full) {
            return std::unexpected(CommandError{"invalid_params", std::format("{} needs rank full", covariance_method_name(method)), "set rank to full"});
        }
    }
    estimation.params.diagonal_fixed = {{"mag", params["mag"].to_double(0.1)}, {"grad", params["grad"].to_double(0.1)}, {"eeg", params["eeg"].to_double(0.1)}};
    return estimation;
}

/** @return @p value as a JSON number, null for none. */
JSONValue number_or_null(const std::optional<double>& value)
{
    if (value) {
        return JSONValue(*value);
    }
    return JSONValue(nullptr);
}

/** @return {"method", "loglik", "shrinkage", "n_components"} of each estimate, best first. */
JSONArray estimators_json(const std::vector<CovarianceEstimate>& estimates)
{
    JSONArray out;
    for (const CovarianceEstimate& estimate : estimates) {
        JSONObject one;
        one.insert("method", std::string(covariance_method_name(estimate.method)));
        one.insert("loglik", number_or_null(estimate.loglik));
        if (!estimate.shrinkage.empty()) {
            JSONObject shrinkage;
            for (const auto& [type, value] : estimate.shrinkage) {
                shrinkage.insert(type, value);
            }
            one.insert("shrinkage", shrinkage);
        }
        if (estimate.best_n_components > 0) {
            one.insert("n_components", estimate.best_n_components);
        }
        out.append(one);
    }
    return out;
}

/**
 * Keeps the MEG channels, the EEG channels or both of @p info and the rows of @p data, and every channel that is not
 * MEG or EEG (EOG for the rejection), as mne.Epochs(picks=("meg", "eog")) does; the projectors that apply to no channel
 * left go, as MNE-Python drops them.
 */
void pick_channel_types(Info& info, Eigen::MatrixXd& data, const std::string& channels)
{
    if (channels != "meg" && channels != "eeg") {
        return;
    }
    std::vector<int> keep;
    for (int k = 0; k < info.nchan; ++k) {
        const std::int32_t kind = info.chs[static_cast<std::size_t>(k)].kind;
        if ((kind != FIFFV_MEG_CH || channels == "meg") && (kind != FIFFV_EEG_CH || channels == "eeg")) {
            keep.push_back(k);
        }
    }
    Eigen::RowVectorXi sel(static_cast<Eigen::Index>(keep.size()));
    Eigen::MatrixXd picked(sel.size(), data.cols());
    for (Eigen::Index i = 0; i < sel.size(); ++i) {
        sel(i) = keep[static_cast<std::size_t>(i)];
        picked.row(i) = data.row(sel(i));
    }
    info = info.pick_info(sel);
    data = std::move(picked);
    std::erase_if(info.projs, [&info](const Projection& proj) {
        return std::ranges::none_of(proj.data.col_names, [&info](const std::string& name) { return has_channel(info.ch_names, name); });
    });
}

std::vector<BadSpan> bad_segments(const Raw& raw)
{
    const auto [onsets, ends] = raw.get_annotation_spans();
    std::vector<BadSpan> spans;
    for (std::size_t i = 0; i < raw.annotations.size(); ++i) {
        const auto& description = raw.annotations[i].description;
        if (to_lower(description).starts_with("bad")) {
            spans.push_back({onsets(i), ends(i), description});
        }
    }
    return spans;
}

std::expected<std::vector<int>, CommandError> epoch_ids(const JSONArray& given)
{
    std::vector<int> ids;
    std::set<int> seen;
    for (const auto& value : given) {
        const int id = value.to_int(-1);
        if (!value.is_integer() || id < 0 || !seen.insert(id).second) {
            return std::unexpected(CommandError{"invalid_params", "Invalid or repeated event ID.", "Give each non-negative event ID once, or leave events empty for all IDs."});
        }
        ids.push_back(id);
    }
    return ids;
}

/** @return The schema of the rank of the covariance. */
JSONObject rank_property()
{
    JSONObject schema =
        analyze_enum_schema({"data", "info", "full"}, "The rank: estimated from the data (rank=None), the channels less the projectors (info) or all channels (full).", "data");
    schema.insert("title", "Rank");
    return schema;
}

/** @return The schema of the channel types to keep. */
JSONObject channels_property()
{
    JSONObject schema = analyze_enum_schema({"meg+eeg", "meg", "eeg"},
                                            "The data channels: MEG and EEG, or one of them as mne.Epochs(picks=(\"meg\", \"eog\")); EOG stays for the rejection.", "meg+eeg");
    schema.insert("title", "Channels");
    return schema;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string mne::analyze_fiff_stem(const std::filesystem::path& file)
{
    std::string stem = without_suffix(utf8_from_path(file.filename()), ".fif");
    for (const char* suffix : {"-ave", "-raw", "_raw", "-fwd", "-cov", "-inv", "_tsss_mc", "_tsss", "_sss"}) {
        stem = without_suffix(stem, suffix);
    }
    return stem;
}

//=============================================================================================================

std::string mne::analyze_source_space_spacing(const std::filesystem::path& source_space)
{
    const std::string stem = without_suffix(without_suffix(utf8_from_path(source_space.filename()), ".fif"), "-src");
    for (const char* kind : {"oct-", "ico-", "oct", "ico"}) {
        if (const std::size_t at = stem.rfind(kind); at != std::string::npos) {
            return stem.substr(at);
        }
    }
    if (stem.ends_with("-all")) {
        return "all";
    }
    return stem;
}

//=============================================================================================================

std::filesystem::path mne::analyze_forward_file(const std::filesystem::path& measurement, const std::filesystem::path& source_space, bool meg, bool eeg)
{
    const std::string modality = meg && eeg ? "meg-eeg" : (meg ? "meg" : "eeg");
    return measurement.parent_path() / path_from_utf8(std::format("{}-{}-{}-fwd.fif", analyze_fiff_stem(measurement), modality, analyze_source_space_spacing(source_space)));
}

//=============================================================================================================

std::filesystem::path mne::analyze_inverse_file(const std::filesystem::path& forward, bool fixed)
{
    return forward.parent_path() / path_from_utf8(std::format("{}{}-inv.fif", analyze_fiff_stem(forward), fixed ? "-fixed" : ""));
}

//=============================================================================================================

std::string mne::analyze_covariance_summary(const JSONValue& result)
{
    const std::string method = result["method"].to_std_string();
    if (method.empty()) {
        return {};
    }
    std::string text = method;
    if (result["loglik"].is_number()) {
        text += std::format(", log-likelihood {:.1f}", result["loglik"].to_double());
        std::string others;
        const JSONArray estimators = result["estimators"].to_array(JSONArray());
        for (std::size_t i = 1; i < estimators.size(); ++i) {
            others += std::format("{}{} {:.1f}", others.empty() ? "" : ", ", estimators.at(i)["method"].to_std_string(), estimators.at(i)["loglik"].to_double());
        }
        if (!others.empty()) {
            text += " (" + others + ")";
        }
    }
    if (result["regularized"].is_object()) {
        text += ", regularised";
    }
    return text;
}

//=============================================================================================================

std::string_view mne::analyze_eeg_reference_issue(const Info& info, const std::vector<std::string>& channels)
{
    // The channels outside the operator are left out as bad ones are: only its good electrodes need the projector
    Info picked = info;
    if (!channels.empty()) {
        for (const std::string& name : info.ch_names) {
            if (std::ranges::find(channels, name) == channels.end() && !picked.isBad(name)) {
                picked.bads.push_back(name);
            }
        }
    }
    if (needs_eeg_average_ref_proj(picked)) {
        return kAnalyzeEegReferenceMessage;
    }
    // As _check_reference: _electrode_types(info), the good electrodes of the picked channels
    const bool electrodes = std::ranges::any_of(picked.chs, [&picked](const ChannelInfo& ch) {
        return (ch.kind == FIFFV_EEG_CH || ch.kind == FIFFV_ECOG_CH || ch.kind == FIFFV_SEEG_CH || ch.kind == FIFFV_DBS_CH) && !picked.isBad(ch.ch_name);
    });
    if (electrodes && picked.custom_ref_applied != FIFFV_MNE_CUSTOM_REF_OFF) {
        return kAnalyzeCustomReferenceMessage;
    }
    return {};
}

//=============================================================================================================

bool mne::analyze_needs_eeg_reference(const Info& info, const std::vector<std::string>& channels)
{
    return !analyze_eeg_reference_issue(info, channels).empty();
}

//=============================================================================================================

std::string mne::analyze_eeg_reference_error(const Info& info, const std::vector<std::string>& channels, const std::string& file)
{
    const std::string_view issue = analyze_eeg_reference_issue(info, channels);
    if (issue.empty()) {
        return {};
    }
    if (issue == kAnalyzeCustomReferenceMessage) {
        return std::format("{}: the EEG of {} holds a custom reference (custom_ref_applied), not the average reference projector", issue, file);
    }
    return std::format("{}: {} holds EEG without the average reference projector", issue, file);
}

//=============================================================================================================

bool mne::analyze_is_eeg_reference_error(std::string_view message)
{
    return message.starts_with(kAnalyzeEegReferenceMessage) || message.starts_with(kAnalyzeCustomReferenceMessage);
}

//=============================================================================================================

std::filesystem::path mne::analyze_eeg_reference_file(const std::filesystem::path& evoked)
{
    return evoked.parent_path() / path_from_utf8(analyze_fiff_stem(evoked) + "-avgref-ave.fif");
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void AnalyzeCommands::register_inverse_commands()
{
    // An input of a step: an opened file's id or a file; else the file of one of the kinds opened last; else the
    // first of the fallbacks that exists
    const auto input = [this](const JSONObject& params, const std::string& key, const std::vector<AnalyzeFileKind>& kinds,
                              const std::vector<std::filesystem::path>& fallbacks) -> std::optional<InputFile> {
        const std::string given = params[key].to_std_string();
        if (!given.empty()) {
            if (const AnalyzeSession::File* file = m_session.file(given)) {
                return InputFile{file->content->path, file->id};
            }
            return InputFile{path_from_utf8(given), {}};
        }
        for (auto it = m_session.files().rbegin(); it != m_session.files().rend(); ++it) {
            if (std::ranges::find(kinds, it->content->kind) != kinds.end()) {
                return InputFile{it->content->path, it->id};
            }
        }
        std::error_code error;
        for (const std::filesystem::path& fallback : fallbacks) {
            if (!fallback.empty() && std::filesystem::exists(fallback, error)) {
                return InputFile{fallback, {}};
            }
        }
        return std::nullopt;
    };
    // Files named in the parameters that are neither opened nor there: refused before a job starts, not in its thread
    const auto missing_input = [this](const JSONObject& params, std::initializer_list<const char*> keys) -> std::optional<CommandError> {
        for (const char* key : keys) {
            const std::string given = params[key].to_std_string();
            if (std::error_code error; !given.empty() && m_session.file(given) == nullptr && !std::filesystem::is_regular_file(path_from_utf8(given), error)) {
                return CommandError{"not_found", std::format("there is no file {} ({})", given, key),
                                    std::format("give an opened file's id (analyze.files) or a file that exists as {}; empty for the one opened last", key)};
            }
        }
        return std::nullopt;
    };
    const auto bem_folder = [this]() {
        return m_session.subject().empty() ? std::filesystem::path() : m_session.subject().subjects_dir / path_from_utf8(m_session.subject().name) / "bem";
    };
    const auto source_space_of = [this, input, bem_folder](const JSONObject& params) {
        const std::string subject = m_session.subject().name;
        return input(params, "source_space", {AnalyzeFileKind::SourceSpace}, {bem_folder() / path_from_utf8(subject + "-oct-6-src.fif")});
    };
    const auto bem_solution_of = [this, input, bem_folder](const JSONObject& params) {
        const std::string subject = m_session.subject().name;
        return input(params, "bem_solution", {AnalyzeFileKind::BemSolution},
                     {bem_folder() / path_from_utf8(subject + "-5120-5120-5120-bem-sol.fif"), bem_folder() / path_from_utf8(subject + "-5120-bem-sol.fif")});
    };
    const auto measurement_of = [input](const JSONObject& params) {
        return input(params, "measurement", {AnalyzeFileKind::Raw, AnalyzeFileKind::Evoked}, {});
    };
    // Opens a file a step wrote, shows it and goes to the step
    const auto show = [this](const std::filesystem::path& file, const std::string& step, JSONObject& result) {
        Expected<std::vector<std::string>> opened = m_session.open_file(file);
        if (opened) {
            result.insert("id", opened->front());
            m_session.select_file(opened->front());
        } else {
            result.insert("open_error", std::string(opened.error().what()));
        }
        m_session.set_step(step);
    };

    //=========================================================================================================
    // Forward
    //=========================================================================================================

    CommandEntry forwardStatus;
    forwardStatus.id = "analyze.forward.status";
    forwardStatus.label = "Forward status";
    forwardStatus.group = "Forward";
    forwardStatus.description = "What the Forward step would use: the source space, the BEM solution, the measurement whose sensors it computes for, the head to "
                                "MRI transform (of the Alignment step, a -trans.fif or an operator opened) and the forward solution opened last.";
    forwardStatus.kind = CommandKind::Status;
    forwardStatus.params = analyze_object_schema();
    forwardStatus.result = analyze_result_schema("{\"source_space\", \"bem_solution\", \"measurement\", \"transform\", \"forward\"}: each {\"id\", \"file\"} or null");
    forwardStatus.effects = EffectObserve;
    forwardStatus.handler = [this, input, source_space_of, bem_solution_of, measurement_of](const JSONObject&) -> Outcome {
        const JSONObject none;
        const std::string transform = m_session.head_to_mri_source();
        return JSONValue(JSONObject{{"source_space", input_json(source_space_of(none))},
                                    {"bem_solution", input_json(bem_solution_of(none))},
                                    {"measurement", input_json(measurement_of(none))},
                                    {"transform", transform.empty() ? JSONValue(nullptr) : JSONValue(transform)},
                                    {"forward", input_json(input(none, "forward", {AnalyzeFileKind::Forward}, {}))}});
    };
    add(std::move(forwardStatus));

    // The forward solution, as mne.make_forward_solution(info, trans, src, bem, meg, eeg, mindist)
    CommandEntry forward;
    forward.id = "analyze.forward.compute";
    forward.label = "Compute the forward solution";
    forward.group = "Forward";
    forward.menu_path = "Forward/Compute Forward Solution\xE2\x80\xA6";
    forward.description = "Computes the MEG and EEG forward solution of the measurement's sensors for the source space with the BEM solution and the head to MRI "
                          "transform, as mne.make_forward_solution does (free orientations in head coordinates, accurate coil definitions); sources closer "
                          "than mindist to the inner skull are omitted. Writes it next to the measurement (<stem>-meg-eeg-oct-6-fwd.fif) and opens it.";
    forward.params = analyze_object_schema(
        JSONObject{{"source_space", analyze_file_property("Source space", "An opened file's id or a -src.fif; empty for the one opened last or bem/<subject>-oct-6-src.fif.")},
                   {"bem_solution",
                    analyze_file_property("BEM solution", "An opened file's id or a -bem-sol.fif; empty for the one opened last or the subject's 5120-5120-5120 solution.")},
                   {"measurement", analyze_file_property("Measurement", "An opened file's id or a raw or -ave.fif with the sensors; empty for the one opened last.")},
                   {"meg", analyze_bool_property("MEG", "Compute the MEG forward solution.", true)},
                   {"eeg", analyze_bool_property("EEG", "Compute the EEG forward solution (needs a three-layer BEM).", true)},
                   {"mindist", analyze_number_property("Minimum distance", "Omit sources closer than this to the inner skull, in mm.", 5.0, 0.0, 20.0, "mm")},
                   {"file", analyze_file_property("File", "Where to write it; empty for <stem>-<meg-eeg>-<spacing>-fwd.fif next to the measurement.")},
                   {"overwrite", analyze_overwrite_property()}});
    forward.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"channels\": {\"meg\", \"eeg\"}, \"sources\": [lh, rh], "
                                           "\"omitted\": [lh, rh], \"mindist_mm\", \"gain_norm\": {\"meg\", \"eeg\"} (Frobenius norms of the gain rows), \"transform\"}");
    forward.effects = EffectConfigure | EffectWriteFile;
    forward.examples = {JSONObject{{"source_space", "subjects/sample/bem/sample-oct-6-src.fif"},
                                   {"bem_solution", "subjects/sample/bem/sample-5120-5120-5120-bem-sol.fif"},
                                   {"measurement", "MEG/sample/sample_audvis_raw.fif"},
                                   {"overwrite", true}},
                        JSONObject{{"eeg", false}, {"mindist", 5.0}, {"file", "sample_audvis-meg-oct-6-fwd.fif"}, {"overwrite", true}}};
    add_job(std::move(forward), [this, source_space_of, bem_solution_of, measurement_of, show, missing_input](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        if (std::optional<CommandError> missing = missing_input(params, {"source_space", "bem_solution", "measurement"})) {
            return std::unexpected(*missing);
        }
        const std::optional<InputFile> src = source_space_of(params);
        if (!src) {
            return std::unexpected(CommandError{"not_found", "no source space", "set one up in the Anatomy step (analyze.anatomy.source_space) or open a -src.fif"});
        }
        const std::optional<InputFile> bem = bem_solution_of(params);
        if (!bem) {
            return std::unexpected(CommandError{"not_found", "no BEM solution", "compute one in the Anatomy step (analyze.anatomy.bem_solution) or open a -bem-sol.fif"});
        }
        const std::optional<InputFile> meas = measurement_of(params);
        if (!meas) {
            return std::unexpected(CommandError{"not_found", "no measurement", "open the raw data or the evoked responses whose sensors the solution is for"});
        }
        const std::optional<Transform> headToMri = m_session.head_to_mri();
        if (!headToMri) {
            return std::unexpected(CommandError{"not_found", "no head to MRI transform", "align the head and the MRI (the Alignment step) or open a -trans.fif"});
        }
        const bool meg = params["meg"].to_bool(true);
        const bool eeg = params["eeg"].to_bool(true);
        if (!meg && !eeg) {
            return std::unexpected(CommandError{"invalid_params", "neither MEG nor EEG", "compute at least one of them"});
        }
        const double mindist = params["mindist"].to_double(5.0);
        auto file = analyze_output_file(params, analyze_forward_file(meas->path, src->path, meg, eeg));
        if (!file) {
            return std::unexpected(file.error());
        }
        auto settings = std::make_shared<ForwardSolverSettings>();
        settings->srcname = utf8_from_path(src->path);
        settings->bemname = utf8_from_path(bem->path);
        settings->measname = utf8_from_path(meas->path);
        settings->solname = utf8_from_path(*file);
        settings->mri_head_t = headToMri->inverted();
        settings->include_meg = meg;
        settings->include_eeg = eeg;
        // mne.make_forward_solution uses the accurate coil definitions
        settings->accurate = true;
        settings->mindist = static_cast<float>(std::max(0.0, mindist) / 1000.0);
        viz::JobPlan plan;
        plan.label = std::format("Computing the forward solution of {}", utf8_from_path(meas->path.filename()));
        plan.work = [settings, srcFile = src->path, out = *file, mindist, transform = m_session.head_to_mri_source()](const viz::JobContext& job) -> Outcome {
            job.progress(0.02, "Reading the source space, the sensors and the BEM solution");
            ForwardSolver solver(settings);
            if (job.cancelled()) {
                return std::unexpected(CommandError{"cancelled", "cancelled", {}});
            }
            job.progress(0.15, "Computing the fields of every source");
            std::unique_ptr<Forward> fwd = solver.calculateFwd();
            if (!fwd) {
                return std::unexpected(CommandError{"failed", "the forward solution could not be computed",
                                                    "the source space, the BEM solution and the measurement must belong together, and EEG needs a three-layer BEM "
                                                    "solution (eeg: false for MEG alone); see the log"});
            }
            if (job.cancelled()) {
                return std::unexpected(CommandError{"cancelled", "cancelled", {}});
            }
            job.progress(0.95, std::format("Writing {}", utf8_from_path(out.filename())));
            if (auto written = fwd->write(out); !written) {
                return std::unexpected(analyze_error_of(written.error()));
            }
            // The sources mindist omitted: the source space's sources less those of the solution
            JSONArray sources;
            JSONArray omitted;
            const Expected<SourceSpaces> original = SourceSpaces::read(srcFile, false);
            for (std::int32_t h = 0; h < fwd->src.size(); ++h) {
                const int kept = fwd->src[h].nuse;
                sources.append(kept);
                omitted.append(original && h < original->size() ? (*original)[h].nuse - kept : 0);
            }
            return JSONValue(JSONObject{{"file", utf8_from_path(out)},
                                        {"channels", JSONObject{{"meg", count_channels(*fwd, true)}, {"eeg", count_channels(*fwd, false)}}},
                                        {"sources", sources},
                                        {"omitted", omitted},
                                        {"mindist_mm", mindist},
                                        {"gain_norm", gain_norm_json(*fwd)},
                                        {"transform", transform}});
        };
        plan.finish = [show](const JSONValue& result) -> Outcome {
            JSONObject json = result.to_object(JSONObject());
            show(path_from_utf8(json["file"].to_std_string()), "forward", json);
            return JSONValue(json);
        };
        return plan;
    });

    //=========================================================================================================
    // Covariance
    //=========================================================================================================

    CommandEntry covariance;
    covariance.id = "analyze.covariance.compute";
    covariance.label = "Compute the noise covariance";
    covariance.group = "Covariance";
    covariance.menu_path = "Covariance/Compute Noise Covariance\xE2\x80\xA6";
    covariance.description =
        "Computes the noise covariance of raw data as MNE-Python does: from the pre-stimulus part of epochs (source 'epochs': "
        "mne.compute_covariance(mne.Epochs(raw, events, ids, tmin, epoch_tmax, baseline=(None, 0), reject, proj=True), tmax=tmax, method, rank)) or "
        "from all of an empty-room recording (source 'raw': mne.compute_raw_covariance(raw, tstep, reject, method, rank)), over the good MEG and EEG "
        "channels or one of them. The method is mne.compute_covariance's: 'empirical' (its default and this one's) is the sample covariance, "
        "regularised as mne.cov.regularize(cov, info, mag, grad, eeg, proj=True) as MNE-C does unless regularize is off; 'shrunk', 'ledoit_wolf', 'oas', "
        "'diagonal_fixed', 'shrinkage', 'pca' and 'factor_analysis' regularise themselves and are not regularised again; with several methods (the "
        "tutorial's ['shrunk', 'empirical']) or 'auto' (shrunk, diagonal_fixed, empirical) the one of the best cross-validated log-likelihood is kept. "
        "Writes it next to the data (<stem>-cov.fif) and opens it.";
    covariance.params = analyze_object_schema(
        JSONObject{{"measurement", analyze_file_property("Raw data", "An opened file's id or a raw FIFF; empty for the raw data opened last.")},
                   {"source", analyze_enum_schema({"epochs", "raw"}, "epochs: the pre-stimulus part of epochs around events; raw: all of the data (empty room).", "epochs")},
                   {"events", JSONObject{{"type", "array"}, {"title", "Events"}, {"items", JSONObject{{"type", "integer"}}}, {"description", "The event ids of the epochs; empty for every id."}}},
                   {"tmin", analyze_number_property("Start", "Start of the epochs and the covariance, s.", -0.2, -5.0, 0.0, "s")},
                   {"tmax", analyze_number_property("End", "End of the covariance window in the epochs, s.", 0.0, -5.0, 5.0, "s")},
                   {"epoch_tmax", analyze_number_property("Epoch end", "End of the epochs, s; the rejection looks at the whole epoch.", 0.5, -5.0, 5.0, "s")},
                   {"tstep", analyze_number_property("Segment", "Length of the segments of raw data, s.", 0.2, 0.01, 10.0, "s")},
                   {"reject", limits_property("Reject", "Peak-to-peak limits by channel type (T/m, T, V); empty for grad 4000e-13, mag 4e-12, eog 150e-6.")},
                   {"channels", channels_property()},
                   {"method",
                    JSONObject{{"type", "array"},
                               {"title", "Method"},
                               {"items", analyze_enum_schema(covariance_method_names(), "A method of mne.compute_covariance, or auto alone.")},
                               {"default", JSONArray{"empirical"}},
                               {"description", "The estimator: empirical (MNE-Python's default), or several to choose from by their cross-validated log-likelihood, "
                                               "e.g. shrunk and empirical as the tutorial, or auto; pca and factor_analysis need rank full."}}},
                   {"rank", rank_property()},
                   {"regularize", analyze_bool_property("Regularize", "Add a part of the mean variance of each channel type to the diagonal of an empirical covariance.", true)},
                   {"mag", analyze_number_property("Magnetometers", "Regularisation of the magnetometers (regularize and diagonal_fixed).", 0.1, 0.0, 1.0)},
                   {"grad", analyze_number_property("Gradiometers", "Regularisation of the gradiometers (regularize and diagonal_fixed).", 0.1, 0.0, 1.0)},
                   {"eeg", analyze_number_property("EEG", "Regularisation of the EEG channels (regularize and diagonal_fixed).", 0.1, 0.0, 1.0)},
                   {"file", analyze_file_property("File", "Where to write it; empty for <stem>-cov.fif next to the data.")},
                   {"overwrite", analyze_overwrite_property()}});
    covariance.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"source\", \"epochs\" or \"segments\", \"channels\", "
                                              "\"meg\", \"eeg\", \"nfree\", \"bads\", \"projs\", \"method\" (the one kept), \"loglik\" (its cross-validated log-likelihood, null for "
                                              "one method), \"rank\" (per channel type), \"estimators\": [{\"method\", \"loglik\", \"shrinkage\", \"n_components\"}] best first, "
                                              "\"regularized\", \"diagonal_mean\": {\"grad\", \"mag\", \"eeg\"} (mean noise variance per channel type)}");
    covariance.effects = EffectConfigure | EffectWriteFile;
    covariance.examples = {JSONObject{{"measurement", "MEG/sample/ernoise_raw.fif"}, {"source", "raw"}, {"reject", JSONObject{{"grad", 4000e-13}, {"mag", 4e-12}}}, {"overwrite", true}},
                           JSONObject{{"measurement", "MEG/sample/sample_audvis_raw.fif"}, {"events", JSONArray{1}}, {"channels", "meg"}, {"method", JSONArray{"shrunk", "empirical"}}, {"file", "MEG/sample/sample_audvis_shrunk-cov.fif"}, {"overwrite", true}},
                           JSONObject{{"measurement", "MEG/sample/sample_audvis_raw.fif"}, {"events", JSONArray{1, 2, 3, 4}}, {"file", "MEG/sample/sample_audvis_events-cov.fif"}, {"overwrite", true}}};
    const auto plan_covariance = [](const JSONObject& params, const std::filesystem::path& recording) -> std::expected<viz::JobPlan, CommandError> {
        const bool epochs = params["source"].to_std_string() != "raw";
        const auto ids = epoch_ids(params["events"].to_array());
        if (!ids) {
            return std::unexpected(ids.error());
        }
        EpochParameters parameters;
        parameters.tmin = params["tmin"].to_double(-0.2);
        parameters.tmax = params["epoch_tmax"].to_double(0.5);
        parameters.baseline = true;
        parameters.baseline_min = std::nullopt;
        parameters.baseline_max = 0.0;
        parameters.reject = limits_of(params["reject"], parameters.reject);
        parameters.proj = true;
        const double covTmax = params["tmax"].to_double(0.0);
        if (epochs && (parameters.tmax < parameters.tmin || covTmax < parameters.tmin)) {
            return std::unexpected(CommandError{"invalid_params", "the window ends before it starts", "tmin < tmax <= epoch_tmax"});
        }
        const double tstep = params["tstep"].to_double(0.2);
        const std::map<std::string, double> rawReject = limits_of(params["reject"], {{"grad", 4000e-13}, {"mag", 4e-12}});
        const bool regularizeAsked = params["regularize"].to_bool(true);
        const double mag = params["mag"].to_double(0.1);
        const double grad = params["grad"].to_double(0.1);
        const double eeg = params["eeg"].to_double(0.1);
        const std::string channels = params["channels"].to_std_string();
        std::expected<CovarianceEstimation, CommandError> estimators = estimation_of(params);
        if (!estimators) {
            return std::unexpected(estimators.error());
        }
        // The estimators other than the sample covariance regularise themselves
        const bool regularize = regularizeAsked && estimators->methods.size() == 1 && estimators->methods.front() == CovarianceMethod::Empirical;
        auto file = analyze_output_file(params, {});
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Computing the noise covariance of {}", utf8_from_path(recording.filename()));
        plan.work = [in = recording, out = *file, epochs, eventIds = *ids, parameters, covTmax, tstep, rawReject, regularize, mag, grad, eeg, channels,
                     estimation = *estimators](const viz::JobContext& job) -> Outcome {
            job.progress(0.02, std::format("Reading {}", utf8_from_path(in.filename())));
            Expected<Raw> read = read_raw(in);
            if (!read) {
                return std::unexpected(analyze_error_of(read.error()));
            }
            Eigen::MatrixXd data;
            Eigen::MatrixXd times;
            if (read->last_samp < read->first_samp || !read->read_raw_segment(data, times, read->first_samp, read->last_samp)) {
                return std::unexpected(CommandError{"failed", std::format("the data of {} cannot be read", utf8_from_path(in.filename())), {}});
            }
            if (job.cancelled()) {
                return std::unexpected(CommandError{"cancelled", "cancelled", {}});
            }
            Info info = read->info;
            pick_channel_types(info, data, channels);
            JSONObject result{{"file", utf8_from_path(out)}, {"source", epochs ? "epochs" : "raw"}};
            std::optional<Covariance> cov;
            std::vector<CovarianceEstimate> estimates;
            std::optional<Error> failed;
            if (epochs) {
                job.progress(0.5, "Finding the events and cutting the epochs");
                const std::string stim = default_stim_channel(info);
                if (stim.empty()) {
                    return std::unexpected(CommandError{"not_found", std::format("{} has no stimulus channel", utf8_from_path(in.filename())), "use source 'raw'"});
                }
                Expected<Events> found = Events::find_events(*read, stim);
                if (!found) {
                    return std::unexpected(analyze_error_of(found.error()));
                }
                std::vector<int> use = eventIds;
                if (use.empty()) {
                    std::set<int> all;
                    for (Eigen::Index k = 0; k < found->events.rows(); ++k) {
                        all.insert(found->events(k, 2));
                    }
                    use.assign(all.begin(), all.end());
                }
                // As mne.Epochs(proj=True): the projectors of the recording are applied
                for (Projection& proj : info.projs) {
                    proj.active = true;
                }
                int used = 0;
                job.progress(0.6, "Estimating the covariance");
                Expected<Covariance> computed = epochs_covariance(data, info, read->first_samp, found->events, use, parameters, ssp_projector(info), bad_segments(*read), std::nullopt, covTmax,
                                                                  &estimation, &used, &estimates);
                if (computed) {
                    cov = std::move(*computed);
                } else {
                    failed = computed.error();
                }
                result.insert("epochs", used);
                JSONArray usedIds;
                for (const int id : use) {
                    usedIds.append(id);
                }
                result.insert("events", usedIds);
            } else {
                job.progress(0.5, "Computing the covariance of the segments");
                int segments = 0;
                Expected<Covariance> computed = raw_covariance(data, info, read->first_samp, 0.0, std::nullopt, tstep, rawReject, {}, bad_segments(*read), &estimation, &segments, &estimates);
                if (computed) {
                    cov = std::move(*computed);
                } else {
                    failed = computed.error();
                }
                if (cov) {
                    // As mne.compute_raw_covariance: the projectors of the recording are kept, not applied
                    for (Projection& proj : cov->projs) {
                        proj.active = false;
                    }
                }
                result.insert("segments", segments);
            }
            if (!cov) {
                if (failed && failed->code == ErrorCode::InvalidArgument) {
                    return std::unexpected(analyze_error_of(*failed));
                }
                return std::unexpected(CommandError{"not_found", "no good epoch or segment to compute the covariance from", "relax the rejection limits or choose other events"});
            }
            result.insert("method", cov->method);
            result.insert("loglik", number_or_null(cov->loglik));
            result.insert("estimators", estimators_json(estimates));
            if (!estimates.empty()) {
                JSONObject rank;
                for (const auto& [type, value] : estimates.front().rank) {
                    rank.insert(type, value);
                }
                result.insert("rank", rank);
            }
            if (regularize) {
                job.progress(0.85, "Regularising");
                *cov = cov->regularize(info, mag, grad, eeg, true);
            }
            result.insert("regularized", regularize ? JSONValue(JSONObject{{"mag", mag}, {"grad", grad}, {"eeg", eeg}}) : JSONValue(false));
            job.progress(0.95, std::format("Writing {}", utf8_from_path(out.filename())));
            if (auto written = write_cov(out, *cov); !written) {
                return std::unexpected(analyze_error_of(written.error()));
            }
            for (const auto& [key, value] : covariance_json(*cov)) {
                result.insert(key, value);
            }
            result.insert("diagonal_mean", diagonal_mean_json(*cov, info));
            return JSONValue(result);
        };
        return plan;
    };
    add_recording_job(std::move(covariance), plan_covariance, AnalyzeFileKind::Covariance);

    //=========================================================================================================
    // Evoked response
    //=========================================================================================================

    CommandEntry average;
    average.id = "analyze.evoked.average";
    average.label = "Average the epochs";
    average.group = "Covariance";
    average.menu_path = "Covariance/Average the Epochs\xE2\x80\xA6";
    average.description =
        "Cuts epochs of raw data around events and averages them as MNE-Python does: mne.Epochs(raw, events, ids, tmin, tmax, baseline=(None, 0), "
        "reject, proj=True).average() over the data channels (the bad ones too), of the MEG and EEG channels or of one of them as the tutorial's "
        "epochs.average().pick(\"meg\"). Writes the evoked response next to the data (<stem>-ave.fif) and opens it: the inverse is applied to it.";
    average.params = analyze_object_schema(
        JSONObject{{"measurement", analyze_file_property("Raw data", "An opened file's id or a raw FIFF; empty for the raw data opened last.")},
                   {"events", JSONObject{{"type", "array"}, {"title", "Events"}, {"items", JSONObject{{"type", "integer"}}}, {"description", "The event ids of the epochs; empty for every id."}}},
                   {"tmin", analyze_number_property("Start", "Start of the epochs, s.", -0.2, -5.0, 0.0, "s")},
                   {"tmax", analyze_number_property("End", "End of the epochs, s.", 0.5, 0.0, 5.0, "s")},
                   {"baseline", analyze_bool_property("Baseline", "Subtract the mean from the start of the epoch to 0 s, as baseline=(None, 0).", true)},
                   {"reject", limits_property("Reject", "Peak-to-peak limits by channel type (T/m, T, V); empty for grad 4000e-13, mag 4e-12, eog 150e-6.")},
                   {"channels", channels_property()},
                   {"comment", JSONObject{{"type", "string"}, {"title", "Name"}, {"default", ""}, {"description", "The name of the response; empty for the event ids."}}},
                   {"file", analyze_file_property("File", "Where to write it; empty for <stem>-ave.fif next to the data.")},
                   {"overwrite", analyze_overwrite_property()}});
    average.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"events\", \"epoch_samples\" (accepted absolute onsets at \"sfreq\" Hz), \"comment\", \"nave\" (epochs averaged), "
                                           "\"dropped\" (epochs rejected or outside the data), \"channels\": {\"meg\", \"eeg\"}, \"tmin\", \"tmax\", \"samples\"}");
    average.effects = EffectConfigure | EffectWriteFile;
    average.examples = {JSONObject{{"measurement", "MEG/sample/sample_audvis_raw.fif"}, {"events", JSONArray{1}}, {"channels", "meg"}, {"comment", "aud_l"}, {"file", "MEG/sample/sample_audvis_aud_l-ave.fif"}, {"overwrite", true}},
                        JSONObject{{"measurement", "MEG/sample/sample_audvis_raw.fif"}, {"events", JSONArray{1, 2, 3, 4}}, {"file", "MEG/sample/sample_audvis_avg-ave.fif"}, {"overwrite", true}}};
    const auto plan_average = [](const JSONObject& params, const std::filesystem::path& recording) -> std::expected<viz::JobPlan, CommandError> {
        const auto ids = epoch_ids(params["events"].to_array());
        if (!ids) {
            return std::unexpected(ids.error());
        }
        EpochParameters parameters;
        parameters.tmin = params["tmin"].to_double(-0.2);
        parameters.tmax = params["tmax"].to_double(0.5);
        parameters.baseline = params["baseline"].to_bool(true);
        parameters.baseline_min = std::nullopt;
        parameters.baseline_max = 0.0;
        parameters.reject = limits_of(params["reject"], parameters.reject);
        parameters.proj = true;
        const std::string channels = params["channels"].to_std_string();
        const std::string comment = params["comment"].to_std_string();
        auto file = analyze_output_file(params, {});
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Averaging the epochs of {}", utf8_from_path(recording.filename()));
        plan.work = [in = recording, out = *file, eventIds = *ids, parameters, channels, comment](const viz::JobContext& job) -> Outcome {
            job.progress(0.02, std::format("Reading {}", utf8_from_path(in.filename())));
            Expected<Raw> read = read_raw(in);
            if (!read) {
                return std::unexpected(analyze_error_of(read.error()));
            }
            Eigen::MatrixXd data;
            Eigen::MatrixXd times;
            if (read->last_samp < read->first_samp || !read->read_raw_segment(data, times, read->first_samp, read->last_samp)) {
                return std::unexpected(CommandError{"failed", std::format("the data of {} cannot be read", utf8_from_path(in.filename())), {}});
            }
            if (job.cancelled()) {
                return std::unexpected(CommandError{"cancelled", "cancelled", {}});
            }
            const std::string stim = default_stim_channel(read->info);
            if (stim.empty()) {
                return std::unexpected(CommandError{"not_found", std::format("{} has no stimulus channel", utf8_from_path(in.filename())), {}});
            }
            job.progress(0.5, "Finding the events and cutting the epochs");
            Expected<Events> found = Events::find_events(*read, stim);
            if (!found) {
                return std::unexpected(analyze_error_of(found.error()));
            }
            Info info = read->info;
            pick_channel_types(info, data, channels);
            std::vector<int> use = eventIds;
            if (use.empty()) {
                std::set<int> all;
                for (Eigen::Index k = 0; k < found->events.rows(); ++k) {
                    all.insert(found->events(k, 2));
                }
                use.assign(all.begin(), all.end());
            }
            // As mne.Epochs(proj=True): the projectors of the recording are applied
            for (Projection& proj : info.projs) {
                proj.active = true;
            }
            const Eigen::MatrixXd projector = ssp_projector(info);
            const auto bad = bad_segments(*read);
            EpochGroup epochs;
            std::string name;
            for (const int id : use) {
                EpochGroup one = cut_epochs(data, info, read->first_samp, found->events, id, parameters, projector, bad);
                if (epochs.sum.size() == 0) {
                    epochs = std::move(one);
                } else {
                    epochs.sum += one.sum;
                    epochs.events.insert(epochs.events.end(), one.events.begin(), one.events.end());
                    epochs.dropped.insert(epochs.dropped.end(), one.dropped.begin(), one.dropped.end());
                }
                name += (name.empty() ? "" : " + ") + std::to_string(id);
            }
            if (epochs.events.empty()) {
                return std::unexpected(CommandError{"not_found", "no good epoch to average", "relax the rejection limits or choose other events"});
            }
            const Evoked evoked = average_epochs(epochs, info, parameters, comment.empty() ? name : comment);
            job.progress(0.95, std::format("Writing {}", utf8_from_path(out.filename())));
            EvokedSet set;
            set.info = evoked.info;
            set.evoked.push_back(evoked);
            if (Expected<void> written = write_evokeds(out, set); !written) {
                return std::unexpected(analyze_error_of(written.error()));
            }
            int meg = 0;
            int eeg = 0;
            for (const ChannelInfo& ch : evoked.info.chs) {
                meg += ch.kind == FIFFV_MEG_CH ? 1 : 0;
                eeg += ch.kind == FIFFV_EEG_CH ? 1 : 0;
            }
            JSONArray usedIds;
            for (const int id : use) {
                usedIds.append(id);
            }
            std::ranges::sort(epochs.events);
            JSONArray samples;
            for (const int sample : epochs.events) {
                samples.append(sample);
            }
            return JSONValue(JSONObject{{"file", utf8_from_path(out)},
                                        {"events", usedIds},
                                        {"epoch_samples", samples},
                                        {"sfreq", static_cast<double>(info.sfreq)},
                                        {"comment", evoked.comment},
                                        {"nave", evoked.nave},
                                        {"dropped", static_cast<std::int64_t>(epochs.dropped.size())},
                                        {"channels", JSONObject{{"meg", meg}, {"eeg", eeg}}},
                                        {"tmin", static_cast<double>(evoked.times(0))},
                                        {"tmax", static_cast<double>(evoked.times(evoked.times.size() - 1))},
                                        {"samples", static_cast<std::int64_t>(evoked.times.size())}});
        };
        return plan;
    };
    add_recording_job(std::move(average), plan_average, AnalyzeFileKind::Evoked);

    //=========================================================================================================
    // EEG average reference
    //=========================================================================================================

    CommandEntry reference;
    reference.id = "analyze.evoked.eeg_reference";
    reference.label = "Add the EEG average reference";
    reference.group = "Inverse";
    reference.menu_path = "Inverse/Add the EEG Average Reference";
    reference.description = "Adds the average reference projector of the good EEG channels to evoked responses, as MNE-Python's "
                            "evoked.set_eeg_reference(projection=True): inactive, the data unchanged; the inverse operator made for them applies it, as "
                            "inverse modelling of EEG needs. Writes them next to the evoked responses (<stem>-avgref-ave.fif) and opens them; nothing is "
                            "written when they have one.";
    reference.params = analyze_object_schema(
        JSONObject{{"evoked", analyze_file_property("Evoked responses", "An opened file's id or an -ave.fif; empty for the evoked responses opened last.")},
                   {"file", analyze_file_property("File", "Where to write them; empty for <stem>-avgref-ave.fif next to the evoked responses.")},
                   {"overwrite", analyze_overwrite_property()}});
    reference.result = analyze_result_schema("{\"added\", \"file\", \"id\", \"projector\": {\"desc\", \"kind\", \"active\", \"channels\"}}: added false (and no file) when the "
                                             "evoked responses have the projector");
    reference.effects = EffectConfigure | EffectWriteFile;
    reference.examples = {JSONObject{}, JSONObject{{"evoked", "f1"}, {"overwrite", true}}};
    reference.handler = [input, show](const JSONObject& params) -> CommandOutcome {
        const std::optional<InputFile> evoked = input(params, "evoked", {AnalyzeFileKind::Evoked}, {});
        if (!evoked) {
            return std::unexpected(CommandError{"not_found", "no evoked responses", "open an -ave.fif or average the epochs (analyze.evoked.average)"});
        }
        // As they are: their projectors neither applied nor activated
        Expected<EvokedSet> read = read_evokeds(evoked->path, {}, {}, false);
        if (!read) {
            return std::unexpected(analyze_error_of(read.error()));
        }
        EvokedSet set = std::move(*read);
        const auto projector_json = [](const Info& info) {
            for (const Projection& proj : info.projs) {
                if (proj.kind == FIFFV_PROJ_ITEM_EEG_AVREF || proj.desc == "Average EEG reference") {
                    return JSONObject{{"desc", proj.desc}, {"kind", proj.kind}, {"active", proj.active}, {"channels", static_cast<std::int64_t>(proj.data.col_names.size())}};
                }
            }
            return JSONObject();
        };
        if (has_eeg_average_ref_proj(set.info)) {
            return JSONValue(JSONObject{{"added", false}, {"file", utf8_from_path(evoked->path)}, {"id", evoked->id}, {"projector", projector_json(set.info)}});
        }
        Eigen::MatrixXd none;
        set_eeg_reference(none, set.info, {}, true);
        if (!has_eeg_average_ref_proj(set.info)) {
            return std::unexpected(CommandError{"invalid_params", std::format("{} has no good EEG channel", utf8_from_path(evoked->path.filename())), "the average reference is of the good EEG channels"});
        }
        for (Evoked& response : set.evoked) {
            response.info.projs = set.info.projs;
            response.info.custom_ref_applied = set.info.custom_ref_applied;
        }
        auto file = analyze_output_file(params, analyze_eeg_reference_file(evoked->path));
        if (!file) {
            return std::unexpected(file.error());
        }
        if (Expected<void> written = write_evokeds(*file, set); !written) {
            return std::unexpected(analyze_error_of(written.error()));
        }
        JSONObject result{{"added", true}, {"file", utf8_from_path(*file)}, {"projector", projector_json(set.info)}};
        show(*file, "inverse", result);
        return JSONValue(result);
    };
    add(std::move(reference));

    //=========================================================================================================
    // Inverse
    //=========================================================================================================

    CommandEntry inverse;
    inverse.id = "analyze.inverse.make";
    inverse.label = "Make the inverse operator";
    inverse.group = "Inverse";
    inverse.menu_path = "Inverse/Make Inverse Operator\xE2\x80\xA6";
    inverse.description = "Makes the inverse operator of the forward solution and the noise covariance for the channels and projectors of the measurement, "
                          "as mne.minimum_norm.make_inverse_operator(info, fwd, cov, loose, depth, fixed) does (bad channels left out, depth weighting "
                          "limited to the gradiometers); writes it next to the forward solution (<stem>-inv.fif) and opens it, so that the Results step applies it.";
    inverse.params = analyze_object_schema(
        JSONObject{{"forward", analyze_file_property("Forward solution", "An opened file's id or a -fwd.fif; empty for the one opened last.")},
                   {"covariance", analyze_file_property("Noise covariance", "An opened file's id or a -cov.fif; empty for the one opened last.")},
                   {"measurement", analyze_file_property("Measurement", "An opened file's id or the -ave.fif or raw data whose channels, bad channels and projectors "
                                                                        "the operator is for; empty for the evoked responses (else the raw data) opened last.")},
                   {"loose", analyze_number_property("Loose", "Weight of the source components tangential to the cortex; 1 is free.", 0.2, 0.0, 1.0)},
                   {"depth", analyze_number_property("Depth", "Exponent of the depth weighting; 0 for none.", 0.8, 0.0, 1.0)},
                   {"fixed", analyze_bool_property("Fixed", "Sources normal to the cortex only.", false)},
                   {"file", analyze_file_property("File", "Where to write it; empty for <forward stem>-inv.fif next to the forward solution.")},
                   {"overwrite", analyze_overwrite_property()}});
    inverse.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"channels\", \"sources\", \"orientation\", \"loose\", \"depth\", "
                                           "\"singular_values\": the five largest, \"rank\"}");
    inverse.effects = EffectConfigure | EffectWriteFile;
    inverse.examples = {JSONObject{{"forward", "MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif"}, {"covariance", "MEG/sample/sample_audvis-cov.fif"}, {"overwrite", true}},
                        JSONObject{{"fixed", true}, {"overwrite", true}}, JSONObject{{"loose", 1.0}, {"depth", 0.0}, {"overwrite", true}}};
    add_job(std::move(inverse), [this, input, missing_input](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        if (std::optional<CommandError> missing = missing_input(params, {"forward", "covariance", "measurement"})) {
            return std::unexpected(*missing);
        }
        const std::optional<InputFile> fwd = input(params, "forward", {AnalyzeFileKind::Forward}, {});
        if (!fwd) {
            return std::unexpected(CommandError{"not_found", "no forward solution", "compute one in the Forward step (analyze.forward.compute) or open a -fwd.fif"});
        }
        const std::optional<InputFile> cov = input(params, "covariance", {AnalyzeFileKind::Covariance}, {});
        if (!cov) {
            return std::unexpected(CommandError{"not_found", "no noise covariance", "compute one in the Covariance step (analyze.covariance.compute) or open a -cov.fif"});
        }
        std::optional<InputFile> meas = input(params, "measurement", {AnalyzeFileKind::Evoked}, {});
        if (!meas) {
            meas = input(params, "measurement", {AnalyzeFileKind::Raw}, {});
        }
        if (!meas) {
            return std::unexpected(CommandError{"not_found", "no measurement", "open the evoked responses or the raw data the operator is for"});
        }
        const bool fixed = params["fixed"].to_bool(false);
        auto file = analyze_output_file(params, analyze_inverse_file(fwd->path, fixed));
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Making the inverse operator of {}", utf8_from_path(fwd->path.filename()));
        plan.work = inverse_work(fwd->path, cov->path, meas->path, *file, params, false);
        plan.finish = [this](const JSONValue& result) -> Outcome {
            JSONObject json = result.to_object(JSONObject());
            Expected<std::vector<std::string>> opened = m_session.open_file(path_from_utf8(json["file"].to_std_string()));
            if (opened) {
                json.insert("id", opened->front());
                m_session.set_processing(opened->front(), json["processing"].to_array());
                m_session.select_file(opened->front());
            } else {
                json.insert("open_error", std::string(opened.error().what()));
            }
            m_session.set_step("inverse");
            return JSONValue(json);
        };
        return plan;
    });
}

//=============================================================================================================

viz::JobPlan::Work AnalyzeCommands::inverse_work(const std::filesystem::path& fwdFile, const std::filesystem::path& covFile,
                                                 const std::filesystem::path& measFile, const std::filesystem::path& out, const JSONObject& params, bool checkGeometry)
{
    const bool fixed = params["fixed"].to_bool(false);
    const double loose = fixed ? 0.0 : params["loose"].to_double(0.2);
    const double depth = params["depth"].to_double(0.8);
    return [fwdFile, covFile, measFile, out, fixed, loose, depth, checkGeometry](const viz::JobContext& job) -> Outcome {
        job.progress(0.05, "Reading the forward solution, the noise covariance and the measurement info");
        PipelineNode node;
        node.id = "inverse";
        node.op_type = "analyze.inverse.make";
        node.attributes = JSONObject{{"loose", loose}, {"depth", depth}, {"fixed", fixed}};
        node.tool_version = MNE_CPP_VERSION;
        node.verification.provenance.mne_cpp_version = node.tool_version;
        for (const auto& [role, path] : {std::pair{"forward", fwdFile}, std::pair{"covariance", covFile}, std::pair{"measurement", measFile}}) {
            std::error_code ec;
            if (std::filesystem::equivalent(path, out, ec)) {
                return std::unexpected(CommandError{"invalid_params", "An inverse cannot replace one of its inputs.", "Choose a different output file."});
            }
            const auto hash = file_sha256(path);
            if (!hash) {
                return std::unexpected(analyze_error_of(hash.error()));
            }
            node.verification.provenance.input_hashes[role] = *hash;
        }
        Expected<Forward> forwardRead = Forward::read(fwdFile, Forward::ReadOptions{.surf_ori = true});
        if (!forwardRead) {
            return std::unexpected(analyze_error_of(forwardRead.error()));
        }
        Expected<Covariance> noiseCov = read_cov(covFile);
        if (!noiseCov) {
            return std::unexpected(analyze_error_of(noiseCov.error()));
        }
        Expected<Info> info = read_info(measFile);
        if (!info) {
            return std::unexpected(analyze_error_of(info.error()));
        }
        if (checkGeometry) {
            const auto& model = forwardRead->info;
            for (const auto& ch : model.chs) {
                if (ch.kind != FIFFV_MEG_CH && ch.kind != FIFFV_EEG_CH) {
                    continue;
                }
                const int index = info->channelIndex(ch.ch_name);
                if (index < 0) {
                    continue;
                }
                const auto& sensor = info->chs[static_cast<std::size_t>(index)];
                if (sensor.kind != ch.kind || sensor.unit != ch.unit || !(sensor.chpos == ch.chpos) ||
                    (ch.kind == FIFFV_MEG_CH && (model.dev_head_t.empty() || info->dev_head_t.empty() || model.dev_head_t.from != info->dev_head_t.from || model.dev_head_t.to != info->dev_head_t.to || !model.dev_head_t.trans.isApprox(info->dev_head_t.trans, 1e-6f)))) {
                    return std::unexpected(CommandError{"invalid_params", std::format("Incompatible forward geometry at {}.", ch.ch_name), "Use a forward solution for this recording and head position."});
                }
            }
        }
        // The EEG forward model is of average-referenced data: as MNE-Python's apply_inverse(), the operator needs
        // the projector (MNE-Python's make_inverse_operator() only warns; the estimate would be wrong)
        if (std::string issue = analyze_eeg_reference_error(*info, forwardRead->info.ch_names, utf8_from_path(measFile.filename())); !issue.empty()) {
            return std::unexpected(CommandError{"eeg_reference_missing",
                                                std::move(issue),
                                                "add it to the evoked responses (analyze.evoked.eeg_reference, MNE-Python's set_eeg_reference(projection=True)) and "
                                                "make the operator for them, or leave the EEG out of the forward solution (analyze.forward.compute eeg false)"});
        }
        if (job.cancelled()) {
            return std::unexpected(CommandError{"cancelled", "cancelled", {}});
        }
        job.progress(0.3, "Whitening, depth weighting and decomposing the gain matrix");
        const InverseOperator op =
            InverseOperator::make_inverse_operator(*info, std::move(*forwardRead), *noiseCov, static_cast<float>(loose), static_cast<float>(depth), fixed, true);
        if (op.nsource <= 0) {
            return std::unexpected(CommandError{"failed", "the inverse operator could not be made", "the forward solution and the covariance must share channels"});
        }
        job.progress(0.95, std::format("Writing {}", utf8_from_path(out.filename())));
        if (auto written = op.write(out); !written) {
            return std::unexpected(analyze_error_of(written.error()));
        }
        JSONArray sing;
        for (Eigen::Index i = 0; i < std::min<Eigen::Index>(5, op.sing.size()); ++i) {
            sing.append(static_cast<double>(op.sing(i)));
        }
        JSONObject result{{"channels", op.nchan}, {"sources", op.nsource}, {"orientation", fixed ? "fixed" : (loose >= 1.0 ? "free" : "loose")}, {"loose", loose}, {"depth", depth}, {"singular_values", sing}, {"rank", static_cast<std::int64_t>(op.sing.size())}};
        const auto hash = file_sha256(out);
        if (!hash) {
            return std::unexpected(analyze_error_of(hash.error()));
        }
        node.executed_at = std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());
        node.dirty = false;
        node.extras.insert("output_sha256", *hash);
        node.extras.insert("result", result);
        result.insert("processing", JSONArray{node.to_json()});
        result.insert("file", utf8_from_path(out));
        return result;
    };
}
