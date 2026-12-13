//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_inverse.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Forward, Covariance and Inverse steps of MNE Analyze: the analyze.forward.*, analyze.covariance.* and
 *           analyze.inverse.* commands on ForwardSolver, the raw processing of mne_dsp and InverseOperator.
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

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <set>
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
    forward.examples = {JSONObject{}, JSONObject{{"eeg", false}, {"mindist", 5.0}, {"file", "sample_audvis-meg-oct-6-fwd.fif"}, {"overwrite", true}}};
    add_job(std::move(forward), [this, source_space_of, bem_solution_of, measurement_of, show](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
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
                                                    "the source space, the BEM solution and the measurement must belong together; see the log"});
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
        "mne.compute_covariance(mne.Epochs(raw, events, ids, tmin, epoch_tmax, baseline=(None, 0), reject, proj=True), tmax=tmax, method='empirical')) or "
        "from all of an empty-room recording (source 'raw': mne.compute_raw_covariance(raw, tstep, reject)), over the good MEG and EEG channels; "
        "regularised as mne.cov.regularize(cov, info, mag, grad, eeg, proj=True) unless regularize is off. Writes it next to the data (<stem>-cov.fif) and opens it.";
    covariance.params = analyze_object_schema(
        JSONObject{{"measurement", analyze_file_property("Raw data", "An opened file's id or a raw FIFF; empty for the raw data opened last.")},
                   {"source", analyze_enum_schema({"epochs", "raw"}, "epochs: the pre-stimulus part of epochs around events; raw: all of the data (empty room).", "epochs")},
                   {"events", JSONObject{{"type", "array"}, {"title", "Events"}, {"items", JSONObject{{"type", "integer"}}}, {"description", "The event ids of the epochs; empty for every id."}}},
                   {"tmin", analyze_number_property("Start", "Start of the epochs and the covariance, s.", -0.2, -5.0, 0.0, "s")},
                   {"tmax", analyze_number_property("End", "End of the covariance window in the epochs, s.", 0.0, -5.0, 5.0, "s")},
                   {"epoch_tmax", analyze_number_property("Epoch end", "End of the epochs, s; the rejection looks at the whole epoch.", 0.5, -5.0, 5.0, "s")},
                   {"tstep", analyze_number_property("Segment", "Length of the segments of raw data, s.", 0.2, 0.01, 10.0, "s")},
                   {"reject", limits_property("Reject", "Peak-to-peak limits by channel type (T/m, T, V); empty for grad 4000e-13, mag 4e-12, eog 150e-6.")},
                   {"regularize", analyze_bool_property("Regularize", "Add a part of the mean variance of each channel type to its diagonal.", true)},
                   {"mag", analyze_number_property("Magnetometers", "Regularisation of the magnetometers.", 0.1, 0.0, 1.0)},
                   {"grad", analyze_number_property("Gradiometers", "Regularisation of the gradiometers.", 0.1, 0.0, 1.0)},
                   {"eeg", analyze_number_property("EEG", "Regularisation of the EEG channels.", 0.1, 0.0, 1.0)},
                   {"file", analyze_file_property("File", "Where to write it; empty for <stem>-cov.fif next to the data.")},
                   {"overwrite", analyze_overwrite_property()}});
    covariance.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"source\", \"epochs\" or \"segments\", \"channels\", "
                                              "\"meg\", \"eeg\", \"nfree\", \"bads\", \"projs\", \"regularized\", \"diagonal_mean\": {\"grad\", \"mag\", \"eeg\"} (mean noise variance per channel type)}");
    covariance.effects = EffectConfigure | EffectWriteFile;
    covariance.examples = {JSONObject{{"events", JSONArray{1, 2, 3, 4}}},
                           JSONObject{{"measurement", "MEG/sample/ernoise_raw.fif"}, {"source", "raw"}, {"reject", JSONObject{{"grad", 4000e-13}, {"mag", 4e-12}}}}};
    add_job(std::move(covariance), [input, show](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const std::optional<InputFile> raw = input(params, "measurement", {AnalyzeFileKind::Raw}, {});
        if (!raw) {
            return std::unexpected(CommandError{"not_found", "no raw data", "open the raw data (or the empty-room recording) first"});
        }
        const bool epochs = params["source"].to_std_string() != "raw";
        std::vector<int> ids;
        const JSONArray given = params["events"].to_array(JSONArray());
        for (std::size_t i = 0; i < given.size(); ++i) {
            ids.push_back(static_cast<int>(given.at(i).to_integer()));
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
        const bool regularize = params["regularize"].to_bool(true);
        const double mag = params["mag"].to_double(0.1);
        const double grad = params["grad"].to_double(0.1);
        const double eeg = params["eeg"].to_double(0.1);
        auto file = analyze_output_file(params, raw->path.parent_path() / path_from_utf8(analyze_fiff_stem(raw->path) + (epochs ? "" : "_raw") + "-cov.fif"));
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Computing the noise covariance of {}", utf8_from_path(raw->path.filename()));
        plan.work = [in = raw->path, out = *file, epochs, ids, parameters, covTmax, tstep, rawReject, regularize, mag, grad, eeg](const viz::JobContext& job) -> Outcome {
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
            JSONObject result{{"file", utf8_from_path(out)}, {"source", epochs ? "epochs" : "raw"}};
            std::optional<Covariance> cov;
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
                std::vector<int> use = ids;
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
                cov = epochs_covariance(data, info, read->first_samp, found->events, use, parameters, ssp_projector(info), {}, std::nullopt, covTmax, &used);
                result.insert("epochs", used);
                JSONArray usedIds;
                for (const int id : use) {
                    usedIds.append(id);
                }
                result.insert("events", usedIds);
            } else {
                job.progress(0.5, "Computing the covariance of the segments");
                int segments = 0;
                cov = raw_covariance(data, info, read->first_samp, 0.0, std::nullopt, tstep, rawReject, {}, {}, &segments);
                if (cov) {
                    // As mne.compute_raw_covariance: the projectors of the recording are kept, not applied
                    for (Projection& proj : cov->projs) {
                        proj.active = false;
                    }
                }
                result.insert("segments", segments);
            }
            if (!cov) {
                return std::unexpected(CommandError{"not_found", "no good epoch or segment to compute the covariance from", "relax the rejection limits or choose other events"});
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
        plan.finish = [show](const JSONValue& result) -> Outcome {
            JSONObject json = result.to_object(JSONObject());
            show(path_from_utf8(json["file"].to_std_string()), "covariance", json);
            return JSONValue(json);
        };
        return plan;
    });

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
    inverse.examples = {JSONObject{}, JSONObject{{"fixed", true}, {"overwrite", true}}, JSONObject{{"loose", 1.0}, {"depth", 0.0}}};
    add_job(std::move(inverse), [this, input](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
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
        const double loose = fixed ? 0.0 : params["loose"].to_double(0.2);
        const double depth = params["depth"].to_double(0.8);
        auto file = analyze_output_file(params, analyze_inverse_file(fwd->path, fixed));
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Making the inverse operator of {}", utf8_from_path(fwd->path.filename()));
        plan.work = [fwdFile = fwd->path, covFile = cov->path, measFile = meas->path, out = *file, fixed, loose, depth](const viz::JobContext& job) -> Outcome {
            job.progress(0.05, "Reading the forward solution, the noise covariance and the measurement info");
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
            return JSONValue(JSONObject{{"file", utf8_from_path(out)},
                                        {"channels", op.nchan},
                                        {"sources", op.nsource},
                                        {"orientation", fixed ? "fixed" : (loose >= 1.0 ? "free" : "loose")},
                                        {"loose", loose},
                                        {"depth", depth},
                                        {"singular_values", sing},
                                        {"rank", static_cast<std::int64_t>(op.sing.size())}});
        };
        plan.finish = [this](const JSONValue& result) -> Outcome {
            JSONObject json = result.to_object(JSONObject());
            Expected<std::vector<std::string>> opened = m_session.open_file(path_from_utf8(json["file"].to_std_string()));
            if (opened) {
                json.insert("id", opened->front());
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
