//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_results.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Labels and Morph steps of MNE Analyze: the analyze.labels.* and analyze.morph.* commands on
 *           LabelTimeCourse and SourceMorph, and the frames of a movie.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_results.h"
#include "analyze_commands.h"
#include "analyze_connectivity.h"
#include "analyze_inverse.h"
#include "analyze_schema.h"
#include "analyze_session.h"

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/core/core.h>
#include <mne/fwd/fwd.h>
#include <mne/inv/inv.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <string_view>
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

/** What a morph job computes and its finish shows. */
struct MorphOutcome
{
    AnalyzeSubject subject;
    AnalyzeEstimate estimate;
};

std::vector<std::string> strings_of(const JSONValue& value)
{
    std::vector<std::string> out;
    for (const JSONValue& entry : value.to_array(JSONArray())) {
        out.push_back(entry.to_std_string());
    }
    return out;
}

/** The hint of a failed analyze.labels.time_courses: what to do about the failure, from the session's state. */
std::string label_courses_hint(const AnalyzeSession& session, const Error& error, const std::vector<std::string>& labels, const std::vector<std::string>& modes,
                               const std::string& parcellation)
{
    const AnalyzeEstimate* estimate = session.estimate();
    if (estimate == nullptr) {
        return "show an estimate first (analyze.results.apply_inverse, pick_ori normal for the flips)";
    }
    constexpr std::array<std::string_view, 5> kModes{"mean", "mean_flip", "pca_flip", "max", "auto"};
    for (const std::string& mode : modes) {
        if (std::ranges::find(kModes, mode) == kModes.end()) {
            return "the modes are mean, mean_flip, pca_flip, max and auto";
        }
        if (mode != "mean" && mode != "max" && !estimate->src) {
            return "mean_flip and pca_flip need an estimate computed here (analyze.results.apply_inverse, pick_ori normal); mean and max work on any";
        }
    }
    if (session.subject().empty()) {
        return "open the subject of the estimate (analyze.subject.open)";
    }
    Expected<std::vector<std::string>> names = session.label_names(parcellation);
    if (!names) {
        return std::format("{} has no parcellation {} (label/<hemi>.{}.annot): give one it has, e.g. aparc, and analyze.labels.list lists its labels", session.subject().name,
                           parcellation, parcellation);
    }
    for (const std::string& label : labels) {
        if (std::ranges::find(*names, label) == names->end()) {
            return std::format("'{}' is no label of {}: analyze.labels.list names its labels (parcellation {}), e.g. superiortemporal-lh", label, parcellation,
                               parcellation);
        }
    }
    if (labels.empty()) {
        return "the peak lies in no label: name the labels (analyze.labels.list lists them)";
    }
    if (std::string_view(error.what()).find(placement_issue_tag(PlacementIssue::EmptyCluster)) != std::string_view::npos) {
        return "the label holds no source of the estimate's source space: choose a larger one (analyze.labels.list lists them)";
    }
    return "pick_ori normal (analyze.results.apply_inverse) gives the signed estimate the flips are for";
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string mne::analyze_file_slug(const std::string& text)
{
    std::string slug;
    for (const char c : text) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
            slug += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        } else if (!slug.empty() && slug.back() != '_') {
            slug += '_';
        }
    }
    while (!slug.empty() && slug.back() == '_') {
        slug.pop_back();
    }
    return slug;
}

//=============================================================================================================

std::filesystem::path mne::analyze_morph_file(const std::filesystem::path& evoked, const std::string& method, const std::string& condition, const std::string& subject_to)
{
    std::string stem = utf8_from_path(evoked.stem());
    for (const char* suffix : {"-ave", "_ave"}) {
        if (stem.size() > 4 && stem.ends_with(suffix)) {
            stem.resize(stem.size() - 4);
        }
    }
    return evoked.parent_path() / path_from_utf8(std::format("{}-{}-{}-{}", stem, analyze_file_slug(method), analyze_file_slug(condition), subject_to));
}

//=============================================================================================================

std::vector<Eigen::Index> mne::analyze_movie_samples(const Eigen::RowVectorXf& times, double tmin, double tmax, double step)
{
    std::vector<Eigen::Index> samples;
    if (times.size() == 0 || step <= 0.0 || tmax < tmin) {
        return samples;
    }
    const double first = times(0);
    const double last = times(times.size() - 1);
    for (double t = tmin; t <= tmax + 1e-9; t += step) {
        if (t < first - 1e-9 || t > last + 1e-9) {
            continue;
        }
        Eigen::Index nearest = 0;
        (times.cast<double>().array() - t).abs().minCoeff(&nearest);
        if (samples.empty() || samples.back() != nearest) {
            samples.push_back(nearest);
        }
    }
    return samples;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void AnalyzeCommands::register_results_commands()
{
    //=========================================================================================================
    // Labels
    //=========================================================================================================

    CommandEntry list;
    list.id = "analyze.labels.list";
    list.label = "Labels of a parcellation";
    list.group = "Labels";
    list.description = "The labels of a parcellation of the subject (label/<hemi>.<parcellation>.annot), named and sorted as mne.read_labels_from_annot does.";
    list.kind = CommandKind::Status;
    list.params = analyze_object_schema(JSONObject{{"parcellation", JSONObject{{"type", "string"}, {"default", "aparc"}, {"description", "The parcellation, e.g. aparc or aparc.a2009s."}}}});
    list.result = analyze_result_schema("{\"parcellation\", \"labels\": [\"bankssts-lh\", ...]}");
    list.effects = EffectObserve;
    list.examples = {JSONObject{}, JSONObject{{"parcellation", "aparc.a2009s"}}};
    list.handler = [this](const JSONObject& params) -> Outcome {
        const std::string parcellation(params["parcellation"].to_string("aparc"));
        Expected<std::vector<std::string>> names = m_session.label_names(parcellation);
        if (!names) {
            return std::unexpected(analyze_error_of(names.error(), "open a subject with label/<hemi>.<parcellation>.annot"));
        }
        return JSONValue(JSONObject{{"parcellation", parcellation}, {"labels", JSONArray::from_string_list(*names)}});
    };
    add(std::move(list));

    CommandEntry courses;
    courses.id = "analyze.labels.time_courses";
    courses.label = "Compute label time courses";
    courses.group = "Labels";
    courses.menu_path = "Labels/Compute Label Time Courses\xE2\x80\xA6";
    courses.description = "Reduces the estimate shown to labels of a parcellation, as mne.extract_label_time_course(stc, labels, src, mode) for each mode: the "
                          "mean over the label's sources, the mean with the sources whose normals point against the label's flipped (mean_flip), the first "
                          "principal component signed the same way (pca_flip) or the largest absolute value (max). Signed estimates "
                          "(analyze.results.apply_inverse with pick_ori normal) are what the flips are for. Shows them in the Labels tile.";
    courses.kind = CommandKind::Command;
    courses.params = analyze_object_schema(JSONObject{
        {"labels", JSONObject{{"type", "array"}, {"title", "Labels"}, {"items", JSONObject{{"type", "string"}}}, {"description", "Labels, e.g. superiortemporal-lh; empty for the label of the peak."}}},
        {"modes",
         JSONObject{{"type", "array"},
                    {"title", "Modes"},
                    {"items", analyze_enum_schema({"mean", "mean_flip", "pca_flip", "max", "auto"}, "A mode.")},
                    {"default", JSONArray{"mean", "mean_flip", "pca_flip"}},
                    {"description", "The modes; mean_flip and pca_flip need an estimate computed here (with its source space)."}}},
        {"parcellation", JSONObject{{"type", "string"}, {"title", "Parcellation"}, {"default", "aparc"}, {"description", "The parcellation of the labels."}}}});
    courses.result = analyze_result_schema("{\"parcellation\", \"labels\", \"modes\", \"method\", \"condition\", \"pick_ori\", \"samples\", \"courses\": [{\"label\", \"mode\", "
                                           "\"sources\", \"peak_sample\", \"peak_time\", \"peak_value\"}]}");
    courses.effects = EffectConfigure;
    courses.examples = {JSONObject{}, JSONObject{{"labels", JSONArray{"superiortemporal-lh", "transversetemporal-lh"}}, {"modes", JSONArray{"mean", "mean_flip", "pca_flip"}}}};
    courses.handler = [this](const JSONObject& params) -> Outcome {
        std::optional<AnalyzeLabelCourses> before;
        if (const AnalyzeLabelCourses* shown = m_session.label_courses()) {
            before = *shown;
        }
        std::vector<std::string> modes = strings_of(params["modes"]);
        if (modes.empty()) {
            modes = {"mean", "mean_flip", "pca_flip"};
        }
        const std::string parcellation(params["parcellation"].to_string("aparc"));
        Expected<const AnalyzeLabelCourses*> made = m_session.extract_label_courses(strings_of(params["labels"]), modes, parcellation);
        if (!made) {
            return std::unexpected(analyze_error_of(made.error(), label_courses_hint(m_session, made.error(), strings_of(params["labels"]), modes, parcellation)));
        }
        const AnalyzeLabelCourses after = **made;
        m_session.set_step("labels");
        m_application.history().push(viz::UndoableChange{.command = "analyze.labels.time_courses",
                                                         .label = "Label time courses",
                                                         .undo =
                                                             [this, before]() {
                                                                 m_session.set_label_courses(before);
                                                                 m_application.session().set_dirty();
                                                             },
                                                         .redo =
                                                             [this, after]() {
                                                                 m_session.set_label_courses(after);
                                                                 m_application.session().set_dirty();
                                                             }});
        m_application.session().set_dirty();
        return JSONValue(after.to_json());
    };
    add(std::move(courses));

    //=========================================================================================================
    // Morph
    //=========================================================================================================

    CommandEntry morph;
    morph.id = "analyze.morph.compute";
    morph.label = "Morph the estimate";
    morph.group = "Morph";
    morph.menu_path = "Morph/Morph to fsaverage\xE2\x80\xA6";
    morph.description = "Morphs the estimate shown to another subject, as mne.compute_source_morph(src, subject, subject_to, spacing, smooth).apply(stc): "
                        "smoothed on the subject's surface (until every vertex is reached, or for smooth steps) and taken to the ico-<spacing> vertices "
                        "of subject_to through the morph map of their registered spheres. Writes it next to the evoked responses "
                        "(<stem>-<method>-<condition>-<subject_to>-lh.stc and -rh.stc) and shows it on subject_to's cortex; analyze.morph.show goes back.";
    morph.params = analyze_object_schema(
        JSONObject{{"subject_to", JSONObject{{"type", "string"}, {"title", "Subject"}, {"default", "fsaverage"}, {"description", "The subject to morph to, in the subjects folder."}}},
                   {"spacing", JSONObject{{"type", "integer"}, {"title", "Spacing"}, {"minimum", 1}, {"maximum", 7}, {"default", 5}, {"description", "The icosahedron grade of the target vertices."}}},
                   {"smooth",
                    JSONObject{{"type", "integer"},
                               {"title", "Smoothing steps"},
                               {"minimum", 0},
                               {"maximum", 99},
                               {"default", 0},
                               {"description", "Smoothing steps; 0 for as many as reach every vertex (MNE-Python's smooth=None)."}}},
                   {"file", analyze_file_property("File", "The base of the -lh.stc and -rh.stc files; empty for <stem>-<method>-<condition>-<subject_to> next to the evoked responses.")},
                   {"overwrite", analyze_overwrite_property()}});
    morph.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"subject_to\", \"files\", \"vertices\": [lh, rh], \"smooth_steps\": [lh, rh], \"non_zeros\", \"peak\"}");
    morph.effects = EffectConfigure | EffectWriteFile;
    morph.examples = {JSONObject{}, JSONObject{{"subject_to", "fsaverage"}, {"spacing", 5}, {"smooth", 10}, {"overwrite", true}}};
    add_job(std::move(morph), [this](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const AnalyzeEstimate* estimate = m_session.estimate();
        if (estimate == nullptr) {
            return std::unexpected(CommandError{"not_found", "no source estimate is shown", "compute one (analyze.results.apply_inverse)"});
        }
        if (m_session.morph_shown()) {
            return std::unexpected(CommandError{"invalid_params", "the estimate shown is morphed already", "go back to the subject's own (analyze.morph.show native)"});
        }
        if (!estimate->src || estimate->subject.empty() || m_session.subject().empty()) {
            return std::unexpected(CommandError{"invalid_params", "the estimate shown has no source space of an open subject", "compute one here (analyze.results.apply_inverse)"});
        }
        const std::string subjectTo(params["subject_to"].to_string("fsaverage"));
        const std::filesystem::path subjectsDir = m_session.subject().subjects_dir;
        std::error_code error;
        if (!std::filesystem::exists(subjectsDir / path_from_utf8(subjectTo) / "surf" / "lh.sphere.reg", error)) {
            return std::unexpected(CommandError{"not_found", std::format("{} has no subject {} with surf/?h.sphere.reg", utf8_from_path(subjectsDir), subjectTo),
                                                "for fsaverage: mne.datasets.fetch_fsaverage(subjects_dir) puts it there"});
        }
        if (subjectTo == estimate->subject) {
            return std::unexpected(CommandError{"invalid_params", std::format("the estimate is on {} already", subjectTo), "choose another subject"});
        }
        const int spacing = static_cast<int>(params["spacing"].to_integer(5));
        // 0 (the default, also of the panel) smooths until every vertex is reached
        const int steps = static_cast<int>(params["smooth"].to_integer(0));
        const std::optional<int> smooth = steps > 0 ? std::optional<int>(steps) : std::nullopt;
        const AnalyzeSession::File* evoked = m_session.file(estimate->evoked_id);
        const std::filesystem::path fallback = analyze_morph_file(evoked ? evoked->content->path : subjectsDir / "estimate", estimate->method, estimate->condition, subjectTo);
        const std::string given = params["file"].to_std_string();
        const std::filesystem::path base = given.empty() ? fallback : path_from_utf8(given);
        for (const char* hemi : {"-lh.stc", "-rh.stc"}) {
            const std::filesystem::path file = path_from_utf8(utf8_from_path(base) + hemi);
            if (std::filesystem::exists(file, error) && !params["overwrite"].to_bool(false)) {
                return std::unexpected(CommandError{"exists", std::format("{} exists", utf8_from_path(file)), "Allow overwrite, or give another file."});
            }
        }
        std::array<std::vector<VertexIndex>, 2> from;
        for (std::int32_t s = 0; s < estimate->src->size(); ++s) {
            if (const int hemi = estimate->src->hemiOf(s); hemi >= 0) {
                from[static_cast<std::size_t>(hemi)] = estimate->src->hemisphereAt(s)->vertno;
            }
        }
        auto outcome = std::make_shared<MorphOutcome>();
        outcome->estimate = *estimate;
        viz::JobPlan plan;
        plan.label = std::format("Morphing the {} estimate of {} to {}", estimate->method, estimate->subject, subjectTo);
        plan.work = [outcome, from, subjectsDir, subjectFrom = estimate->subject, subjectTo, spacing, smooth, base](const viz::JobContext& job) -> Outcome {
            job.progress(0.05, std::format("Smoothing on {} and mapping to the ico-{} vertices of {}", subjectFrom, spacing, subjectTo));
            Expected<SourceMorph> computed = SourceMorph::computeSurface(from, subjectsDir, subjectFrom, subjectTo, spacing, smooth);
            if (!computed) {
                return std::unexpected(analyze_error_of(computed.error()));
            }
            if (job.cancelled()) {
                return std::unexpected(CommandError{"cancelled", "cancelled", {}});
            }
            job.progress(0.7, std::format("Reading the surfaces of {}", subjectTo));
            Expected<AnalyzeSubject> target = load_analyze_subject(subjectsDir, subjectTo);
            if (!target) {
                return std::unexpected(analyze_error_of(target.error()));
            }
            // The sources of the morphed estimate on the white surface of the subject it is on, with its normals
            auto targetSrc = std::make_shared<SourceSpaces>();
            const std::vector<VertexIndex>& to = computed->verticesTo();
            for (int hemi = 0; hemi < 2; ++hemi) {
                const auto white = target->surfaces.find(hemi == 0 ? "lh_white" : "rh_white");
                if (white == target->surfaces.end()) {
                    return std::unexpected(CommandError{"not_found", std::format("{} has no {}.white", subjectTo, hemi == 0 ? "lh" : "rh"), {}});
                }
                SourceSpaceHemisphere hemisphere;
                hemisphere.id = hemi == 0 ? FIFFV_MNE_SURF_LEFT_HEMI : FIFFV_MNE_SURF_RIGHT_HEMI;
                hemisphere.type = FIFFV_MNE_SPACE_SURFACE;
                hemisphere.coord_frame = FIFFV_COORD_MRI;
                hemisphere.np = static_cast<int>(white->second->rr().rows());
                hemisphere.rr = white->second->rr();
                hemisphere.nn = white->second->nn();
                hemisphere.inuse = Eigen::VectorXi::Zero(hemisphere.np);
                const auto first = to.begin() + (hemi == 0 ? 0 : computed->nVerticesToLh());
                const auto last = hemi == 0 ? to.begin() + computed->nVerticesToLh() : to.end();
                hemisphere.vertno.assign(first, last);
                for (const VertexIndex v : hemisphere.vertno) {
                    if (v.value() < 0 || v.value() >= hemisphere.np) {
                        return std::unexpected(CommandError{"failed", std::format("{} vertex {} is not on {}", placement_issue_tag(PlacementIssue::SourceOffMesh), v.value(), subjectTo), {}});
                    }
                    hemisphere.inuse(v.value()) = 1;
                }
                hemisphere.nuse = static_cast<int>(hemisphere.vertno.size());
                targetSrc->append(hemisphere);
            }
            SourceEstimate morphed = computed->apply(outcome->estimate.stc);
            if (morphed.empty()) {
                return std::unexpected(CommandError{"failed", "the estimate does not fit the morph", "its sources must be those of its source space"});
            }
            morphed.times = outcome->estimate.stc.times;
            job.progress(0.9, std::format("Writing {}-lh.stc and -rh.stc", utf8_from_path(base.filename())));
            if (Expected<void> written = morphed.write_hemisphere_pair(base); !written) {
                return std::unexpected(analyze_error_of(written.error()));
            }
            AnalyzeEstimate& shown = outcome->estimate;
            shown.stc = std::move(morphed);
            shown.left_rows = computed->nVerticesToLh();
            shown.src = std::move(targetSrc);
            shown.subject = subjectTo;
            shown.files = {path_from_utf8(utf8_from_path(base) + "-lh.stc"), path_from_utf8(utf8_from_path(base) + "-rh.stc")};
            outcome->subject = std::move(*target);
            return JSONValue(JSONObject{{"subject_from", subjectFrom},
                                        {"subject_to", subjectTo},
                                        {"files", JSONArray{utf8_from_path(shown.files[0]), utf8_from_path(shown.files[1])}},
                                        {"vertices", JSONArray{computed->nVerticesToLh(), static_cast<int>(computed->verticesTo().size()) - computed->nVerticesToLh()}},
                                        {"smooth_steps", JSONArray{computed->smoothSteps()[0], computed->smoothSteps()[1]}},
                                        {"non_zeros", static_cast<std::int64_t>(computed->matrix().nonZeros())}});
        };
        plan.finish = [this, outcome](const JSONValue& result) -> Outcome {
            JSONObject json = result.to_object(JSONObject());
            m_session.show_morph(std::move(outcome->subject), std::move(outcome->estimate));
            m_session.set_step("morph");
            const std::optional<AnalyzePeak> top = m_session.peak();
            json.insert("peak", top ? JSONValue(top->to_json()) : JSONValue(nullptr));
            return JSONValue(json);
        };
        return plan;
    });

    CommandEntry connectivity;
    connectivity.id = "analyze.connectivity.compute";
    connectivity.label = "Compute connectivity";
    connectivity.group = "Labels";
    connectivity.menu_path = "Labels/Compute Connectivity\xE2\x80\xA6";
    connectivity.description =
        "The connectivity of the labels of the Labels step over single trials, as MNE-Python's examples of label connectivity: the "
        "epochs of the raw data around the events (mne.Epochs(raw, events, ids, tmin, tmax, baseline=(None, 0), reject, proj=True)), the "
        "estimate of each with the inverse operator, method, SNR and orientation of the estimate shown (apply_inverse_epochs), reduced to "
        "the label time courses with the first mode of the Labels step (extract_label_time_course). The spectral methods compute their "
        "connectivity from fmin to fmax averaged over the band, as mne_connectivity.spectral_connectivity_epochs(method, mode, fmin, fmax, "
        "faverage=True, cwt_freqs, cwt_n_cycles); in mode cwt_morlet also averaged over the time points of the epochs. The time-course "
        "methods filter the data channels from fmin to fmax first (raw.filter(fmin, fmax)) and compute the envelope correlation "
        "(mne_connectivity.envelope_correlation(orthogonalize, log, absolute).combine()), the Pearson correlation (MNE-CPP's COR) or the "
        "peak over the lags of the absolute normalised cross-correlation (MNE-CPP's XCOR) of each epoch, averaged over the epochs. Of one "
        "averaged time course the phase locking value and the coherence are 1 by construction: there must be at least min_epochs epochs. "
        "Shown as a network whose nodes lie at the centroids of the labels on the white matter surface (layer network, analyze.view.network).";
    // The form names the choices as the other fields
    const auto titled = [](JSONObject property, const char* title) {
        property.insert("title", title);
        return property;
    };
    connectivity.params = analyze_object_schema(
        JSONObject{{"events", JSONObject{{"type", "array"}, {"title", "Events"}, {"items", JSONObject{{"type", "integer"}}}, {"minItems", 1}, {"description", "The event ids of the epochs, e.g. [1]."}}},
                   {"method", titled(analyze_enum_schema(analyze_connectivity_methods(), "The method: of mne_connectivity's spectral connectivity coherence, imaginary coherence, phase locking value, "
                                                                                         "phase lag index, weighted phase lag index, debiased squared weighted phase lag index or unbiased squared "
                                                                                         "phase lag index; of the band-passed time courses mne_connectivity's envelope correlation, the Pearson "
                                                                                         "correlation or the peak normalised cross-correlation.",
                                                         "coh"),
                                     "Method")},
                   {"mode", titled(analyze_enum_schema({"multitaper", "fourier", "cwt_morlet"}, "The spectra of the spectral methods: multitaper (DPSS, half bandwidth 4), fourier (Hann window) or "
                                                                                                "cwt_morlet (Morlet wavelets of cwt_freqs).",
                                                       "multitaper"),
                                   "Spectra")},
                   {"fmin", analyze_number_property("Lowest frequency", "The lower edge of the band; of the filter of the time-course methods.", 8.0, 0.0, 1000.0, "Hz")},
                   {"fmax", analyze_number_property("Highest frequency", "The upper edge of the band; of the filter of the time-course methods.", 13.0, 0.0, 1000.0, "Hz")},
                   {"cwt_freqs", JSONObject{{"type", "array"}, {"title", "Wavelet frequencies"}, {"items", JSONObject{{"type", "number"}}}, {"description", "The frequencies of the Morlet wavelets of mode cwt_morlet, Hz (cwt_freqs); empty for every whole Hz from fmin to fmax."}}},
                   {"cwt_n_cycles", JSONObject{{"type", "array"}, {"title", "Wavelet cycles"}, {"items", JSONObject{{"type", "number"}}}, {"default", JSONArray{7.0}}, {"description", "The cycles of the wavelets (cwt_n_cycles): one for all or one per frequency."}}},
                   {"orthogonalize", titled(analyze_enum_schema({"pairwise", "none"}, "Of the envelope correlation: orthogonalise each pair (pairwise) or not.", "pairwise"), "Orthogonalize")},
                   {"log", JSONObject{{"type", "boolean"}, {"title", "Log envelopes"}, {"default", false}, {"description", "Of the envelope correlation: square and log the envelopes first."}}},
                   {"absolute", JSONObject{{"type", "boolean"}, {"title", "Absolute"}, {"default", true}, {"description", "Of the orthogonalised envelope correlation: the absolute values before making it symmetric."}}},
                   {"min_epochs", JSONObject{{"type", "integer"}, {"title", "Fewest epochs"}, {"minimum", 2}, {"maximum", 100000}, {"default", 10}, {"description", "Fewer good epochs are refused: the estimates of few trials are biased (an independent pair has a phase locking value of about sqrt(pi / 4 n))."}}},
                   {"measurement", analyze_file_property("Raw data", "An opened file's id or a raw FIFF; empty for the raw data opened last.")},
                   {"tmin", analyze_number_property("Start", "Start of the epochs, s.", -0.2, -5.0, 0.0, "s")},
                   {"tmax", analyze_number_property("End", "End of the epochs, s.", 0.5, 0.0, 5.0, "s")}},
        {"events"});
    connectivity.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"method\", \"mode\", \"fmin\", \"fmax\", \"freqs\" (Hz), \"tapers\", \"times\", "
                                                "\"cwt_n_cycles\", \"filter\" ({\"l_freq\", \"h_freq\"} of the time-course methods), \"envelope\", \"epochs\", \"dropped\", "
                                                "\"labels\", \"label_mode\", \"estimate\", \"notes\", \"pairs\": [{\"a\", \"b\", \"weight\"}]}: each pair once, the imaginary "
                                                "coherence of seed a and target b");
    connectivity.effects = EffectConfigure;
    connectivity.examples = {JSONObject{{"events", JSONArray{1}}},
                             JSONObject{{"events", JSONArray{1}}, {"method", "wpli"}, {"mode", "fourier"}, {"fmin", 13.0}, {"fmax", 30.0}},
                             JSONObject{{"events", JSONArray{1}}, {"method", "coh"}, {"mode", "cwt_morlet"}, {"cwt_freqs", JSONArray{8.0, 10.0, 12.0}}, {"cwt_n_cycles", JSONArray{3.0}}},
                             JSONObject{{"events", JSONArray{1}}, {"method", "envelope_correlation"}, {"fmin", 8.0}, {"fmax", 13.0}}};
    add_job(std::move(connectivity), [this](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const std::string method(params["method"].to_string("coh"));
        const std::string mode(params["mode"].to_string("multitaper"));
        const double fmin = params["fmin"].to_double(8.0);
        const double fmax = params["fmax"].to_double(13.0);
        const auto minEpochs = static_cast<int>(params["min_epochs"].to_integer(10));
        if (!(fmin < fmax)) {
            return std::unexpected(CommandError{"invalid_params", std::format("the band must rise: fmin {:g} Hz, fmax {:g} Hz", fmin, fmax), {}});
        }
        const bool spectral = std::ranges::find(analyze_spectral_methods(), method) != analyze_spectral_methods().end();
        if (!spectral && std::ranges::find(analyze_time_methods(), method) == analyze_time_methods().end()) {
            return std::unexpected(CommandError{"invalid_params", std::format("unknown connectivity method '{}'", method), {}});
        }
        const auto numbers = [](const JSONArray& array) {
            std::vector<double> values;
            for (const JSONValue& value : array) {
                values.push_back(value.to_double());
            }
            return values;
        };
        AnalyzeCwtParameters cwt;
        cwt.freqs = numbers(params["cwt_freqs"].to_array(JSONArray()));
        if (cwt.freqs.empty()) {
            for (double f = std::ceil(fmin); f <= fmax; f += 1.0) {
                cwt.freqs.push_back(f);
            }
        }
        if (const std::vector<double> cycles = numbers(params["cwt_n_cycles"].to_array(JSONArray())); !cycles.empty()) {
            cwt.n_cycles = cycles;
        }
        AnalyzeEnvelopeParameters envelope;
        envelope.orthogonalize = params["orthogonalize"].to_string("pairwise") != "none";
        envelope.log = params["log"].to_bool(false);
        envelope.absolute = params["absolute"].to_bool(true);
        std::vector<int> events;
        const JSONArray given = params["events"].to_array(JSONArray());
        for (std::size_t i = 0; i < given.size(); ++i) {
            events.push_back(static_cast<int>(given.at(i).to_integer()));
        }
        std::filesystem::path raw;
        if (const std::string measurement = params["measurement"].to_std_string(); !measurement.empty()) {
            const AnalyzeSession::File* opened = m_session.file(measurement);
            raw = opened != nullptr ? opened->content->path : path_from_utf8(measurement);
        }
        EpochParameters epochs;
        epochs.tmin = params["tmin"].to_double(-0.2);
        epochs.tmax = params["tmax"].to_double(0.5);
        Expected<AnalyzeLabelEpochsRequest> request = m_session.plan_label_epochs(raw, events, epochs);
        if (request && !spectral) {
            request->l_freq = fmin;
            request->h_freq = fmax;
        }
        if (!request) {
            return std::unexpected(CommandError{"not_found", request.error().what(),
                                                "open the raw data the evoked responses were averaged from, compute the estimate (analyze.results.apply_inverse) and the time courses "
                                                "of two labels or more (analyze.labels.time_courses)"});
        }
        Expected<Eigen::MatrixX3f> centroids = m_session.label_centroids();
        if (!centroids) {
            return std::unexpected(CommandError{"not_found", centroids.error().what(), "open the subject's surfaces (analyze.subject.open) and the labels of the time courses (analyze.labels.list)"});
        }
        viz::JobPlan plan;
        plan.label = std::format("Connectivity ({}) of {} labels over the epochs of {}", method, request->labels.size(), utf8_from_path(request->raw.filename()));
        // The network goes from the worker to the application's thread beside the result
        auto computedNetwork = std::make_shared<std::shared_ptr<ConnectivityNetwork>>();
        plan.work = [labelRequest = *request, positions = *centroids, method, mode, fmin, fmax, minEpochs, spectral, cwt, envelope, computedNetwork](const viz::JobContext& job) -> Outcome {
            Expected<AnalyzeLabelEpochs> labelEpochs = analyze_label_epochs(labelRequest, [&job](double fraction, const std::string& what) {
                job.progress(0.9 * fraction, what);
                return !job.cancelled();
            });
            if (!labelEpochs) {
                if (labelEpochs.error().code == ErrorCode::Cancelled) {
                    return std::unexpected(CommandError{"cancelled", "cancelled", {}});
                }
                if (analyze_is_eeg_reference_error(labelEpochs.error().what())) {
                    return std::unexpected(CommandError{"eeg_reference_missing", labelEpochs.error().what(),
                                                        "add the average EEG reference to the evoked responses (analyze.evoked.eeg_reference) and make the inverse operator again, or use one of MEG"});
                }
                return std::unexpected(analyze_error_of(labelEpochs.error()));
            }
            if (std::ssize(labelEpochs->courses) < minEpochs) {
                return std::unexpected(CommandError{"invalid_params",
                                                    std::format("{} good epochs of the events, fewer than {}: the connectivity of so few trials is biased", labelEpochs->courses.size(), minEpochs),
                                                    "choose more events, relax the rejection or lower min_epochs"});
            }
            job.progress(0.92, std::format("Connectivity ({}) over {} epochs", method, labelEpochs->courses.size()));
            Expected<AnalyzeConnectivity> computed = spectral ? analyze_spectral_connectivity(labelEpochs->courses, labelEpochs->sfreq, method, mode, fmin, fmax, positions, cwt)
                                                              : analyze_time_connectivity(labelEpochs->courses, labelEpochs->sfreq, method, envelope, positions);
            if (!computed) {
                const bool wavelets = std::string_view(computed.error().what()).starts_with("At least one of the wavelets");
                return std::unexpected(CommandError{"invalid_params", computed.error().what(), wavelets ? "use fewer cycles (cwt_n_cycles), higher frequencies or longer epochs (tmin, tmax)" : std::string()});
            }
            const Eigen::MatrixXd weights = computed->network.connectivity_matrix();
            JSONArray pairs;
            for (Eigen::Index a = 0; a < weights.rows(); ++a) {
                for (Eigen::Index b = a + 1; b < weights.cols(); ++b) {
                    pairs.append(JSONObject{{"a", labelRequest.labels[static_cast<std::size_t>(a)].name}, {"b", labelRequest.labels[static_cast<std::size_t>(b)].name}, {"weight", weights(a, b)}});
                }
            }
            JSONArray labels;
            for (const Label& label : labelRequest.labels) {
                labels.append(label.name);
            }
            JSONArray freqs;
            for (const double f : computed->freqs) {
                freqs.append(f);
            }
            JSONObject result{{"method", method},
                              {"mode", spectral ? mode : std::string()},
                              {"fmin", fmin},
                              {"fmax", fmax},
                              {"freqs", freqs},
                              {"tapers", computed->tapers},
                              {"times", computed->times},
                              {"epochs", static_cast<std::int64_t>(labelEpochs->courses.size())},
                              {"dropped", labelEpochs->dropped},
                              {"labels", labels},
                              {"label_mode", labelRequest.label_mode},
                              {"estimate", JSONObject{{"method", labelRequest.method}, {"snr", labelRequest.snr}, {"pick_ori", labelRequest.normal ? "normal" : "none"}}},
                              {"notes", JSONArray::from_string_list(computed->notes)},
                              {"pairs", pairs}};
            if (spectral && mode == "cwt_morlet") {
                JSONArray cycles;
                for (const double n : cwt.n_cycles) {
                    cycles.append(n);
                }
                result.insert("cwt_n_cycles", cycles);
            }
            if (!spectral) {
                result.insert("filter", JSONObject{{"l_freq", fmin}, {"h_freq", fmax}});
            }
            if (method == "envelope_correlation") {
                result.insert("envelope", JSONObject{{"orthogonalize", envelope.orthogonalize ? "pairwise" : "none"}, {"log", envelope.log}, {"absolute", envelope.absolute}});
            }
            *computedNetwork = std::make_shared<ConnectivityNetwork>(std::move(computed->network));
            return JSONValue(result);
        };
        plan.finish = [this, computedNetwork](const JSONValue& result) -> Outcome {
            // The labels may have changed meanwhile: the network is of the labels it was computed for
            const AnalyzeLabelCourses* shownCourses = m_session.label_courses();
            const JSONArray labels = result["labels"].to_array(JSONArray());
            if (!*computedNetwork || shownCourses == nullptr || labels.to_string_list() != shownCourses->labels) {
                return std::unexpected(CommandError{"failed", "the labels changed while the connectivity was computed", "compute it again"});
            }
            m_session.set_network(std::move(**computedNetwork));
            m_session.set_step("labels");
            return JSONValue(result);
        };
        return plan;
    });

    CommandEntry show;
    show.id = "analyze.morph.show";
    show.ui_hints = JSONObject{{"reveals", "brain"}};
    show.label = "Show the morphed or the subject's estimate";
    show.group = "Morph";
    show.description = "Shows the estimate morphed by analyze.morph.compute on the other subject's cortex (morphed) or the subject's own estimate (native).";
    show.kind = CommandKind::Command;
    show.params = analyze_object_schema(JSONObject{{"subject", analyze_enum_schema({"native", "morphed"}, "Which estimate to show.")}}, {"subject"});
    show.result = analyze_result_schema("{\"shown\": \"native\" or \"morphed\", \"subject\", \"peak\"}");
    show.effects = EffectConfigure;
    show.examples = {JSONObject{{"subject", "native"}}};
    show.handler = [this](const JSONObject& params) -> Outcome {
        if (m_session.morph_other_subject().empty()) {
            return std::unexpected(CommandError{"not_found", "no morph", "morph the estimate first (analyze.morph.compute)"});
        }
        const bool morphed = params["subject"].to_std_string() == "morphed";
        if (morphed != m_session.morph_shown()) {
            m_session.swap_morph();
            // Undo and redo swap back and forth
            const auto toggle = [this]() {
                m_session.swap_morph();
                m_application.session().set_dirty();
            };
            m_application.history().push(viz::UndoableChange{.command = "analyze.morph.show",
                                                             .label = morphed ? "Show the morphed estimate" : "Show the subject's estimate",
                                                             .undo = toggle,
                                                             .redo = toggle});
            m_application.session().set_dirty();
        }
        const std::optional<AnalyzePeak> top = m_session.peak();
        return JSONValue(
            JSONObject{{"shown", m_session.morph_shown() ? "morphed" : "native"}, {"subject", m_session.subject().name}, {"peak", top ? JSONValue(top->to_json()) : JSONValue(nullptr)}});
    };
    add(std::move(show));
}
