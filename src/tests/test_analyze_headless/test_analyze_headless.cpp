//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_analyze_headless.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_analyze --headless --control driven over the control channel as an agent drives it: the MNE sample
 *           data opened with analyze.sample.open, the dSPM of the 'Left Auditory' response with the MEG inverse
 *           operator and with the MEG and EEG inverse operator, each equal to mne.minimum_norm.apply_inverse (peak
 *           time, vertex, aparc label on the auditory cortex, position in MRI surface RAS, value), undo of a view
 *           command, ui.inspect, ui.screenshot (into MNE_CPP_FIGURE_DIR when it is set) and app.quit; the Anatomy step
 *           against MNE-Python; the Alignment step (analyze.coreg.*) against mne.coreg.Coregistration (MNE-Python 1.13,
 *           test_fwd_head_to_mri_fit/data/coreg_oracle.json): the fits, omission, undo, the saved -trans.fif and the views.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/raster_image.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/control_channel.h>
#include <mne/base/sha256.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/dsp/channel_interpolation.h>
#include <mne/dsp/filter/resample.h>
#include <mne/dsp/raw_processing.h>
#include <mne/dsp/raw_filter.h>
#include <mne/fwd/fwd.h>
#include <mne/fwd/surface/head_to_mri_fit.h>
#include <mne/inv/source_estimate.h>
#include <mne/io/bids/bids_channel.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/raw_reader.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

int g_failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): counted by CHECK

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

JSONDocument read_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

bool near(double a, double b, double tolerance)
{
    return std::abs(a - b) <= tolerance;
}

/** @return The instance of the application started as @p pid, waiting up to a minute for its file. */
std::optional<ApplicationInstance> instance_of(std::int64_t pid)
{
    for (int i = 0; i < 600 && process_running(pid); ++i) {
        for (const ApplicationInstance& instance : find_instances("mne_analyze")) {
            if (instance.pid == pid) {
                return instance;
            }
        }
        std::this_thread::sleep_for(100ms);
    }
    return std::nullopt;
}

/** @return The result of @p method, or an empty value after printing the error. */
JSONValue call(ControlClient& client, const std::string& method, const JSONObject& params = {}, std::chrono::milliseconds timeout = 300s)
{
    const CommandOutcome outcome = client.call(method, params, timeout);
    if (!outcome) {
        std::fprintf(stderr, "%s: %s (%s)\n", method.c_str(), outcome.error().message.c_str(), outcome.error().hint.c_str());
        ++g_failures;
        return JSONValue();
    }
    return *outcome;
}

/**
 * Compares a peak of analyze.* with the estimate @p want of the oracle, whose values were generated with MNE-Python
 * (mne.minimum_norm.apply_inverse); @p name says which in the output. With @p auditory the peak must also lie where the
 * N100 of the left auditory cortex lies.
 */
void check_peak(const std::string& name, const JSONValue& got, const JSONValue& want, bool auditory = true)
{
    const JSONValue& peak = want["peak"];
    const JSONArray position = got["position_mm"].to_array(JSONArray());
    std::printf("%s: MNE-CPP %s vertex %lld '%s' %.1f ms %.6g at (%.2f, %.2f, %.2f) mm; MNE-Python %s vertex %lld '%s' %.1f ms %.6g\n", name.c_str(),
                got["hemisphere"].to_std_string().c_str(), static_cast<long long>(got["vertex"].to_integer()), got["label"].to_std_string().c_str(),
                got["time"].to_double() * 1000.0, got["value"].to_double(), position.size() == 3 ? position.at(0).to_double() : 0.0,
                position.size() == 3 ? position.at(1).to_double() : 0.0, position.size() == 3 ? position.at(2).to_double() : 0.0, peak["hemi"].to_integer() == 0 ? "lh" : "rh",
                static_cast<long long>(peak["vertex"].to_integer()), peak["label"].to_std_string().c_str(), want["peak_time"].to_double() * 1000.0, peak["value"].to_double());
    CHECK(got["sample"].to_integer() == want["peak_sample"].to_integer());
    CHECK(near(got["time"].to_double(), want["peak_time"].to_double(), 1e-6));
    CHECK(got["hemisphere"].to_std_string() == (peak["hemi"].to_integer() == 0 ? "lh" : "rh"));
    CHECK(got["vertex"].to_integer() == peak["vertex"].to_integer());
    CHECK(got["label"].to_std_string() == peak["label"].to_std_string());
    CHECK(near(got["value"].to_double(), peak["value"].to_double(), 1e-4 * std::abs(peak["value"].to_double())));
    CHECK(position.size() == 3);
    for (std::size_t k = 0; k < 3 && position.size() == 3; ++k) {
        CHECK(near(position.at(k).to_double(), peak["position_mm"].to_array().at(k).to_double(), 0.01));
    }
    CHECK(got["frame"].to_std_string() == "MRI (surface RAS)");
    if (!auditory) {
        return;
    }
    // Where it lands: the auditory cortex of the left hemisphere about 100 ms after the tone
    CHECK(got["hemisphere"].to_std_string() == "lh");
    CHECK(got["label"].to_std_string() == "superiortemporal" || got["label"].to_std_string() == "transversetemporal");
    CHECK(got["time"].to_double() > 0.08 && got["time"].to_double() < 0.12);
}

/** @return The SHA-256 of integers as little-endian int32, in hex, as make_anatomy_oracle.py computes it. */
std::string sha(const std::vector<std::int32_t>& values)
{
    SHA256 hash;
    for (const std::int32_t value : values) {
        const auto bits = static_cast<std::uint32_t>(value);
        const std::array<std::byte, 4> bytes = {std::byte(bits & 0xFFU), std::byte((bits >> 8U) & 0xFFU), std::byte((bits >> 16U) & 0xFFU),
                                                std::byte((bits >> 24U) & 0xFFU)};
        hash.update(bytes);
    }
    std::string hex;
    for (const std::byte b : hash.digest()) {
        hex += std::format("{:02x}", std::to_integer<unsigned>(b));
    }
    return hex;
}

/** Runs a job of analyze.anatomy.* and @return its status once it ended. */
JSONValue run_job(ControlClient& client, const std::string& method, const JSONObject& params)
{
    const JSONValue started = call(client, method, params);
    const std::string job = started["job"].to_std_string();
    CHECK(!job.empty());
    const JSONValue status = call(client, "app.job", JSONObject{{"job", job}, {"wait_s", 600}}, 620s);
    std::printf("%s: %s in %.1f s\n", method.c_str(), status["state"].to_std_string().c_str(), status["seconds"].to_double());
    if (status["state"].to_std_string() == "failed") {
        std::fprintf(stderr, "%s failed: %s\n", method.c_str(), status["error"]["message"].to_std_string().c_str());
    }
    return status;
}

/** The Anatomy step driven over the control channel; the files it writes against MNE-Python (anatomy_oracle.json). */
void check_anatomy(ControlClient& client, const std::filesystem::path& dir, const std::filesystem::path& shots)
{
    const JSONDocument anatomy = read_json(ANATOMY_ORACLE_FILE);
    CHECK(call(client, "analyze.step", JSONObject{{"step", "anatomy"}})["available"].to_bool());
    const JSONValue status = call(client, "analyze.anatomy.status");
    CHECK(status["inputs"]["surf/lh.sphere"].to_bool() && status["inputs"]["bem/inner_skull.surf"].to_bool());

    // The oct6 source space with its patches, as mne.setup_source_space(add_dist="patch")
    const std::filesystem::path srcFile = dir / "sample-oct-6-src.fif";
    const JSONValue src = run_job(client, "analyze.anatomy.source_space", JSONObject{{"spacing", "oct6"}, {"file", utf8_from_path(srcFile)}});
    CHECK(src["state"].to_std_string() == "done" && src["result"]["hemispheres"].to_array(JSONArray()).size() == 2);
    // A file that exists is replaced only when asked
    CHECK(client.call("analyze.anatomy.source_space", JSONObject{{"file", utf8_from_path(srcFile)}}).error().code == "exists");
    const Expected<SourceSpaces> read = SourceSpaces::read(srcFile, false);
    const JSONValue wantSrc = anatomy["source_spaces"].to_array().at(0);
    CHECK(read && read->size() == 2);
    for (std::int32_t h = 0; read && h < 2; ++h) {
        const SourceSpaceHemisphere* hemi = read->hemisphereAt(h);
        const JSONValue want = wantSrc["hemispheres"].to_array().at(static_cast<std::size_t>(h));
        std::vector<std::int32_t> vertno;
        for (const VertexIndex v : hemi->vertno) {
            vertno.push_back(v.value());
        }
        std::vector<std::int32_t> wantVertno;
        const JSONArray wanted = want["vertno"].to_array();
        for (std::size_t i = 0; i < wanted.size(); ++i) {
            wantVertno.push_back(static_cast<std::int32_t>(wanted.at(i).to_integer()));
        }
        const Eigen::VectorXi nearest = hemi->nearestVertIdx();
        const bool sameNearest = sha(std::vector<std::int32_t>(nearest.data(), nearest.data() + nearest.size())) == want["nearest_sha256"].to_std_string();
        std::printf("source space %s: %d sources, MNE-Python %lld; vertno %s, nearest %s\n", h == 0 ? "lh" : "rh", hemi->nuse, static_cast<long long>(want["nuse"].to_integer()),
                    vertno == wantVertno ? "equal" : "DIFFER", sameNearest ? "equal" : "DIFFER");
        CHECK(vertno == wantVertno && sameNearest && hemi->coord_frame == 5);
        // The result names the sources by the SHA-256 of their vertex numbers, as the oracle does
        CHECK(src["result"]["hemispheres"].to_array(JSONArray()).at(static_cast<std::size_t>(h))["source_vertices_sha256"].to_std_string() == sha(wantVertno));
    }

    // The three-layer ico-4 BEM model and its solution, as mne.make_bem_model and mne.make_bem_solution
    const std::filesystem::path bemFile = dir / "sample-5120-5120-5120-bem.fif";
    const JSONValue model = run_job(client, "analyze.anatomy.bem_model", JSONObject{{"file", utf8_from_path(bemFile)}});
    CHECK(model["state"].to_std_string() == "done" && model["result"]["surfaces"].to_array(JSONArray()).size() == 3);
    const JSONValue solved = run_job(client, "analyze.anatomy.bem_solution", JSONObject{{"file", utf8_from_path(dir / "sample-5120-5120-5120-bem-sol.fif")}});
    CHECK(solved["state"].to_std_string() == "done" && solved["result"]["unknowns"].to_integer() == 7686);
    const double wantNorm = anatomy["bem"].to_array().at(1)["solution"]["frobenius"].to_double();
    CHECK(near(solved["result"]["solution_norm"].to_double(), wantNorm, 1e-4 * wantNorm));
    std::unique_ptr<ConductorModel> conductor = ConductorModel::fwd_bem_load_three_layer_surfaces(dir / "sample-5120-5120-5120-bem-sol.fif");
    CHECK(conductor && conductor->fwd_bem_load_solution(dir / "sample-5120-5120-5120-bem-sol.fif", FWD_BEM_UNKNOWN) == 1);
    const JSONValue wantSol = anatomy["bem"].to_array().at(1)["solution"];
    if (conductor && conductor->solution.rows() == wantSol["nsol"].to_integer()) {
        double worst = 0.0;
        const JSONArray entries = wantSol["entries"].to_array();
        for (std::size_t e = 0; e < entries.size(); ++e) {
            const JSONArray entry = entries.at(e).to_array();
            worst = std::max(worst, std::abs(conductor->solution(entry.at(0).to_integer(), entry.at(1).to_integer()) - entry.at(2).to_double()));
        }
        std::printf("BEM solution: Frobenius %.7g, MNE-Python %.7g; largest entry difference %.2g\n", conductor->solution.cast<double>().norm(),
                    wantSol["frobenius"].to_double(), worst);
        CHECK(near(conductor->solution.cast<double>().norm(), wantSol["frobenius"].to_double(), 1e-4 * wantSol["frobenius"].to_double()) && worst < 1e-4);
    } else {
        CHECK(false);
    }

    // The dense head surface, as mne make_scalp_surfaces
    const JSONValue head = run_job(client, "analyze.anatomy.head", JSONObject{{"file", utf8_from_path(dir / "sample-head-dense.fif")}});
    CHECK(head["state"].to_std_string() == "done" && head["result"]["vertices"].to_integer() == anatomy["head"]["np"].to_integer());

    // A job cancelled at once ends cancelled, and its result is not applied
    const JSONValue again = call(client, "analyze.anatomy.source_space", JSONObject{{"spacing", "ico5"}, {"file", utf8_from_path(dir / "ico5-src.fif")}});
    const CommandOutcome cancelled = client.call("app.cancel", JSONObject{{"job", again["job"].to_std_string()}});
    const JSONValue ended = call(client, "app.job", JSONObject{{"job", again["job"].to_std_string()}, {"wait_s", 120}}, 130s);
    CHECK(!cancelled || ended["state"].to_std_string() == "cancelled");

    // Without FreeSurfer the FreeSurfer steps say why they do not run
    const CommandOutcome watershed = client.call("analyze.anatomy.watershed", JSONObject{});
    CHECK(watershed || watershed.error().code == "unavailable");

    // The step as the window shows it: the sources on the white matter, the BEM on the MRI
    CHECK(!call(client, "analyze.view.crosshair", JSONObject{{"x", -42.7}, {"y", -20.7}, {"z", 29.9}}).is_null());
    const std::filesystem::path shot = shots / "mne_analyze_headless_anatomy.png";
    CHECK(call(client, "ui.screenshot", JSONObject{{"width", 1600}, {"height", 1000}, {"file", utf8_from_path(shot)}})["width"].to_integer() == 1600);
    const std::filesystem::path mri = shots / "mne_analyze_headless_anatomy_mri.png";
    CHECK(call(client, "ui.screenshot", JSONObject{{"tile", "mri"}, {"width", 900}, {"height", 360}, {"file", utf8_from_path(mri)}})["width"].to_integer() == 900);
    std::printf("wrote %s and %s\n", utf8_from_path(shot).c_str(), utf8_from_path(mri).c_str());
    const JSONValue inspected = call(client, "ui.inspect");
    CHECK(inspected["state"]["step"].to_std_string() == "anatomy");
}

/** @return The 4 x 4 matrix of rows of JSON numbers. */
Eigen::Matrix4d matrix_of(const JSONValue& value)
{
    Eigen::Matrix4d m = Eigen::Matrix4d::Zero();
    const JSONArray rows = value.to_array(JSONArray());
    for (std::size_t r = 0; r < 4 && r < rows.size(); ++r) {
        const JSONArray row = rows.at(r).to_array(JSONArray());
        for (std::size_t c = 0; c < 4 && c < row.size(); ++c) {
            m(static_cast<Eigen::Index>(r), static_cast<Eigen::Index>(c)) = row.at(c).to_double();
        }
    }
    return m;
}

/** Compares the coregistration's transform and distances with a stage of coreg_oracle.json. */
void check_coreg_stage(const JSONValue& status, const JSONValue& want, const char* name)
{
    const double transform = (matrix_of(status["head_to_mri"]) - matrix_of(want["head_mri_t"])).cwiseAbs().maxCoeff();
    const JSONValue got = status["distances_mm"];
    const JSONValue expected = want["distances_mm"];
    std::printf("%-14s |dT| %.1e, distances mean %.4f median %.4f max %.4f mm (MNE-Python %.4f %.4f %.4f)\n", name, transform, got["mean"].to_double(), got["median"].to_double(),
                got["max"].to_double(), expected["mean"].to_double(), expected["median"].to_double(), expected["max"].to_double());
    CHECK(transform < 1e-8);
    CHECK(got["n"].to_integer() == expected["n"].to_integer());
    for (const char* stat : {"mean", "median", "max"}) {
        CHECK(near(got[stat].to_double(), expected[stat].to_double(), 1e-6));
    }
}

/** The Alignment step driven over the control channel against MNE-Python's mne.coreg.Coregistration (coreg_oracle.json). */
void check_coreg(ControlClient& client, const std::filesystem::path& sample, const std::filesystem::path& dir, const std::filesystem::path& shots)
{
    const JSONDocument coreg = read_json(COREG_ORACLE_FILE);
    const JSONValue stages = coreg["stages"];
    const JSONValue loaded = call(client, "analyze.coreg.digitization", JSONObject{{"file", utf8_from_path(sample / "MEG" / "sample" / "sample_audvis_raw.fif")}});
    CHECK(loaded["points"]["hsp"].to_integer() == coreg["points"]["hsp"].to_integer());
    CHECK(loaded["points"]["eeg"].to_integer() == coreg["points"]["eeg"].to_integer() && loaded["points"]["hpi"].to_integer() == coreg["points"]["hpi"].to_integer());
    CHECK(loaded["scalp_vertices"].to_integer() == coreg["scalp_vertices"].to_integer() && loaded["fiducials_source"].to_std_string() == "estimated");
    JSONValue status = call(client, "analyze.coreg.status");
    for (const char* name : {"lpa", "nasion", "rpa"}) {
        for (std::size_t c = 0; c < 3; ++c) {
            CHECK(near(status["mri_fiducials_mm"][name].to_array(JSONArray()).at(c).to_double(), coreg["mri_fiducials_mm"][name].to_array(JSONArray()).at(c).to_double(), 1e-6));
        }
    }
    check_coreg_stage(status, stages["start"], "start");
    CHECK(call(client, "analyze.status")["head_to_mri"].to_std_string() == "coregistration");

    // fit_fiducials(), fit_icp(nasion_weight=2) as a job, omit_head_shape_points(5 mm), fit_icp again
    CHECK(!call(client, "analyze.coreg.fit_fiducials").is_null());
    check_coreg_stage(call(client, "analyze.coreg.status"), stages["fit_fiducials"], "fit_fiducials");
    JSONValue fitted = run_job(client, "analyze.coreg.fit_icp", JSONObject{{"nasion_weight", 2.0}});
    CHECK(fitted["state"].to_std_string() == "done" && fitted["result"]["iterations"].to_integer() == stages["fit_icp"]["iterations"].to_integer());
    check_coreg_stage(fitted["result"], stages["fit_icp"], "fit_icp");
    const JSONValue omitted = call(client, "analyze.coreg.omit", JSONObject{{"distance", 5.0}});
    CHECK(omitted["omitted"].to_integer() == coreg["omit"]["omitted"].to_integer());
    check_coreg_stage(call(client, "analyze.coreg.status"), stages["omit"], "omit");
    fitted = run_job(client, "analyze.coreg.fit_icp", JSONObject{{"nasion_weight", 2.0}});
    CHECK(fitted["state"].to_std_string() == "done" && fitted["result"]["iterations"].to_integer() == stages["refit_icp"]["iterations"].to_integer());
    check_coreg_stage(fitted["result"], stages["refit_icp"], "refit_icp");
    status = call(client, "analyze.coreg.status");
    for (const char* name : {"lpa", "nasion", "rpa"}) {
        for (std::size_t c = 0; c < 3; ++c) {
            CHECK(near(status["fiducials_in_mri_mm"][name].to_array(JSONArray()).at(c).to_double(),
                       stages["refit_icp"]["fiducials_in_mri_mm"][name].to_array(JSONArray()).at(c).to_double(), 1e-6));
        }
    }

    // Undo takes the second fit back, redo makes it again; a nudge moves the translation by its millimetres
    CHECK(!call(client, "edit.undo").is_null());
    check_coreg_stage(call(client, "analyze.coreg.status"), stages["omit"], "undo");
    CHECK(!call(client, "edit.redo").is_null());
    check_coreg_stage(call(client, "analyze.coreg.status"), stages["refit_icp"], "redo");
    const double z = status["parameters"]["translation_mm"].to_array(JSONArray()).at(2).to_double();
    const JSONValue nudged = call(client, "analyze.coreg.nudge", JSONObject{{"dz", 1.0}});
    CHECK(near(nudged["parameters"]["translation_mm"].to_array(JSONArray()).at(2).to_double(), z + 1.0, 1e-9));
    CHECK(!call(client, "edit.undo").is_null());

    // The shipped transform, as far from the fit as MNE-Python's is
    const JSONValue shipped = call(client, "analyze.coreg.trans", JSONObject{{"file", utf8_from_path(sample / "MEG" / "sample" / "sample_audvis_raw-trans.fif")}});
    for (const char* stat : {"mean", "median", "max"}) {
        CHECK(near(shipped["distances_mm"][stat].to_double(), coreg["shipped"]["distances_mm"][stat].to_double(), 1e-4));
    }
    CHECK(!call(client, "edit.undo").is_null());

    // The transform and the MRI fiducials written and read back
    const std::filesystem::path transFile = dir / "sample-trans.fif";
    const JSONValue saved = call(client, "analyze.coreg.save", JSONObject{{"file", utf8_from_path(transFile)}});
    CHECK(!saved["id"].to_std_string().empty());
    const Expected<Transform> written = read_trans(transFile, FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    CHECK(written.has_value() && (written->trans.cast<double>() - matrix_of(stages["refit_icp"]["head_mri_t"])).cwiseAbs().maxCoeff() < 1e-6);
    CHECK(client.call("analyze.coreg.save", JSONObject{{"file", utf8_from_path(transFile)}}).error().code == "exists");
    const std::filesystem::path fiducialsFile = dir / "sample-fiducials.fif";
    CHECK(!call(client, "analyze.coreg.fiducials.save", JSONObject{{"file", utf8_from_path(fiducialsFile)}}).is_null());
    const Expected<Eigen::Matrix3d> fiducials = read_mri_fiducials(fiducialsFile);
    CHECK(fiducials.has_value() && near(fiducials->row(1).x() * 1000.0, coreg["mri_fiducials_mm"]["nasion"].to_array(JSONArray()).at(0).to_double(), 1e-3));
    // A picked fiducial, undone
    CHECK(call(client, "analyze.coreg.fiducial", JSONObject{{"fiducial", "nasion"}, {"x", -0.4}, {"y", 92.5}, {"z", 35.5}})["fiducial"].to_std_string() == "nasion");
    CHECK(call(client, "analyze.coreg.status")["fiducials_source"].to_std_string() == "picked");
    CHECK(!call(client, "edit.undo").is_null());

    // The views: every point and fiducial in the brain, points near the planes of the MRI
    CHECK(!call(client, "analyze.view.crosshair", JSONObject{{"x", 7.2}, {"y", 95.2}, {"z", 14.6}}).is_null());
    const JSONValue inspected = call(client, "ui.inspect");
    CHECK(inspected["state"]["step"].to_std_string() == "alignment" && inspected["state"]["side_panel"].to_std_string() == "alignment");
    const std::int64_t points = coreg["points"]["hsp"].to_integer() + 3 + coreg["points"]["eeg"].to_integer() + coreg["points"]["hpi"].to_integer();
    CHECK(inspected["state"]["brain"]["coreg_markers"].to_integer() == points + 3);
    CHECK(inspected["state"]["mri"]["points"].to_integer() > 0);
    const std::filesystem::path shot = shots / "mne_analyze_headless_alignment.png";
    CHECK(call(client, "ui.screenshot", JSONObject{{"width", 1600}, {"height", 1000}, {"file", utf8_from_path(shot)}})["width"].to_integer() == 1600);
    const std::filesystem::path brain = shots / "mne_analyze_headless_alignment_brain.png";
    CHECK(call(client, "ui.screenshot", JSONObject{{"tile", "brain"}, {"width", 900}, {"height", 700}, {"file", utf8_from_path(brain)}})["width"].to_integer() == 900);
    std::printf("wrote %s and %s\n", utf8_from_path(shot).c_str(), utf8_from_path(brain).c_str());
}


/** @return The pixels of a screenshot in the colours of the hot colour map of an estimate: red to orange, not grey. */
int estimate_pixels(const std::filesystem::path& png)
{
    const Expected<RasterImage> image = RasterImage::load_png(png);
    int count = 0;
    for (int y = 0; image && y < image->height(); ++y) {
        for (int x = 0; x < image->width(); ++x) {
            const RGB c = image->pixel(x, y);
            count += c.r > 150 && c.g < 0.8 * c.r && c.b < 0.5 * c.r ? 1 : 0;
        }
    }
    return count;
}

/** @return The numbers of a JSON array. */
std::vector<double> doubles_of(const JSONValue& value)
{
    std::vector<double> out;
    for (const JSONValue& entry : value.to_array(JSONArray())) {
        out.push_back(entry.to_double());
    }
    return out;
}

/** Compares a covariance file with one of the oracle, by channel name: the diagonal and the rows of a few channels. */
void check_covariance(const char* name, const std::filesystem::path& file, const JSONValue& want)
{
    const Expected<Covariance> cov = read_cov(file);
    CHECK(cov.has_value());
    if (!cov) {
        return;
    }
    const JSONArray channels = want["channels"].to_array();
    const std::vector<double> diag = doubles_of(want["diag"]);
    CHECK(cov->names.size() == channels.size() && cov->nfree == want["nfree"].to_integer());
    double worst = 0.0;
    for (std::size_t c = 0; c < channels.size() && c < cov->names.size(); ++c) {
        CHECK(cov->names[c] == channels.at(c).to_std_string());
        worst = std::max(worst, std::abs(cov->data(static_cast<Eigen::Index>(c), static_cast<Eigen::Index>(c)) - diag[c]) / std::abs(diag[c]));
    }
    double worstRow = 0.0;
    for (const auto& [channel, row] : want["rows"].to_object(JSONObject())) {
        const auto found = std::ranges::find(cov->names, channel);
        const std::vector<double> values = doubles_of(row);
        if (found == cov->names.end() || values.size() != cov->names.size()) {
            CHECK(false);
            continue;
        }
        const Eigen::Index r = std::distance(cov->names.begin(), found);
        const Eigen::VectorXd reference = Eigen::Map<const Eigen::VectorXd>(values.data(), std::ssize(values));
        worstRow = std::max(worstRow, (cov->data.row(r).transpose() - reference).cwiseAbs().maxCoeff() / reference.cwiseAbs().maxCoeff());
    }
    std::printf("%s: %zu channels, nfree %d (MNE-Python %lld); diagonal worst relative %.1e, rows %.1e\n", name, cov->names.size(), cov->nfree,
                static_cast<long long>(want["nfree"].to_integer()), worst, worstRow);
    CHECK(worst < 1e-6 && worstRow < 1e-6);
}

/**
 * The covariance estimators of the tutorial and the evoked response from the epochs of the raw data over the control
 * channel, against MNE-Python (covariance_oracle.json of test_stats_covariance_estimation, generated with
 * mne.compute_covariance(method=["shrunk", "empirical"]) and epochs.average().pick("meg")).
 */
void check_estimators(ControlClient& client, const std::filesystem::path& sample, const std::filesystem::path& dir)
{
    const JSONDocument oracle = read_json(COVARIANCE_ORACLE_FILE);
    const std::string raw = utf8_from_path(sample / "MEG" / "sample" / "sample_audvis_filt-0-40_raw.fif");

    // The tutorial's covariance: MEG, the left-ear tones, ["shrunk", "empirical"], kept as estimated (no regularisation)
    const JSONValue covariance = run_job(client, "analyze.covariance.compute",
                                         JSONObject{{"measurement", raw},
                                                    {"events", JSONArray{1}},
                                                    {"channels", "meg"},
                                                    {"method", JSONArray{"shrunk", "empirical"}},
                                                    {"file", utf8_from_path(dir / "tutorial-cov.fif")}});
    CHECK(covariance["state"].to_std_string() == "done");
    const JSONValue result = covariance["result"];
    const JSONArray want = oracle["cases"]["tutorial"]["estimates"].to_array();
    const JSONArray estimators = result["estimators"].to_array(JSONArray());
    std::printf("covariance estimators: %s %.4f, %s %.4f (MNE-Python %s %.4f, %s %.4f)\n", result["method"].to_std_string().c_str(), result["loglik"].to_double(),
                estimators.size() > 1 ? estimators.at(1)["method"].to_std_string().c_str() : "", estimators.size() > 1 ? estimators.at(1)["loglik"].to_double() : 0.0,
                want.at(0)["method"].to_std_string().c_str(), want.at(0)["loglik"].to_double(), want.at(1)["method"].to_std_string().c_str(), want.at(1)["loglik"].to_double());
    CHECK(result["epochs"].to_integer() == oracle["cases"]["tutorial"]["epochs"].to_integer());
    CHECK(result["channels"].to_integer() == want.at(0)["channels"].to_integer() && result["eeg"].to_integer() == 0);
    CHECK(result["method"].to_std_string() == want.at(0)["method"].to_std_string());
    CHECK(result["regularized"].is_bool() && !result["regularized"].to_bool());
    CHECK(result["rank"]["meg"].to_integer() == 302);
    CHECK(estimators.size() == 2);
    for (std::size_t e = 0; e < estimators.size() && e < want.size(); ++e) {
        CHECK(estimators.at(e)["method"].to_std_string() == want.at(e)["method"].to_std_string());
        CHECK(near(estimators.at(e)["loglik"].to_double(), want.at(e)["loglik"].to_double(), 0.01 * std::abs(want.at(e)["loglik"].to_double())));
    }
    CHECK(estimators.at(0)["shrinkage"]["mag"].is_number() && estimators.at(0)["shrinkage"]["grad"].is_number());

    // pca needs rank "full"; an unknown method is refused
    const CommandOutcome pca = client.call("analyze.covariance.compute", JSONObject{{"measurement", raw}, {"method", JSONArray{"pca"}}}, 60s);
    CHECK(!pca && pca.error().code == "invalid_params");
    const CommandOutcome unknown = client.call("analyze.covariance.compute", JSONObject{{"measurement", raw}, {"method", "best"}, {"rank", "full"}}, 60s);
    CHECK(!unknown && unknown.error().code == "invalid_params");
    const CommandOutcome rank = client.call("analyze.covariance.compute", JSONObject{{"measurement", raw}, {"rank", "half"}}, 60s);
    CHECK(!rank && rank.error().code == "invalid_params");

    // An event that never occurs leaves no epoch to average
    const JSONValue none = run_job(client, "analyze.evoked.average", JSONObject{{"measurement", raw}, {"events", JSONArray{999}}, {"file", utf8_from_path(dir / "none-ave.fif")}});
    CHECK(none["state"].to_std_string() == "failed" && none["error"]["code"].to_std_string() == "not_found");

    // The evoked response of the tutorial: epochs.average().pick("meg")
    const std::filesystem::path aveFile = dir / "tutorial-ave.fif";
    const JSONValue average = run_job(client, "analyze.evoked.average",
                                      JSONObject{{"measurement", raw}, {"events", JSONArray{1}}, {"channels", "meg"}, {"comment", "aud_l"}, {"file", utf8_from_path(aveFile)}});
    CHECK(average["state"].to_std_string() == "done");
    const JSONValue& wantEvoked = oracle["evoked"];
    CHECK(average["result"]["nave"].to_integer() == wantEvoked["nave"].to_integer());
    CHECK(average["result"]["channels"]["meg"].to_integer() == wantEvoked["channels"].to_integer() && average["result"]["channels"]["eeg"].to_integer() == 0);
    CHECK(average["result"]["samples"].to_integer() == wantEvoked["samples"].to_integer());
    const Expected<Evoked> evoked = read_evoked(aveFile, 0);
    CHECK(evoked.has_value());
    if (evoked) {
        CHECK(evoked->comment == wantEvoked["comment"].to_std_string());
        CHECK(evoked->nave == wantEvoked["nave"].to_integer());
        const std::vector<double> rms = doubles_of(wantEvoked["rms"]);
        const std::vector<double> gfp = doubles_of(wantEvoked["gfp"]);
        double worst = 0.0;
        for (Eigen::Index r = 0; r < evoked->data.rows() && static_cast<std::size_t>(r) < rms.size(); ++r) {
            worst = std::max(worst, std::abs(std::sqrt(evoked->data.row(r).squaredNorm() / static_cast<double>(evoked->data.cols())) - rms[static_cast<std::size_t>(r)]) / rms[static_cast<std::size_t>(r)]);
        }
        for (Eigen::Index t = 0; t < evoked->data.cols() && static_cast<std::size_t>(t) < gfp.size(); ++t) {
            worst = std::max(worst, std::abs(std::sqrt(evoked->data.col(t).squaredNorm() / static_cast<double>(evoked->data.rows())) - gfp[static_cast<std::size_t>(t)]) / gfp[static_cast<std::size_t>(t)]);
        }
        std::printf("evoked from the epochs: %lld channels x %lld samples, nave %d, RMS per channel and time to %.1e of MNE-Python's\n", static_cast<long long>(evoked->data.rows()),
                    static_cast<long long>(evoked->data.cols()), evoked->nave, worst);
        CHECK(static_cast<std::size_t>(evoked->data.rows()) == rms.size() && static_cast<std::size_t>(evoked->data.cols()) == gfp.size());
        CHECK(worst < 1e-5);
    }
}

/** The Forward, Covariance, Inverse, Results, Labels and Morph steps over the control channel against MNE-Python (cookbook_oracle.json). */
void check_cookbook(ControlClient& client, const std::filesystem::path& sample, const std::filesystem::path& dir, const std::filesystem::path& shots)
{
    const JSONDocument cookbook = read_json(COOKBOOK_ORACLE_FILE);
    const JSONDocument forwardOracle = read_json(FORWARD_ORACLE_FILE);
    const std::filesystem::path meg = sample / "MEG" / "sample";
    const std::filesystem::path bem = sample / "subjects" / "sample" / "bem";

    // The head to MRI transform of the tutorial
    CHECK(!call(client, "analyze.coreg.trans", JSONObject{{"file", utf8_from_path(meg / "sample_audvis_raw-trans.fif")}}).is_null());

    // Forward: as mne.make_forward_solution(raw.info, trans, src, bem, meg=True, eeg=True, mindist=5.0)
    CHECK(call(client, "analyze.step", JSONObject{{"step", "forward"}})["available"].to_bool());
    const std::filesystem::path fwdFile = dir / "sample_audvis-meg-eeg-oct-6-fwd.fif";
    const JSONValue forward = run_job(client, "analyze.forward.compute",
                                      JSONObject{{"source_space", utf8_from_path(bem / "sample-oct-6-src.fif")},
                                                 {"bem_solution", utf8_from_path(bem / "sample-5120-5120-5120-bem-sol.fif")},
                                                 {"measurement", utf8_from_path(meg / "sample_audvis_raw.fif")},
                                                 {"file", utf8_from_path(fwdFile)}});
    CHECK(forward["state"].to_std_string() == "done");
    const JSONValue fwdResult = forward["result"];
    CHECK(fwdResult["channels"]["meg"].to_integer() == forwardOracle["nmeg"].to_integer() && fwdResult["channels"]["eeg"].to_integer() == forwardOracle["neeg"].to_integer());
    for (std::size_t h = 0; h < 2; ++h) {
        CHECK(fwdResult["sources"].to_array(JSONArray()).at(h).to_integer() == forwardOracle["nsource"].to_array().at(h).to_integer());
        CHECK(fwdResult["omitted"].to_array(JSONArray()).at(h).to_integer() == static_cast<std::int64_t>(forwardOracle["excluded"].to_array().at(h).to_array().size()));
    }
    const Expected<Forward> fwd = Forward::read(fwdFile);
    CHECK(fwd.has_value());
    if (fwd) {
        double worst = 0.0;
        const auto nmeg = static_cast<Eigen::Index>(forwardOracle["nmeg"].to_integer());
        for (const JSONValue& column : forwardOracle["columns"].to_array()) {
            const auto source = static_cast<Eigen::Index>(column["source"].to_integer());
            for (std::size_t k = 0; k < 3; ++k) {
                const std::vector<double> values = doubles_of(column["gain"].to_array().at(k));
                const Eigen::VectorXd reference = Eigen::Map<const Eigen::VectorXd>(values.data(), std::ssize(values));
                const Eigen::VectorXd got = fwd->sol.data.col(3 * source + static_cast<Eigen::Index>(k));
                if (got.size() != reference.size()) {
                    CHECK(false);
                    continue;
                }
                worst = std::max(worst, (got.head(nmeg) - reference.head(nmeg)).cwiseAbs().maxCoeff() / reference.head(nmeg).cwiseAbs().maxCoeff());
                worst = std::max(worst, (got.tail(got.size() - nmeg) - reference.tail(got.size() - nmeg)).cwiseAbs().maxCoeff() / reference.tail(got.size() - nmeg).cwiseAbs().maxCoeff());
            }
        }
        std::printf("forward step: %lld x %lld gain, columns of %zu sources to %.1e of the largest entry of MNE-Python's\n", static_cast<long long>(fwd->sol.data.rows()),
                    static_cast<long long>(fwd->sol.data.cols()), forwardOracle["columns"].to_array().size(), worst);
        CHECK(worst < 2e-5);
        // The norms of the MEG and of the EEG gain the result gives are those of the file
        const double megNorm = fwd->sol.data.topRows(nmeg).norm();
        const double eegNorm = fwd->sol.data.bottomRows(fwd->sol.data.rows() - nmeg).norm();
        CHECK(near(fwdResult["gain_norm"]["meg"].to_double(), megNorm, 1e-6 * megNorm) && near(fwdResult["gain_norm"]["eeg"].to_double(), eegNorm, 1e-6 * eegNorm));
    }

    // Covariance: the pre-stimulus part of the epochs of events 1 to 4, regularised; the empty-room recording
    const std::filesystem::path covFile = dir / "sample_audvis-cov.fif";
    const JSONValue covariance = run_job(client, "analyze.covariance.compute",
                                         JSONObject{{"measurement", utf8_from_path(meg / "sample_audvis_raw.fif")}, {"events", JSONArray{1, 2, 3, 4}}, {"file", utf8_from_path(covFile)}});
    CHECK(covariance["state"].to_std_string() == "done" && covariance["result"]["epochs"].to_integer() == cookbook["covariance"]["epochs"].to_integer());
    check_covariance("covariance step (epochs, regularised)", covFile, cookbook["covariance_regularized"]);
    // The mean noise variance per channel type: magnetometers end in 1, the gradiometers in 2 and 3
    std::map<std::string, std::pair<double, int>> variances;
    const JSONArray covChannels = cookbook["covariance_regularized"]["channels"].to_array();
    const std::vector<double> covDiag = doubles_of(cookbook["covariance_regularized"]["diag"]);
    for (std::size_t c = 0; c < covChannels.size() && c < covDiag.size(); ++c) {
        const std::string channel = covChannels.at(c).to_std_string();
        const std::string type = channel.starts_with("EEG") ? "eeg" : (channel.ends_with("1") ? "mag" : "grad");
        variances[type].first += covDiag[c];
        variances[type].second += 1;
    }
    for (const auto& [type, sum] : variances) {
        const double mean = sum.first / sum.second;
        CHECK(near(covariance["result"]["diagonal_mean"][type].to_double(), mean, 1e-6 * mean));
    }
    const std::filesystem::path ermFile = dir / "ernoise-cov.fif";
    const JSONValue emptyRoom = run_job(client, "analyze.covariance.compute",
                                        JSONObject{{"measurement", utf8_from_path(meg / "ernoise_raw.fif")},
                                                   {"source", "raw"},
                                                   {"regularize", false},
                                                   {"reject", JSONObject{{"grad", 4000e-13}, {"mag", 4e-12}}},
                                                   {"file", utf8_from_path(ermFile)}});
    CHECK(emptyRoom["state"].to_std_string() == "done");
    check_covariance("covariance step (empty room)", ermFile, cookbook["covariance_empty_room"]);

    // Inverse: fixed, then loose 0.2 with depth 0.8, for the channels of the evoked responses
    const auto check_operator = [](const char* name, const JSONValue& got, const JSONValue& want) {
        const std::vector<double> sing = doubles_of(got["singular_values"]);
        const std::vector<double> wanted = doubles_of(want["sing"]);
        double worst = 0.0;
        for (std::size_t i = 0; i < sing.size() && i < wanted.size(); ++i) {
            worst = std::max(worst, std::abs(sing[i] - wanted[i]) / wanted[i]);
        }
        std::printf("%s: %lld channels, %lld sources, largest singular values to %.1e of MNE-Python's\n", name, static_cast<long long>(got["channels"].to_integer()),
                    static_cast<long long>(got["sources"].to_integer()), worst);
        CHECK(got["channels"].to_integer() == want["nchan"].to_integer() && got["sources"].to_integer() == want["nsource"].to_integer());
        CHECK(sing.size() == 5 && worst < 1e-5);
    };
    const JSONValue fixedOperator = run_job(client, "analyze.inverse.make",
                                            JSONObject{{"forward", utf8_from_path(fwdFile)},
                                                       {"covariance", utf8_from_path(covFile)},
                                                       {"measurement", utf8_from_path(meg / "sample_audvis-ave.fif")},
                                                       {"fixed", true}});
    CHECK(fixedOperator["state"].to_std_string() == "done");
    check_operator("inverse step (fixed)", fixedOperator["result"], cookbook["inverse_fixed"]);
    const JSONValue fixedApplied = call(client, "analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}, {"condition", 0}});
    check_peak("dSPM, fixed operator", fixedApplied["peak"], cookbook["estimates"]["dSPM_fixed_0"]);
    const JSONValue looseOperator = run_job(client, "analyze.inverse.make",
                                            JSONObject{{"forward", utf8_from_path(fwdFile)},
                                                       {"covariance", utf8_from_path(covFile)},
                                                       {"measurement", utf8_from_path(meg / "sample_audvis-ave.fif")}});
    CHECK(looseOperator["state"].to_std_string() == "done");
    check_operator("inverse step (loose 0.2, depth 0.8)", looseOperator["result"], cookbook["inverse"]);

    // Results: every method on both auditory conditions; the dSPM peaks where the N100 is
    for (const int condition : {0, 1}) {
        for (const char* method : {"MNE", "dSPM", "sLORETA", "eLORETA"}) {
            const JSONValue applied = call(client, "analyze.results.apply_inverse", JSONObject{{"method", method}, {"condition", condition}});
            CHECK(applied["sources"].to_integer() == cookbook["inverse"]["nsource"].to_integer());
            check_peak(std::format("{} of condition {}", method, condition), applied["peak"], cookbook["estimates"][std::format("{}_{}", method, condition)],
                       std::string(method) == "dSPM" && condition == 0);
        }
    }
    const JSONValue dspm = call(client, "analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}, {"condition", 0}});
    check_peak("dSPM of the cookbook", dspm["peak"], cookbook["estimates"]["dSPM_0"]);
    CHECK(!call(client, "analyze.view.surface", JSONObject{{"surface", "inflated"}}).is_null());
    const std::filesystem::path peakShot = shots / "mne_analyze_headless_cookbook_dspm.png";
    CHECK(call(client, "ui.screenshot", JSONObject{{"tile", "brain"}, {"width", 900}, {"height", 700}, {"file", utf8_from_path(peakShot)}})["width"].to_integer() == 900);

    // Labels: the signed dSPM in four aparc labels, every mode, against mne.extract_label_time_course
    CHECK(call(client, "analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}, {"condition", 0}, {"pick_ori", "normal"}})["pick_ori"].to_std_string() == "normal");
    const JSONValue names = call(client, "analyze.labels.list");
    CHECK(names["labels"].to_array(JSONArray()).size() == 68);
    const JSONArray wantedLabels = cookbook["labels"]["names"].to_array();
    const JSONValue courses = call(client, "analyze.labels.time_courses", JSONObject{{"labels", wantedLabels}, {"modes", JSONArray{"mean", "mean_flip", "pca_flip", "max"}}});
    const JSONArray got = courses["courses"].to_array(JSONArray());
    CHECK(got.size() == 16);
    for (const JSONValue& course : got) {
        const std::vector<double> want = doubles_of(cookbook["labels"]["courses"][course["mode"].to_std_string()][course["label"].to_std_string()]);
        // The peak from 0 s of MNE-Python's time course
        const auto first = static_cast<std::size_t>(cookbook["labels"]["first_sample"].to_integer());
        std::size_t at = first;
        for (std::size_t k = first; k < want.size(); ++k) {
            at = std::abs(want[k]) > std::abs(want[at]) ? k : at;
        }
        std::printf("label %-22s %-9s peak %.1f ms %.5f (MNE-Python sample %zu %.5f)\n", course["label"].to_std_string().c_str(), course["mode"].to_std_string().c_str(),
                    1000.0 * course["peak_time"].to_double(), course["peak_value"].to_double(), at, want.empty() ? 0.0 : want[at]);
        CHECK(static_cast<std::size_t>(course["peak_sample"].to_integer()) == at);
        CHECK(!want.empty() && std::abs(course["peak_value"].to_double() - want[at]) < 1e-5 * std::max(1.0, std::abs(want[at])));
    }
    CHECK(!call(client, "edit.undo").is_null());
    CHECK(!call(client, "analyze.status")["labels"].is_object());
    CHECK(!call(client, "edit.redo").is_null());
    CHECK(call(client, "analyze.status")["labels"]["courses"].to_array(JSONArray()).size() == 16);
    const std::filesystem::path labelShot = shots / "mne_analyze_headless_labels.png";
    CHECK(call(client, "ui.screenshot", JSONObject{{"tile", "labels"}, {"width", 900}, {"height", 520}, {"file", utf8_from_path(labelShot)}})["width"].to_integer() == 900);

    // Morph: the dSPM to fsaverage, as mne.compute_source_morph(spacing=5, smooth=None).apply(stc)
    CHECK(!call(client, "analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}, {"condition", 0}}).is_null());
    const std::filesystem::path morphBase = dir / "sample_audvis-dspm-left_auditory-fsaverage";
    const JSONValue morphed = run_job(client, "analyze.morph.compute", JSONObject{{"file", utf8_from_path(morphBase)}});
    CHECK(morphed["state"].to_std_string() == "done");
    const JSONValue wantMorph = cookbook["morph"];
    const JSONValue morphPeak = morphed["result"]["peak"];
    const JSONValue wantPeak = wantMorph["peak"];
    const JSONArray position = morphPeak["position_mm"].to_array(JSONArray());
    std::printf("morph step: fsaverage %s vertex %lld '%s' %.1f ms dSPM %.4f at (%.2f, %.2f, %.2f) mm; MNE-Python %s vertex %lld '%s' %.1f ms %.4f\n",
                morphPeak["hemisphere"].to_std_string().c_str(), static_cast<long long>(morphPeak["vertex"].to_integer()), morphPeak["label"].to_std_string().c_str(),
                1000.0 * morphPeak["time"].to_double(), morphPeak["value"].to_double(), position.size() == 3 ? position.at(0).to_double() : 0.0,
                position.size() == 3 ? position.at(1).to_double() : 0.0, position.size() == 3 ? position.at(2).to_double() : 0.0, wantPeak["hemi"].to_integer() == 0 ? "lh" : "rh",
                static_cast<long long>(wantPeak["vertex"].to_integer()), wantPeak["label"].to_std_string().c_str(), 1000.0 * wantMorph["peak_time"].to_double(),
                wantPeak["value"].to_double());
    CHECK(morphPeak["sample"].to_integer() == wantMorph["peak_sample"].to_integer());
    CHECK(morphPeak["hemisphere"].to_std_string() == (wantPeak["hemi"].to_integer() == 0 ? "lh" : "rh") && morphPeak["vertex"].to_integer() == wantPeak["vertex"].to_integer());
    CHECK(morphPeak["label"].to_std_string() == wantPeak["label"].to_std_string());
    CHECK(morphPeak["label"].to_std_string() == "superiortemporal" || morphPeak["label"].to_std_string() == "transversetemporal");
    CHECK(near(morphPeak["value"].to_double(), wantPeak["value"].to_double(), 1e-4 * std::abs(wantPeak["value"].to_double())));
    for (std::size_t k = 0; k < 3 && position.size() == 3; ++k) {
        CHECK(near(position.at(k).to_double(), wantPeak["position_mm"].to_array().at(k).to_double(), 0.01));
    }
    const Expected<SourceEstimate> lh = SourceEstimate::read(path_from_utf8(utf8_from_path(morphBase) + "-lh.stc"));
    const Expected<SourceEstimate> rh = SourceEstimate::read(path_from_utf8(utf8_from_path(morphBase) + "-rh.stc"));
    CHECK(lh.has_value() && rh.has_value() && lh->data.rows() + rh->data.rows() == wantMorph["nsource"].to_integer());
    if (lh && rh && lh->data.rows() + rh->data.rows() == wantMorph["nsource"].to_integer()) {
        Eigen::MatrixXd both(lh->data.rows() + rh->data.rows(), lh->data.cols());
        both << lh->data, rh->data;
        const std::vector<double> values = doubles_of(wantMorph["values_at_peak"]);
        double worst = 0.0;
        for (std::size_t i = 0; i < values.size(); ++i) {
            worst = std::max(worst, std::abs(both(static_cast<Eigen::Index>(100 * i), static_cast<Eigen::Index>(wantMorph["peak_sample"].to_integer())) - values[i]));
        }
        std::printf("morph step: the written estimate, every 100th vertex at the peak to %.1e (largest %.4f)\n", worst, std::abs(wantPeak["value"].to_double()));
        CHECK(worst < 1e-4 * std::abs(wantPeak["value"].to_double()));
    }
    CHECK(call(client, "analyze.status")["subject"]["name"].to_std_string() == "fsaverage");
    const std::filesystem::path morphShot = shots / "mne_analyze_headless_morph.png";
    CHECK(call(client, "ui.screenshot", JSONObject{{"tile", "brain"}, {"width", 900}, {"height", 700}, {"file", utf8_from_path(morphShot)}})["width"].to_integer() == 900);
    // Back to the subject's own estimate, and undone
    const JSONValue native = call(client, "analyze.morph.show", JSONObject{{"subject", "native"}});
    CHECK(native["subject"].to_std_string() == "sample" && native["peak"]["vertex"].to_integer() == cookbook["estimates"]["dSPM_0"]["peak"]["vertex"].to_integer());
    CHECK(!call(client, "edit.undo").is_null());
    CHECK(call(client, "analyze.status")["subject"]["name"].to_std_string() == "fsaverage");
    // An estimate computed while the morph is shown goes on the subject's own cortex; undone, the morph is shown
    // again as before, redone, the estimate is back
    const JSONValue morphShown = call(client, "analyze.status");
    const JSONValue sloreta = call(client, "analyze.results.apply_inverse", JSONObject{{"method", "sLORETA"}, {"condition", 0}});
    check_peak("sLORETA after the morph", sloreta["peak"], cookbook["estimates"]["sLORETA_0"], false);
    const JSONValue nativeShown = call(client, "analyze.status");
    CHECK(nativeShown["subject"]["name"].to_std_string() == "sample" && !nativeShown["morph"]["shown"].to_bool(true));
    CHECK(!call(client, "edit.undo").is_null());
    CHECK(call(client, "analyze.status") == morphShown);
    CHECK(!call(client, "edit.redo").is_null());
    CHECK(call(client, "analyze.status") == nativeShown);
    CHECK(!call(client, "edit.undo").is_null());
    CHECK(!call(client, "analyze.morph.show", JSONObject{{"subject", "native"}}).is_null());
    std::printf("wrote %s, %s and %s\n", utf8_from_path(peakShot).c_str(), utf8_from_path(labelShot).c_str(), utf8_from_path(morphShot).c_str());

    // Movie: the dSPM from 50 to 150 ms in frames of 10 ms, as PNG frames and an animated PNG; the view keeps its time
    const double shownTime = call(client, "analyze.view.state")["time"].to_double();
    const std::filesystem::path movieFolder = shots / "mne_analyze_headless_movie";
    const JSONValue movie = run_job(client, "analyze.movie.export",
                                    JSONObject{{"tmin", 0.05}, {"tmax", 0.15}, {"step", 0.01}, {"width", 640}, {"height", 480}, {"folder", utf8_from_path(movieFolder)}, {"overwrite", true}});
    CHECK(movie["state"].to_std_string() == "done" && movie["result"]["frames"].to_integer() == 11);
    const JSONArray frames = movie["result"]["files"].to_array(JSONArray());
    CHECK(frames.size() == 11);
    for (const JSONValue& frame : frames) {
        const Expected<RasterImage> image = RasterImage::load_png(path_from_utf8(frame.to_std_string()));
        CHECK(image.has_value() && image->width() == 640 && image->height() == 480);
    }
    const Expected<RasterImage> animation = RasterImage::load_png(path_from_utf8(movie["result"]["animation"].to_std_string()));
    CHECK(animation.has_value() && animation->width() == 640);
    CHECK(near(call(client, "analyze.view.state")["time"].to_double(), shownTime, 1e-9));
    CHECK(call(client, "ui.inspect")["state"]["movie"]["frames"].to_integer() == 11);
    std::printf("movie step: %lld frames in %s\n", static_cast<long long>(movie["result"]["frames"].to_integer()), utf8_from_path(movieFolder).c_str());
}
} // namespace

namespace
{

/** An array as compact JSON, for the log. */
std::string compact(const JSONValue& value)
{
    return JSONDocument(value.to_array(JSONArray())).to_json(JSONDocument::Compact);
}

/** Whether a file is among the opened ones (analyze.files). */
bool is_open(ControlClient& client, const std::string& id)
{
    for (const JSONValue& file : call(client, "analyze.files")["files"].to_array(JSONArray())) {
        if (file["id"].to_std_string() == id) {
            return true;
        }
    }
    return false;
}

/** The data channels of a raw file and of the reference computed by the library, compared to the precision of the
 *  file (single). */
double raw_difference(const std::filesystem::path& file, const Eigen::MatrixXd& expected, const std::vector<int>& rows)
{
    Expected<Raw> raw = read_raw(file);
    if (!raw) {
        return std::numeric_limits<double>::infinity();
    }
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    if (!raw->read_raw_segment(data, times, raw->first_samp, raw->last_samp) || data.cols() != expected.cols()) {
        return std::numeric_limits<double>::infinity();
    }
    double worst = 0.0;
    for (const int row : rows) {
        const double scale = expected.row(row).cwiseAbs().maxCoeff();
        worst = std::max(worst, (data.row(row) - expected.row(row)).cwiseAbs().maxCoeff() / scale);
    }
    return worst;
}

/** Change the first filter on a new branch without losing the original or reusing its resampled values. */
void check_processing_history(ControlClient& client, const std::filesystem::path& dir, const std::filesystem::path& raw, const std::string& filteredId)
{
    const auto inPlace = client.call("analyze.preprocess.resample", JSONObject{{"measurement", filteredId}, {"sfreq", 100.0}, {"file", utf8_from_path(dir / "trunc_filt_raw.fif")}, {"overwrite", true}}, 60s);
    CHECK(!inPlace && inPlace.error().code == "invalid_params");
    const auto original = run_job(client, "analyze.preprocess.resample", JSONObject{{"measurement", filteredId}, {"sfreq", 100.0}, {"file", utf8_from_path(dir / "original_raw.fif")}});
    const auto& steps = original["result"]["processing"];
    CHECK(steps.to_array().size() == 2);
    CHECK(steps[0]["attributes"]["h_freq"].to_double() == 40.0 && steps[1]["attributes"]["sfreq"].to_double() == 100.0);
    CHECK(steps[0]["output_sha256"].to_string().size() == 64 && steps[1]["verification"]["provenance"]["input_hashes"]["measurement"] == steps[0]["output_sha256"]);
    CHECK(!steps[0]["tool_version"].to_string().empty() && !steps[0]["attributes"].to_object().contains("file"));
    const auto before = call(client, "analyze.history.list");
    const auto destination = dir / "branch_raw.fif";
    JSONObject branch{{"result", original["result"]["id"]}, {"measurement", utf8_from_path(raw)}, {"step", 1}, {"changes", JSONObject{{"h_freq", 30.0}}}, {"file", utf8_from_path(destination)}};
    const auto reject = [&](const std::string& key, const JSONValue& value) {
        auto bad = branch;
        bad[key] = value;
        const auto refusal = client.call("analyze.history.branch", bad, 60s);
        CHECK(!refusal && refusal.error().code == "invalid_params");
    };
    reject("step", 3);
    reject("changes", JSONObject{{"overwrite", true}});
    reject("changes", JSONObject{{"sfreq", 50.0}});
    auto wrongInput = branch;
    wrongInput["measurement"] = filteredId;
    CHECK(run_job(client, "analyze.history.branch", wrongInput)["state"].to_string() == "failed");
    CHECK(!std::filesystem::exists(destination) && call(client, "analyze.history.list") == before);

    const auto changed = run_job(client, "analyze.history.branch", branch);
    CHECK(changed["state"].to_string() == "done");
    const auto& recomputed = changed["result"]["processing"];
    CHECK(recomputed[0]["attributes"]["h_freq"].to_double() == 30.0 && recomputed[1]["attributes"] == steps[1]["attributes"]);
    CHECK(recomputed[1]["verification"]["provenance"]["input_hashes"]["measurement"] == recomputed[0]["output_sha256"]);
    CHECK(recomputed[1]["output_sha256"] != steps[1]["output_sha256"]);
    const auto after = call(client, "analyze.history.list");
    CHECK(after["results"].to_array().size() == before["results"].to_array().size() + 1);
    CHECK(!call(client, "edit.undo").is_null() && call(client, "analyze.history.list") == before);
    CHECK(!call(client, "edit.redo").is_null() && call(client, "analyze.history.list") == after);
    const auto exists = client.call("analyze.history.branch", branch, 60s);
    CHECK(!exists && exists.error().code == "exists");

    // MNE-Python 1.13.2: filter(1, 30), save single-precision FIFF, reopen and resample(100).
    const auto recording = read_raw(destination);
    CHECK(recording && recording->first_samp == 4296 && recording->last_samp == 6295 && recording->info.sfreq == 100.0);
    if (!recording) {
        return;
    }
    const int eeg = recording->info.channelIndex("EEG 001");
    const int trigger = recording->info.channelIndex("STI 014");
    CHECK(eeg >= 0 && trigger >= 0);
    Eigen::MatrixXd samples, times;
    if (eeg < 0 || trigger < 0 || !recording->read_raw_segment(samples, times, recording->first_samp, recording->last_samp)) {
        CHECK(false);
        return;
    }
    CHECK(std::abs(samples(eeg, 100) - (-3.77435066e-6)) < 1e-11);
    CHECK(std::abs(samples(eeg, 500) - 9.08783186e-6) < 1e-11);
    CHECK(samples(trigger, 4657 - recording->first_samp) == 0.0 && samples(trigger, 4658 - recording->first_samp) == 2.0);

    // MNE-Python 1.13.2: bypass the filter, then move it after resampling and re-enable it at 30 Hz.
    const auto sourceCopy = dir / "controls_raw.fif";
    CHECK(std::filesystem::copy_file(raw, sourceCopy));
    JSONObject edit{{"measurement", utf8_from_path(sourceCopy)}, {"result", original["result"]["id"]}, {"step", 1}, {"enabled", false}, {"file", utf8_from_path(dir / "bypass_raw.fif")}};
    const auto bypass = run_job(client, "analyze.history.branch", edit);
    CHECK(bypass["state"].to_string() == "done" && std::filesystem::exists(sourceCopy));
    const auto& skipped = bypass["result"]["processing"][0];
    CHECK(skipped["enabled"].is_bool() && !skipped["enabled"].to_bool() && !skipped.to_object().contains("executed_at"));
    CHECK(skipped["attributes"]["h_freq"].to_double() == 40.0 && skipped["output_sha256"] == steps[0]["verification"]["provenance"]["input_hashes"]["measurement"]);
    const auto check_control = [&](const std::string& name, double first, double second) {
        auto read = read_raw(dir / name);
        CHECK(read && read->first_samp == 4296 && read->last_samp == 6295 && read->info.ch_names == recording->info.ch_names);
        if (read && read->read_raw_segment(samples, times, read->first_samp, read->last_samp)) {
            CHECK(std::abs(samples(eeg, 100) - first) < 1e-11 && std::abs(samples(eeg, 500) - second) < 1e-11);
            CHECK(samples(trigger, 361) == 0.0 && samples(trigger, 362) == 2.0);
        } else {
            CHECK(false);
        }
    };
    check_control("bypass_raw.fif", -8.03415303e-6, -8.14509330e-6);
    const auto scriptPath = dir / "bypass.json";
    const JSONObject exportScript{{"result", bypass["result"]["id"]}, {"file", utf8_from_path(scriptPath)}};
    CHECK(call(client, "analyze.history.export", exportScript)["steps"].to_integer() == 2);
    const auto duplicate = client.call("analyze.history.export", exportScript, 60s);
    CHECK(!duplicate && duplicate.error().code == "exists");
    const auto script = read_json(scriptPath);
    CHECK(script["steps"][0]["enabled"].is_bool() && !script["steps"][0]["enabled"].to_bool());
    CHECK(script["steps"][0]["attributes"]["h_freq"].to_double() == 40 && !script.to_json().contains(utf8_from_path(dir)));
    JSONObject replay{{"script", utf8_from_path(scriptPath)}, {"measurement", filteredId}, {"file", utf8_from_path(dir / "replayed_raw.fif")}};
    CHECK(run_job(client, "analyze.history.replay", replay)["state"].to_string() == "failed");
    CHECK(!std::filesystem::exists(dir / "replayed_raw.fif"));
    replay["measurement"] = utf8_from_path(sourceCopy);
    const auto replayed = run_job(client, "analyze.history.replay", replay);
    CHECK(replayed["state"].to_string() == "done" && replayed["result"]["processing"][0]["result"]["bypassed"].to_bool());
    check_control("replayed_raw.fif", -8.03415303e-6, -8.14509330e-6);
    const auto replayId = replayed["result"]["id"].to_std_string();
    CHECK(!call(client, "edit.undo").is_null() && !is_open(client, replayId));
    CHECK(!call(client, "edit.redo").is_null() && is_open(client, replayId));
    // The same 40 Hz input rejected by strict replay is a valid new recipe binding.
    const auto recipePath = dir / "resample-recipe.json";
    const auto savedRecipe = call(client, "analyze.recipe.save", JSONObject{{"result", bypass["result"]["id"]}, {"file", utf8_from_path(recipePath)}});
    CHECK(savedRecipe["inputs"].to_array() == JSONArray{"measurement"});
    const auto portable = read_json(recipePath);
    CHECK(portable["steps"] == script["steps"] && !portable.object().contains("measurement_sha256"));
    JSONObject apply{{"recipe", utf8_from_path(scriptPath)}, {"measurement", filteredId}, {"file", utf8_from_path(dir / "rebound_raw.fif")}};
    const auto fixedAsRecipe = client.call("analyze.recipe.apply", apply, 60s);
    CHECK(!fixedAsRecipe && fixedAsRecipe.error().code == "invalid_params");
    auto recipeAsScript = replay;
    recipeAsScript["script"] = utf8_from_path(recipePath);
    recipeAsScript["file"] = apply["file"];
    const auto noDigest = client.call("analyze.history.replay", recipeAsScript, 60s);
    CHECK(!noDigest && noDigest.error().code == "invalid_params" && !std::filesystem::exists(dir / "rebound_raw.fif"));
    apply["recipe"] = utf8_from_path(recipePath);
    const auto rebound = run_job(client, "analyze.recipe.apply", apply);
    CHECK(rebound["state"].to_string() == "done");
    const auto& boundSteps = rebound["result"]["processing"];
    CHECK(boundSteps[0]["result"]["bypassed"].to_bool() && boundSteps[0]["verification"]["provenance"]["input_hashes"]["measurement"] == steps[0]["output_sha256"]);
    CHECK(boundSteps[1]["verification"]["provenance"]["input_hashes"]["measurement"] == steps[0]["output_sha256"]);
    // MNE-Python 1.13.2: filter(1, 40), save single-precision FIFF, reopen, resample(100).
    check_control("rebound_raw.fif", -3.97162278e-6, 6.73003658e-6);
    const auto boundScript = call(client, "analyze.history.export", JSONObject{{"result", rebound["result"]["id"]}, {"file", utf8_from_path(dir / "bound.json")}});
    CHECK(boundScript["measurement_sha256"] == steps[0]["output_sha256"]);

    const auto dataset = dir / "recordings";
    const auto batchFolder = dir / "batch";
    const auto inputA = dataset / "sub-01/meg/sub-01_task-test_meg.fif";
    const auto inputB = dataset / "sub-02/meg/sub-02_task-test_meg.fif";
    std::filesystem::create_directories(inputA.parent_path());
    std::filesystem::create_directories(inputB.parent_path());
    CHECK(std::filesystem::copy_file(sourceCopy, inputA));
    CHECK(std::filesystem::copy_file(dir / "trunc_filt_raw.fif", inputB));
    const auto previous = call(client, "analyze.history.list");
    JSONObject batch{{"recipe", utf8_from_path(recipePath)}, {"bids_root", utf8_from_path(dataset)}, {"directory", utf8_from_path(dataset / "unsafe")}};
    CHECK(run_job(client, "analyze.batch.run", batch)["state"].to_string() == "failed");
    CHECK(!std::filesystem::exists(dataset / "unsafe"));
    batch["directory"] = utf8_from_path(batchFolder);
    batch["subject"] = "01";
    const auto single = run_job(client, "analyze.batch.run", batch);
    CHECK(single["result"]["processed"].to_integer() == 1 && single["result"]["runs"][0]["measurement_sha256"] == script["measurement_sha256"]);
    const auto report_text = [&batchFolder](const JSONValue& relative) {
        std::ifstream input(batchFolder / path_from_utf8(relative.to_string()), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    const auto& firstReports = single["result"]["reports"];
    CHECK(firstReports["subjects"].to_array().size() == 1 && firstReports["subjects"][0]["subject"].to_string() == "01");
    const auto firstSummary = report_text(firstReports["group"]);
    CHECK(firstSummary.contains("sub-01") && !firstSummary.contains("sub-02") && firstSummary.contains("Bypassed"));
    const auto firstFile = batchFolder / "sub-01_task-test_meg/result_raw.fif";
    CHECK(std::filesystem::is_regular_file(firstFile));
    std::ofstream(firstFile, std::ios::binary | std::ios::trunc) << "stale";
    batch.remove("subject");
    const auto continued = run_job(client, "analyze.batch.run", batch);
    CHECK(continued["result"]["failed"].to_integer() == 1 && continued["result"]["processed"].to_integer() == 1);
    CHECK(continued["result"]["runs"][0]["error"]["code"].to_string() == "io_error" && std::filesystem::file_size(firstFile) == 5);
    CHECK(continued["result"]["runs"][1]["measurement_sha256"] == boundScript["measurement_sha256"]);
    const auto& reports = continued["result"]["reports"];
    CHECK(reports["group"] != firstReports["group"] && report_text(firstReports["group"]) == firstSummary);
    const auto group = report_text(reports["group"]);
    CHECK(group.contains("href=\"subject-001.html\">sub-01</a>") && group.contains("href=\"subject-002.html\">sub-02</a>") && !group.contains(utf8_from_path(dataset)));
    const auto failurePage = report_text(reports["subjects"][0]["file"]);
    const auto successPage = report_text(reports["subjects"][1]["file"]);
    CHECK(failurePage.contains("io_error") && failurePage.contains("failed") && !failurePage.contains("sub-02"));
    CHECK(successPage.contains("processed") && successPage.contains("result_raw.fif") && !successPage.contains("sub-01"));
    check_control("batch/sub-02_task-test_meg/result_raw.fif", -3.97162278e-6, 6.73003658e-6);
    const auto resumed = run_job(client, "analyze.batch.run", batch);
    CHECK(resumed["result"]["reused"].to_integer() == 1 && resumed["result"]["failed"].to_integer() == 1);
    CHECK(report_text(resumed["result"]["reports"]["subjects"][1]["file"]).contains("reused"));
    const auto invoke_batch = [&](std::vector<std::string> options, int expectedExit) {
        ProcessOptions process;
        process.timeout = 60s;
        std::vector<std::string> args{"batch", "--recipe", utf8_from_path(recipePath), "--bids-root", utf8_from_path(dataset)};
        args.insert(args.end(), options.begin(), options.end());
        const auto output = run_process(MNE_ANALYZE_EXECUTABLE, args, process);
        CHECK(output.started && !output.timed_out && !output.crashed && output.exit_code == expectedExit);
        CHECK(std::ranges::count(output.std_out, '\n') == 1);
        return JSONDocument::from_json(output.std_out);
    };
    const auto duplicateOption = invoke_batch({"--subject", "01", "--subject", "02"}, 2);
    CHECK(duplicateOption["error"]["code"].to_string() == "invalid_params");
    CHECK(!std::filesystem::exists(dir / "recordings-analyze"));
    const auto selected = invoke_batch({"--subject", "02", "--task", "test"}, 0);
    CHECK(selected["state"].to_string() == "done" && selected["result"]["processed"].to_integer() == 1);
    CHECK(selected["result"]["runs"][0]["measurement_sha256"] == boundScript["measurement_sha256"]);
    CHECK(std::filesystem::is_regular_file(dir / "recordings-analyze" / path_from_utf8(selected["result"]["reports"]["group"].to_string())));
    const auto badJobs = invoke_batch({"--jobs", "0"}, 2);
    CHECK(badJobs["error"]["code"].to_string() == "invalid_params");
    const auto parallelFolder = dir / "parallel";
    const auto parallel = invoke_batch({"--output", utf8_from_path(parallelFolder), "--jobs", "2"}, 0);
    CHECK(parallel["result"]["processed"].to_integer() == 2);
    CHECK(parallel["result"]["runs"][0]["subject"].to_string() == "01" && parallel["result"]["runs"][1]["subject"].to_string() == "02");
    check_control("parallel/sub-01_task-test_meg/result_raw.fif", -8.03415303e-6, -8.14509330e-6);
    check_control("parallel/sub-02_task-test_meg/result_raw.fif", -3.97162278e-6, 6.73003658e-6);
    const auto derivatives = dir / "derivatives";
    const auto events = inputA.parent_path() / "sub-01_task-test_events.tsv";
    // On resume, timing still needs validation when there is no optional sample column.
    for (const auto& [timing, column] : {std::pair{"nan\t0", "onset"}, std::pair{"0.1\t-0.01", "duration"}}) {
        std::ofstream(events, std::ios::binary) << "onset\tduration\n0\t0\n"
                                                << timing << '\n';
        const auto rejected = invoke_batch({"--output", utf8_from_path(parallelFolder), "--derivatives", utf8_from_path(derivatives)}, 1);
        CHECK(rejected["state"].to_string() == "failed" && rejected["error"]["code"].to_string() == "invalid_params");
        CHECK(rejected["error"]["message"].to_string().contains(std::format("event 2 has an invalid {}", column)));
        CHECK(!std::filesystem::exists(derivatives));
    }
    // At 100 Hz, -3 ms rounds to zero but precedes the first recorded sample. Only the event at 0 s belongs there.
    std::ofstream(events, std::ios::binary) << "onset\tduration\ttrial_type\tsample\tcondition\n"
                                            << "-0.003\tn/a\tbefore\t-1\tA\n0\t0\tstart\t0\tA\n"
                                            << "0.125\t0.010\tleft\t38\tA\n0.375\t0\tright\t113\tB\n";
    const auto serialResume = invoke_batch({"--output", utf8_from_path(parallelFolder), "--derivatives", utf8_from_path(derivatives)}, 0);
    CHECK(serialResume["result"]["reused"].to_integer() == 2);
    const auto description = read_json(derivatives / "dataset_description.json");
    CHECK(description["DatasetType"].to_string() == "derivative" && description["GeneratedBy"][0]["Name"].to_string() == "MNE-CPP");
    CHECK(description["DatasetLinks"]["raw"].to_string() == "../recordings");
    const auto derivativeFolder = derivatives / "sub-01/meg";
    const auto coordinates = read_json(derivativeFolder / "sub-01_desc-preproc_coordsystem.json");
    CHECK(coordinates["MEGCoordinateSystem"].to_string() == "ElektaNeuromag" && coordinates["MEGCoordinateUnits"].to_string() == "m");
    const auto metadata = read_json(derivativeFolder / "sub-01_task-test_desc-preproc_meg.json");
    CHECK(metadata["Sources"][0].to_string() == "bids:raw:sub-01/meg/sub-01_task-test_meg.fif");
    CHECK(metadata["SamplingFrequency"].to_double() == 100 && metadata["MNECPPFirstSample"].to_integer() == 4296);
    CHECK(metadata["MNECPPOutputSHA256"] == parallel["result"]["runs"][0]["output_sha256"]);
    CHECK(metadata["MNECPPRecipe"] == portable.object());
    check_control("derivatives/sub-01/meg/sub-01_task-test_desc-preproc_meg.fif", -8.03415303e-6, -8.14509330e-6);
    std::ifstream eventTable(derivativeFolder / "sub-01_task-test_desc-preproc_events.tsv");
    const std::string eventText((std::istreambuf_iterator<char>(eventTable)), std::istreambuf_iterator<char>());
    CHECK(eventText.contains("-0.003\tn/a\tbefore\tn/a\tA") && eventText.contains("0\t0\tstart\t0\tA"));
    CHECK(eventText.contains("0.125\t0.010\tleft\t12\tA") && eventText.contains("0.375\t0\tright\t38\tB"));
    CHECK(invoke_batch({"--output", utf8_from_path(parallelFolder), "--derivatives", utf8_from_path(derivatives)}, 1)["state"].to_string() == "failed");
    // Keep both FIFF files intact and change only the channel sidecar. A cached result must
    // not hide a change of sensor identity or a conflicting sample clock.
    const auto channelTable = inputA.parent_path() / "sub-01_task-test_channels.tsv";
    auto channels = BIDSChannel::read_tsv(derivativeFolder / "sub-01_task-test_desc-preproc_channels.tsv");
    CHECK(channels.size() == recording->info.ch_names.size() && channels.size() >= 2);
    if (channels.size() < 2) {
        return;
    }
    for (auto& channel : channels) {
        channel.samplingFreq.clear();
        channel.lowCutoff.clear();
        channel.highCutoff.clear();
    }
    const auto check_sidecar = [&](std::string_view message) {
        CHECK(BIDSChannel::write_tsv(channelTable, channels));
        const auto rejected = invoke_batch({"--output", utf8_from_path(parallelFolder), "--jobs", "2"}, 1);
        const auto& runs = rejected["result"]["runs"];
        CHECK(runs[0]["state"].to_string() == "failed" && runs[1]["state"].to_string() == "reused");
        CHECK(runs[0]["error"]["code"].to_string() == "invalid_params" && runs[0]["error"]["message"].to_string().contains(message));
        CHECK(runs[0]["error"]["hint"].to_string().contains("channels.tsv"));
    };
    // MNE-Python read_raw_fif on sample_audvis_trunc_raw.fif: 376 channels at 300.3074951171875 Hz.
    CHECK(channels.size() == 376 && channels[0].name == "MEG 0113" && channels[1].name == "MEG 0112");
    std::swap(channels[0], channels[1]);
    check_sidecar("Channel 1 is 'MEG 0112' in channels.tsv but 'MEG 0113'");
    std::swap(channels[0], channels[1]);
    channels[0].samplingFreq = "100";
    check_sidecar("sampling_frequency");
    channels[0].samplingFreq = "300.3075";
    CHECK(BIDSChannel::write_tsv(channelTable, channels));
    const auto repaired = invoke_batch({"--output", utf8_from_path(parallelFolder)}, 0);
    CHECK(repaired["result"]["reused"].to_integer() == 2);
    CHECK(repaired["result"]["runs"][0]["output_sha256"] == parallel["result"]["runs"][0]["output_sha256"]);
    // Keep both FIFF digests and the step count intact. Neither a different sampling rate nor a
    // disconnected resampling node can describe the cached result, even if the FIFF still opens.
    const auto provenancePath = parallelFolder / "sub-01_task-test_meg/provenance.json";
    const auto originalRecord = read_json(provenancePath);
    for (const bool disconnect : {false, true}) {
        auto record = originalRecord.object();
        auto nodes = record["processing"].to_array();
        auto resampling = nodes[1].to_object();
        if (disconnect) {
            resampling["inputs"] = JSONArray{};
        } else {
            auto attributes = resampling["attributes"].to_object();
            attributes["sfreq"] = 250.0;
            resampling["attributes"] = attributes;
        }
        nodes.replace(1, resampling);
        record["processing"] = nodes;
        std::ofstream(provenancePath) << JSONDocument(record).to_json();
        const auto rejected = invoke_batch({"--output", utf8_from_path(parallelFolder), "--jobs", "2"}, 1);
        CHECK(rejected["result"]["runs"][0]["state"].to_string() == "failed");
        CHECK(rejected["result"]["runs"][1]["state"].to_string() == "reused");
        CHECK(read_json(provenancePath).object() == record);
    }
    const auto incomplete = dir / "incomplete";
    const auto mixed = invoke_batch({"--output", utf8_from_path(batchFolder), "--jobs", "2", "--derivatives", utf8_from_path(incomplete)}, 1);
    CHECK(!std::filesystem::exists(incomplete));
    CHECK(mixed["state"].to_string() == "done" && mixed["result"]["failed"].to_integer() == 1 && mixed["result"]["reused"].to_integer() == 1);
    CHECK(mixed["result"]["runs"][1]["output_sha256"] == resumed["result"]["runs"][1]["output_sha256"]);
    CHECK(continued["result"]["runs"][1]["output_sha256"] == resumed["result"]["runs"][1]["output_sha256"]);
    CHECK(std::filesystem::copy_file(sourceCopy, inputB, std::filesystem::copy_options::overwrite_existing));
    const auto stale = run_job(client, "analyze.batch.run", batch);
    CHECK(stale["result"]["failed"].to_integer() == 2 && stale["result"]["reused"].to_integer() == 0);
    CHECK(call(client, "analyze.history.list") == previous);
    auto invalidScript = replay;
    invalidScript["script"] = utf8_from_path(dir / "invalid.json");
    invalidScript["file"] = utf8_from_path(dir / "invalid_raw.fif");
    const auto refuse = [&](const JSONObject& document) {
        std::ofstream(dir / "invalid.json") << JSONDocument(document).to_json();
        const auto response = client.call("analyze.history.replay", invalidScript, 60s);
        CHECK(!response && response.error().code == "invalid_params" && !std::filesystem::exists(dir / "invalid_raw.fif"));
    };
    auto altered = script.object();
    altered["mne_cpp_version"] = "unknown";
    refuse(altered);
    for (const auto& replacement : {JSONObject{{"op_type", "analyze.file.open"}, {"attributes", JSONObject{}}, {"enabled", true}},
                                    JSONObject{{"op_type", "analyze.preprocess.resample"}, {"attributes", JSONObject{{"file", utf8_from_path(sourceCopy)}}}, {"enabled", false}},
                                    JSONObject{{"op_type", "analyze.preprocess.filter"}, {"attributes", JSONObject{}}, {"enabled", true}, {"exec_mode", "script"}}}) {
        altered = script.object();
        altered["steps"] = JSONArray{replacement};
        refuse(altered);
    }
    edit["result"] = bypass["result"]["id"];
    edit["step"] = 2;
    edit["file"] = utf8_from_path(dir / "identity_raw.fif");
    const auto identity = run_job(client, "analyze.history.branch", edit);
    CHECK(identity["state"].to_string() == "done" && identity["result"]["processing"][1]["output_sha256"] == skipped["output_sha256"]);
    CHECK(std::filesystem::file_size(dir / "identity_raw.fif") == std::filesystem::file_size(sourceCopy));
    edit["step"] = 1;
    edit["enabled"] = true;
    edit["move_to"] = 2;
    edit["changes"] = JSONObject{{"h_freq", 60.0}};
    edit["file"] = utf8_from_path(dir / "moved_raw.fif");
    const auto invalid = run_job(client, "analyze.history.branch", edit);
    CHECK(invalid["state"].to_string() == "failed" && invalid["error"]["hint"].to_std_string().contains("50 Hz") && !std::filesystem::exists(dir / "moved_raw.fif"));
    edit["changes"] = JSONObject{{"h_freq", 30.0}};
    const auto moved = run_job(client, "analyze.history.branch", edit);
    CHECK(moved["state"].to_string() == "done" && moved["result"]["processing"][0]["op_type"].to_string() == "analyze.preprocess.resample");
    CHECK(moved["result"]["processing"][1]["inputs"][0]["source_node"] == moved["result"]["processing"][0]["id"]);
    check_control("moved_raw.fif", -4.21855274e-6, 9.09224077e-6);
    edit["result"] = moved["result"]["id"];
    edit["step"] = 2;
    edit["move_to"] = 1;
    edit.remove("changes");
    edit.remove("enabled");
    edit["file"] = utf8_from_path(dir / "returned_raw.fif");
    CHECK(run_job(client, "analyze.history.branch", edit)["state"].to_string() == "done");
    check_control("returned_raw.fif", -3.77435066e-6, 9.08783186e-6);

    // Recompute each dependent from the edited filter, not the old 40 Hz result.
    for (const auto& [command, suffix] : {std::pair{"analyze.evoked.average", "-ave.fif"}, {"analyze.covariance.compute", "-cov.fif"}}) {
        const bool averaging = std::string_view(suffix) == "-ave.fif";
        JSONObject options{{"measurement", original["result"]["id"]}, {"events", JSONArray{1, 2, 3, 4}}, {"file", utf8_from_path(dir / (std::string("initial") + suffix))}};
        if (!averaging) {
            options.insert("regularize", false);
        }
        const auto initial = run_job(client, command, options);
        CHECK(initial["state"].to_string() == "done");
        const auto revisedFile = dir / (std::string("edited") + suffix);
        branch["result"] = initial["result"]["id"];
        branch["file"] = utf8_from_path(revisedFile);
        reject("move_to", 3);
        auto disableTerminal = branch;
        disableTerminal["step"] = 3;
        disableTerminal["changes"] = JSONObject{};
        disableTerminal["enabled"] = false;
        CHECK(!client.call("analyze.history.branch", disableTerminal, 60s));
        const auto edited = run_job(client, "analyze.history.branch", branch);
        const auto& result = edited["result"];
        CHECK(edited["state"].to_string() == "done" && result["processing"].to_array().size() == 3);
        CHECK(result["processing"][2]["op_type"].to_string() == command && result["processing"][0]["attributes"]["h_freq"].to_double() == 30.0);
        CHECK(result["processing"][2]["verification"]["provenance"]["input_hashes"]["measurement"] == result["processing"][1]["output_sha256"]);
        const auto editedId = result["id"].to_std_string();
        CHECK(!call(client, "edit.undo").is_null() && !is_open(client, editedId));
        CHECK(!call(client, "edit.redo").is_null() && is_open(client, editedId));
        const auto freshFile = dir / (std::string("fresh") + suffix);
        options["measurement"] = changed["result"]["id"];
        options["file"] = utf8_from_path(freshFile);
        CHECK(run_job(client, command, options)["state"].to_string() == "done");
        const auto recipe = dir / (averaging ? "average.json" : "covariance.json");
        const auto repeated = dir / (std::string("reproduced") + suffix);
        CHECK(call(client, "analyze.history.export", JSONObject{{"result", editedId}, {"file", utf8_from_path(recipe)}})["steps"].to_integer() == 3);
        CHECK(!call(client, "analyze.file.close", JSONObject{{"id", editedId}}).is_null());
        const auto reproduced = run_job(client, "analyze.history.replay", JSONObject{{"script", utf8_from_path(recipe)}, {"measurement", utf8_from_path(sourceCopy)}, {"file", utf8_from_path(repeated)}});
        CHECK(reproduced["state"].to_string() == "done" && reproduced["result"]["processing"][2]["op_type"].to_string() == command);
        if (averaging) {
            const auto revised = read_evoked(revisedFile, 0);
            const auto fresh = read_evoked(freshFile, 0);
            CHECK(revised && fresh && revised->info.ch_names == fresh->info.ch_names && revised->data == fresh->data);
            const auto repeatedAverage = read_evoked(repeated, 0);
            CHECK(repeatedAverage && fresh && repeatedAverage->info.ch_names == fresh->info.ch_names && repeatedAverage->data == fresh->data && repeatedAverage->times == fresh->times);
            CHECK(reproduced["result"]["epoch_samples"] == result["epoch_samples"]);
            const JSONArray accepted{4719, 4790, 4865, 4937, 4999, 5070, 5135, 5201, 5272, 5345, 5414, 5483, 5548, 5613, 5820, 5899, 5969, 6029, 6090, 6161, 6237};
            CHECK(result["epoch_samples"].to_array() == accepted && result["sfreq"].to_double() == 100.0);
            CHECK(revised && revised->nave == 21 && revised->data.cols() == 71);
            const auto row = revised ? revised->info.channelIndex("EEG 001") : -1;
            CHECK(row >= 0 && std::abs(revised->data(row, 30) + 1.69599251e-6) < 1e-11);
        } else {
            const auto revised = read_cov(revisedFile);
            const auto fresh = read_cov(freshFile);
            CHECK(revised && fresh && revised->names == fresh->names && revised->data == fresh->data);
            const auto repeatedCovariance = read_cov(repeated);
            CHECK(repeatedCovariance && fresh && repeatedCovariance->names == fresh->names && repeatedCovariance->data == fresh->data && repeatedCovariance->nfree == fresh->nfree);
            CHECK(revised && revised->nfree == 440 && result["epochs"].to_integer() == 21);
            if (revised) {
                const auto row = std::ranges::find(revised->names, "EEG 001") - revised->names.begin();
                CHECK(row < revised->data.rows() && std::abs(revised->data(row, row) - 2.62902747639505e-11) < 1e-17);
            }
        }
    }
}

/** MNE-Python 1.13.2: crop(tmax=120) includes the endpoint. Reopen single-precision FIFF at each raw stage. */
void check_source_branch(ControlClient& client, const std::filesystem::path& sample, const std::filesystem::path& dir, const std::filesystem::path& shots)
{
    const auto meg = sample / "MEG" / "sample";
    const auto original = dir / "auditory_raw.fif";
    const auto relabelled = dir / "swapped_raw.fif";
    {
        auto raw = read_raw(meg / "sample_audvis_raw.fif");
        Eigen::MatrixXd samples, times;
        if (!raw || !raw->read_raw_segment(samples, times, 25800, 97874) || !save_raw(original, raw->info, 25800, samples, raw->annotations)) {
            CHECK(false);
            return;
        }
        // Swapping only codes 1 and 2 makes the same recipe select the independent right-ear oracle.
        // The covariance uses all four codes and must not change its epoch selection.
        const int stimulus = raw->info.channelIndex("STI 014");
        if (stimulus < 0) {
            CHECK(false);
            return;
        }
        for (Eigen::Index t = 0; t < samples.cols(); ++t) {
            double& code = samples(stimulus, t);
            if (code == 1.0 || code == 2.0) {
                code = 3.0 - code;
            }
        }
        CHECK(save_raw(relabelled, raw->info, 25800, samples, raw->annotations));
    }
    const auto forward = call(client, "analyze.file.open", JSONObject{{"file", utf8_from_path(meg / "sample_audvis-meg-oct-6-fwd.fif")}})["ids"][0].to_std_string();
    const auto make = [&](const std::string& command, JSONObject options, const std::string& filename) {
        options.insert("file", utf8_from_path(dir / filename));
        const auto status = run_job(client, command, options);
        CHECK(status["state"].to_string() == "done");
        return status["result"]["id"].to_std_string();
    };
    const auto filtered = make("analyze.preprocess.filter", JSONObject{{"measurement", utf8_from_path(original)}, {"l_freq", 1.0}, {"h_freq", 40.0}}, "auditory_filt_raw.fif");
    const auto recording = make("analyze.preprocess.resample", JSONObject{{"measurement", filtered}, {"sfreq", 100.0}}, "auditory_100_raw.fif");
    const auto average = make("analyze.evoked.average", JSONObject{{"measurement", recording}, {"events", JSONArray{1}}, {"channels", "meg"}}, "auditory-ave.fif");
    const auto noise = make("analyze.covariance.compute", JSONObject{{"measurement", recording}, {"events", JSONArray{1, 2, 3, 4}}, {"channels", "meg"}}, "auditory-cov.fif");
    const auto inverse = make("analyze.inverse.make", JSONObject{{"measurement", average}, {"covariance", noise}, {"forward", forward}}, "auditory-inv.fif");
    const auto originalPeak = call(client, "analyze.results.apply_inverse")["peak"];
    const auto before = call(client, "analyze.history.list");
    const auto destination = dir / "comparison";
    const std::string command = "analyze.history.recompute";
    JSONObject params{{"measurement", utf8_from_path(original)}, {"result", inverse}, {"evoked", average}, {"covariance", noise}, {"forward", forward}, {"step", 1}, {"changes", JSONObject{{"h_freq", 30.0}}}, {"directory", utf8_from_path(destination)}};
    auto wrong = params;
    wrong["measurement"] = filtered;
    CHECK(run_job(client, command, wrong)["state"].to_string() == "failed");
    wrong = params;
    wrong["changes"] = JSONObject{{"file", utf8_from_path(original)}};
    CHECK(!client.call(command, wrong, 60s));
    const auto stale = call(client, command, params);
    call(client, "analyze.file.select", JSONObject{{"id", filtered}});
    CHECK(call(client, "app.job", JSONObject{{"job", stale["job"]}, {"wait_s", 600}}, 620s)["state"].to_string() == "failed");
    CHECK(!std::filesystem::exists(destination) && call(client, "analyze.history.list") == before);
    const auto cancelled = call(client, command, params);
    call(client, "app.cancel", JSONObject{{"job", cancelled["job"]}});
    CHECK(call(client, "app.job", JSONObject{{"job", cancelled["job"]}, {"wait_s", 600}}, 620s)["state"].to_string() == "cancelled");
    CHECK(!std::filesystem::exists(destination));
    const auto edited = run_job(client, command, params);
    if (edited["state"].to_string() != "done") {
        CHECK(false);
        return;
    }
    const auto& result = edited["result"];
    const auto& graph = result["processing"];
    CHECK(graph.to_array().size() == 6 && graph[2]["inputs"][0]["source_node"] == graph[1]["id"] && graph[3]["inputs"][0]["source_node"] == graph[1]["id"]);
    CHECK(graph[4]["inputs"][1]["source_node"] == graph[3]["id"] && graph[5]["inputs"][1]["source_node"] == graph[4]["id"]);
    CHECK(graph[4]["verification"]["provenance"]["input_hashes"]["measurement"] == graph[2]["output_sha256"]);
    CHECK(graph[4]["verification"]["provenance"]["input_hashes"]["covariance"] == graph[3]["output_sha256"]);
    CHECK(graph[3]["result"]["epochs"].to_integer() == 137 && graph[2]["result"]["nave"].to_integer() == 33);
    CHECK(graph[2]["result"]["epoch_samples"][24].to_integer() == 13354 && graph[2]["result"]["epoch_samples"][31].to_integer() == 15889);
    const auto ave = read_evoked(destination / "comparison-ave.fif", 0);
    const auto cov = read_cov(destination / "comparison-cov.fif");
    CHECK(ave && ave->info.ch_names.front() == "MEG 0113" && std::abs(ave->data(0, 31) - 4.5275829322e-12) < 1e-17);
    CHECK(cov && cov->nfree == 2876 && cov->names.front() == "MEG 0113" && std::abs(cov->data(0, 0) - 2.5346987522e-23) < 1e-28);
    const JSONObject peak{{"hemi", 0}, {"vertex", 66907}, {"label", "superiortemporal"}, {"position_mm", JSONArray{-40.8850174, -24.48256683, 31.604105}}, {"value", 23.4051741013}};
    check_peak("edited shared MEG branch", result["peak"], JSONObject{{"peak_sample", 31}, {"peak_time", 0.11}, {"peak", peak}});
    CHECK(call(client, "analyze.results.peak") == result["peak"]);
    CHECK(!client.call(command, params, 60s));
    const auto after = call(client, "analyze.history.list");
    const auto screen = shots / "mne_analyze_recomputed.png";
    CHECK(call(client, "ui.screenshot", JSONObject{{"width", 1600}, {"height", 1000}, {"file", utf8_from_path(screen)}})["width"].to_integer() == 1600);
    CHECK(!call(client, "edit.undo").is_null() && call(client, "analyze.history.list") == before && call(client, "analyze.results.peak") == originalPeak);
    CHECK(std::filesystem::exists(destination / "comparison-inv.fif"));
    CHECK(!call(client, "edit.redo").is_null() && call(client, "analyze.history.list") == after && call(client, "analyze.results.peak") == result["peak"]);
    params["result"] = result["inverse"];
    params["evoked"] = result["evoked"];
    params["covariance"] = result["covariance"];
    params["changes"] = JSONObject{{"h_freq", 40.0}};
    params["directory"] = utf8_from_path(dir / "back");
    const auto restored = run_job(client, command, params);
    CHECK(restored["state"].to_string() == "done" && restored["result"]["peak"] == originalPeak);

    // MNE-Python 1.13.2, same inclusive crop and FIFF boundaries: vary only the named operation.
    const auto downstream = [&](int step, const JSONObject& changes, const std::string& name, const JSONArray& reused, int vertex, int sampleIndex, double value) {
        auto edit = params;
        edit["step"] = step;
        edit["changes"] = changes;
        edit["directory"] = utf8_from_path(dir / name);
        const auto status = run_job(client, command, edit);
        const auto& branch = status["result"];
        if (status["state"].to_string() != "done") {
            CHECK(false);
            return JSONObject{};
        }
        CHECK(branch["reused"].to_array() == reused);
        CHECK(branch["processing"][2]["verification"]["provenance"]["input_hashes"]["measurement"] == branch["processing"][3]["verification"]["provenance"]["input_hashes"]["measurement"]);
        auto expected = peak;
        expected["vertex"] = vertex;
        expected["value"] = value;
        if (vertex == 70819) {
            expected["position_mm"] = JSONArray{-42.66230392, -20.73265076, 29.87286568};
        }
        check_peak(name, branch["peak"], JSONObject{{"peak_sample", sampleIndex}, {"peak_time", sampleIndex * 0.01 - 0.2}, {"peak", expected}});
        for (const auto& role : reused) {
            const int index = role.to_string() == "evoked" ? 2 : (role.to_string() == "covariance" ? 3 : 4);
            CHECK(branch["processing"][index] == graph[index]);
        }
        CHECK(!call(client, "edit.undo").is_null() && call(client, "analyze.results.peak") == originalPeak);
        return branch.to_object();
    };
    auto invalidEdit = params;
    invalidEdit["directory"] = utf8_from_path(dir / "invalid-edit");
    for (const auto& [number, change] : {std::pair{3, JSONObject{{"file", "unexpected-ave.fif"}}}, {4, JSONObject{{"overwrite", true}}}, {5, JSONObject{{"depth", 2}}}, {6, JSONObject{{"method", "sLORETA"}}}, {6, JSONObject{{"snr", 0}}}, {7, JSONObject{{"snr", 2}}}}) {
        invalidEdit["step"] = number;
        invalidEdit["changes"] = change;
        CHECK(!client.call(command, invalidEdit, 60s));
    }
    CHECK(!std::filesystem::exists(dir / "invalid-edit"));
    const auto otherEvent = downstream(3, JSONObject{{"events", JSONArray{2}}}, "right-ear", JSONArray{}, 70819, 30, 23.1734287642);
    CHECK(otherEvent["processing"][2]["result"]["nave"].to_integer() == 35);
    downstream(4, JSONObject{{"tmax", -0.05}}, "short-noise", JSONArray{}, 66907, 31, 23.8720874847);
    const auto shorter = read_cov(dir / "short-noise/short-noise-cov.fif");
    CHECK(shorter && shorter->nfree == 2191);
    downstream(5, JSONObject{{"depth", 0.5}}, "depth", JSONArray{"evoked", "covariance"}, 66907, 31, 23.5489497959);
    const auto snrBranch = downstream(6, JSONObject{{"snr", 2}}, "snr", JSONArray{"evoked", "covariance", "inverse"}, 70819, 31, 25.9164036592);
    CHECK(!call(client, "edit.redo").is_null() && call(client, "analyze.results.peak") == snrBranch["peak"]);
    const auto snrScript = utf8_from_path(dir / "snr.json");
    call(client, "analyze.history.export", JSONObject{{"result", snrBranch["inverse"]}, {"file", snrScript}});
    CHECK(read_json(dir / "snr.json")["steps"][5]["attributes"]["snr"].to_double() == 2);
    const auto snrReplay = run_job(client, "analyze.history.replay", JSONObject{{"measurement", utf8_from_path(original)}, {"script", snrScript}, {"forward", forward}, {"directory", utf8_from_path(dir / "repeat-snr")}});
    CHECK(snrReplay["state"].to_string() == "done" && snrReplay["result"]["peak"] == snrBranch["peak"]);

    const auto scriptPath = dir / "auditory-source.json";
    const auto exported = call(client, "analyze.history.export", JSONObject{{"result", result["inverse"]}, {"file", utf8_from_path(scriptPath)}});
    if (exported["steps"].to_integer() != 6) {
        CHECK(false);
        return;
    }
    const auto script = read_json(scriptPath);
    CHECK(!script.to_json().contains(utf8_from_path(dir)) && !script.to_json().contains("output_sha256"));
    CHECK(script["forward_sha256"] == graph[4]["verification"]["provenance"]["input_hashes"]["forward"]);
    CHECK(script["steps"][0]["attributes"]["h_freq"].to_double() == 30 && script["steps"][3]["attributes"]["events"].to_array() == JSONArray({1, 2, 3, 4}));

    const auto sourceRecipe = utf8_from_path(dir / "source-recipe.json");
    const auto savedSource = call(client, "analyze.recipe.save", JSONObject{{"result", result["inverse"]}, {"file", sourceRecipe}});
    CHECK(savedSource["inputs"].to_array() == JSONArray({"measurement", "forward"}));
    const auto portableSource = read_json(dir / "source-recipe.json");
    CHECK(portableSource["steps"] == script["steps"] && !portableSource.to_json().contains("sha256"));
    CHECK(!client.call("analyze.batch.run", JSONObject{{"recipe", sourceRecipe}, {"bids_root", utf8_from_path(dir)}, {"directory", utf8_from_path(dir / "forbidden-batch")}}, 60s));

    // Reset the document and remove the entire old branch. Only the original inputs may participate.
    const auto resetPeak = call(client, "analyze.sample.open")["peak"];
    CHECK(call(client, "analyze.history.list")["results"].to_array().empty());
    std::filesystem::remove_all(destination);
    const auto newForward = call(client, "analyze.file.open", JSONObject{{"file", utf8_from_path(meg / "sample_audvis-meg-oct-6-fwd.fif")}})["ids"][0];
    const auto folder = dir / "repeat";
    const std::string replay = "analyze.history.replay";
    JSONObject request{{"script", utf8_from_path(scriptPath)}, {"measurement", utf8_from_path(original)}, {"forward", newForward}, {"directory", utf8_from_path(folder)}};
    CHECK(!client.call(replay, request.without({"forward"}), 60s));
    auto sourceParams = request.without({"script"});
    sourceParams["recipe"] = sourceRecipe;
    sourceParams["directory"] = utf8_from_path(dir / "rebound");
    CHECK(!client.call("analyze.recipe.apply", sourceParams.without({"forward"}), 60s));
    auto wrongRole = sourceParams;
    wrongRole["covariance"] = newForward;
    CHECK(!client.call("analyze.recipe.apply", wrongRole, 60s));
    auto fixedOnly = request;
    fixedOnly["script"] = sourceRecipe;
    CHECK(!client.call(replay, fixedOnly, 60s));
    sourceParams["measurement"] = utf8_from_path(relabelled);
    const auto appliedSource = run_job(client, "analyze.recipe.apply", sourceParams);
    CHECK(appliedSource["state"].to_string() == "done");
    const auto& reboundPeak = appliedSource["result"]["peak"];
    auto expectedRight = peak;
    expectedRight["vertex"] = 70819;
    expectedRight["value"] = 23.17342876422334;
    expectedRight["position_mm"] = JSONArray{-42.66230392, -20.73265076, 29.87286568};
    check_peak("rebound right-ear recipe", reboundPeak, JSONObject{{"peak_sample", 30}, {"peak_time", 0.1}, {"peak", expectedRight}});
    CHECK(reboundPeak.to_object().without({"value"}) == otherEvent["peak"].to_object().without({"value"}));
    CHECK(near(reboundPeak["value"].to_double(), otherEvent["peak"]["value"].to_double(), 1e-5));
    CHECK(appliedSource["result"]["processing"][2]["result"]["nave"].to_integer() == 35);
    CHECK(appliedSource["result"]["processing"][3]["result"]["epochs"].to_integer() == 137);
    call(client, "analyze.history.export", JSONObject{{"result", appliedSource["result"]["inverse"]}, {"file", utf8_from_path(dir / "bound-source.json")}});
    const auto boundSource = read_json(dir / "bound-source.json");
    CHECK(boundSource["measurement_sha256"] != script["measurement_sha256"] && boundSource["forward_sha256"] == script["forward_sha256"]);
    CHECK(boundSource["steps"] == script["steps"]);
    sourceParams["measurement"] = utf8_from_path(original);
    CHECK(!call(client, "edit.undo").is_null() && call(client, "analyze.results.peak") == resetPeak && call(client, "analyze.history.list")["results"].to_array().empty());
    auto invalid = request;
    invalid["covariance"] = newForward;
    CHECK(!client.call(replay, invalid, 60s));
    invalid = request;
    invalid["measurement"] = newForward;
    CHECK(!client.call(replay, invalid, 60s));
    invalid = request;
    invalid["script"] = utf8_from_path(dir / "bad-source.json");
    const auto reject = [&](const JSONObject& changed) {
        std::ofstream(dir / "bad-source.json") << JSONDocument(changed).to_json();
        const auto response = client.call(replay, invalid, 60s);
        CHECK(!response && response.error().code == "invalid_params" && !std::filesystem::exists(folder));
    };
    reject(script.object().without({"forward_sha256"}));
    auto ambiguous = script.to_json();
    ambiguous.insert(ambiguous.find('{') + 1, "\"forward_sha256\":\"ignored\",");
    std::ofstream(dir / "bad-source.json") << ambiguous;
    CHECK(!client.call(replay, invalid, 60s));
    auto changed = script.object();
    auto operations = script["steps"].to_array();
    auto apply = operations[5].to_object();
    auto options = apply["attributes"].to_object();
    options["method"] = "sLORETA";
    apply["attributes"] = options;
    operations[5] = apply;
    changed["steps"] = operations;
    reject(changed);
    operations = script["steps"].to_array();
    auto build = operations[4].to_object();
    build["inputs"] = JSONArray{JSONObject{{"source_node", "estimate"}}};
    operations[4] = build;
    changed["steps"] = operations;
    reject(changed);
    changed = script.object();
    changed["forward_sha256"] = script["measurement_sha256"];
    std::ofstream(dir / "bad-source.json") << JSONDocument(changed).to_json();
    CHECK(run_job(client, replay, invalid)["state"].to_string() == "failed" && !std::filesystem::exists(folder));
    const auto pending = call(client, replay, request);
    call(client, "app.cancel", JSONObject{{"job", pending["job"]}});
    CHECK(call(client, "app.job", JSONObject{{"job", pending["job"]}, {"wait_s", 600}}, 620s)["state"].to_string() == "cancelled");
    CHECK(!std::filesystem::exists(folder) && call(client, "analyze.results.peak") == resetPeak);
    const auto repeated = run_job(client, replay, request);
    if (repeated["state"].to_string() != "done") {
        CHECK(false);
        return;
    }
    const auto& rebuilt = repeated["result"];
    check_peak("replayed shared MEG branch", rebuilt["peak"], JSONObject{{"peak_sample", 31}, {"peak_time", 0.11}, {"peak", peak}});
    CHECK(rebuilt["peak"] == result["peak"] && rebuilt["processing"][2]["result"] == graph[2]["result"] && rebuilt["processing"][3]["result"] == graph[3]["result"]);
    const auto repeatedAve = read_evoked(folder / "repeat-ave.fif", 0);
    const auto repeatedCov = read_cov(folder / "repeat-cov.fif");
    CHECK(ave && repeatedAve && repeatedAve->info.ch_names == ave->info.ch_names && repeatedAve->data == ave->data);
    CHECK(cov && repeatedCov && repeatedCov->names == cov->names && repeatedCov->nfree == 2876 && repeatedCov->data == cov->data);
    CHECK(call(client, "ui.screenshot", JSONObject{{"width", 1600}, {"height", 1000}, {"file", utf8_from_path(shots / "mne_analyze_replayed.png")}})["width"].to_integer() == 1600);
    CHECK(!call(client, "edit.undo").is_null() && call(client, "analyze.results.peak") == resetPeak && call(client, "analyze.history.list")["results"].to_array().empty());
    CHECK(!call(client, "edit.redo").is_null() && call(client, "analyze.results.peak") == result["peak"]);

    const auto project = utf8_from_path(dir / "repeat.mna");
    CHECK(!call(client, "analyze.project.write", JSONObject{{"file", project}}).is_null());
    call(client, "analyze.sample.open");
    call(client, "analyze.file.open", JSONObject{{"file", project}});
    const auto reopened = call(client, "analyze.history.list");
    std::string reopenedId;
    for (const auto& entry : reopened["results"].to_array()) {
        if (entry["file"].to_string().ends_with("repeat-inv.fif")) {
            reopenedId = entry["id"].to_std_string();
        }
    }
    CHECK(!reopenedId.empty());
    call(client, "analyze.history.export", JSONObject{{"result", reopenedId}, {"file", utf8_from_path(dir / "roundtrip.json")}});
    CHECK(read_json(dir / "roundtrip.json").object() == script.object());

    // An empty-room recording has a different clock: preserve its covariance as an external input.
    const auto room = make("analyze.covariance.compute", JSONObject{{"measurement", utf8_from_path(meg / "ernoise_raw.fif")}, {"source", "raw"}, {"regularize", false}, {"reject", JSONObject{{"grad", 4000e-13}, {"mag", 4e-12}}}}, "room-cov.fif");
    check_covariance("independent noise", dir / "room-cov.fif", read_json(COOKBOOK_ORACLE_FILE)["covariance_empty_room"]);
    const auto forwardId = call(client, "analyze.file.open", JSONObject{{"file", utf8_from_path(meg / "sample_audvis-meg-oct-6-fwd.fif")}})["ids"][0];
    changed = script.object();
    operations = script["steps"].to_array();
    operations.remove_at(3);
    changed["steps"] = operations;
    const auto histories = call(client, "analyze.history.list");
    for (const auto& entry : histories["results"].to_array()) {
        if (entry["id"].to_string() == room) {
            changed["covariance_sha256"] = entry["processing"][0]["output_sha256"];
        }
    }
    CHECK(changed.contains("covariance_sha256"));
    std::ofstream(dir / "room.json") << JSONDocument(changed).to_json();
    request["script"] = utf8_from_path(dir / "room.json");
    request["directory"] = utf8_from_path(dir / "independent");
    request["forward"] = forwardId;
    CHECK(!client.call(replay, request, 60s));
    request["covariance"] = room;
    const auto independent = run_job(client, replay, request);
    CHECK(independent["state"].to_string() == "done" && independent["result"]["covariance"].to_string() == room);
    CHECK(!std::filesystem::exists(dir / "independent/independent-cov.fif"));
    call(client, "analyze.history.export", JSONObject{{"result", independent["result"]["inverse"]}, {"file", utf8_from_path(dir / "external.json")}});
    CHECK(read_json(dir / "external.json").object() == changed);
    const auto independentRecipe = utf8_from_path(dir / "room-recipe.json");
    const auto roomSaved = call(client, "analyze.recipe.save", JSONObject{{"result", independent["result"]["inverse"]}, {"file", independentRecipe}});
    CHECK(roomSaved["inputs"].to_array() == JSONArray({"measurement", "forward", "covariance"}));
    sourceParams["recipe"] = independentRecipe;
    sourceParams["forward"] = forwardId;
    sourceParams["directory"] = utf8_from_path(dir / "rebound-room");
    CHECK(!client.call("analyze.recipe.apply", sourceParams, 60s));
    sourceParams["covariance"] = room;
    const auto withRoom = run_job(client, "analyze.recipe.apply", sourceParams);
    CHECK(withRoom["state"].to_string() == "done" && withRoom["result"]["peak"] == independent["result"]["peak"]);
    CHECK(withRoom["result"]["covariance"].to_string() == room && !std::filesystem::exists(dir / "rebound-room/rebound-room-cov.fif"));
    CHECK(!call(client, "edit.undo").is_null() && is_open(client, room));
    CHECK(!call(client, "edit.undo").is_null() && is_open(client, room));
}

/** The analyze.preprocess.* jobs on the truncated sample recording: their files equal the library's results, undo. */
void check_preprocess(ControlClient& client, const std::filesystem::path& dir)
{
    const std::filesystem::path raw = resource_path("data") / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
    const JSONValue file = call(client, "analyze.file.open", JSONObject{{"file", utf8_from_path(raw)}});
    CHECK(file["kind"].to_std_string() == "raw");
    Expected<Raw> input = read_raw(raw);
    CHECK(input.has_value());
    if (!input) {
        return;
    }
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    CHECK(input->read_raw_segment(data, times, input->first_samp, input->last_samp));
    const Info& info = input->info;
    const std::vector<int> picks = data_channel_picks(info, true);

    // With first_samp 12900, the BAD interval at absolute sample 14826 excludes just one good epoch.
    const auto annotated = dir / "annotated_raw.fif";
    Annotations annotations;
    annotations.append(14826.0 / info.sfreq, 0.01, "bAd_movement");
    CHECK(save_raw(annotated, info, input->first_samp, data, annotations).has_value());
    for (const auto& [command, suffix] : {std::pair{"analyze.evoked.average", "-ave.fif"}, {"analyze.covariance.compute", "-cov.fif"}}) {
        JSONObject params{{"measurement", utf8_from_path(annotated)}, {"events", JSONArray{1, 1}}, {"file", utf8_from_path(dir / (std::string("annotated") + suffix))}};
        const auto duplicate = client.call(command, params, 60s);
        CHECK(!duplicate && duplicate.error().code == "invalid_params");
        params["events"] = JSONArray{1, 2, 3, 4};
        const auto status = run_job(client, command, params);
        CHECK(status["state"].to_string() == "done");
        const auto& result = status["result"];
        if (std::string_view(suffix) == "-ave.fif") {
            const JSONArray accepted{14172, 14385, 14609, 15012, 15225, 15419, 15620, 15832, 16050, 16259, 16467, 16662, 16856, 17478, 17714, 17925, 18105, 18288, 18503, 18730};
            CHECK(result["epoch_samples"].to_array() == accepted && result["nave"].to_int() == 20);
        } else {
            CHECK(result["epochs"].to_int() == 20);
        }
    }

    // analyze.preprocess.filter: raw.filter(1, 40) with MNE-Python's FIR defaults; undone and redone
    const JSONValue filtered = run_job(client, "analyze.preprocess.filter",
                                       JSONObject{{"measurement", utf8_from_path(raw)}, {"l_freq", 1.0}, {"h_freq", 40.0}, {"file", utf8_from_path(dir / "trunc_filt_raw.fif")}});
    CHECK(filtered["state"].to_std_string() == "done");
    const std::string filteredId = filtered["result"]["id"].to_std_string();
    CHECK(is_open(client, filteredId));
    Eigen::MatrixXd expected = data;
    {
        Matrix<double> block(picks.size(), data.cols());
        for (Eigen::Index t = 0; t < data.cols(); ++t) {
            for (std::size_t k = 0; k < picks.size(); ++k) {
                block[k, t] = data(picks[k], t);
            }
        }
        block = filter_raw(block, info.sfreq, RawFilter{.highpass = 1.0, .lowpass = 40.0, .notch = {}, .active = true});
        for (Eigen::Index t = 0; t < data.cols(); ++t) {
            for (std::size_t k = 0; k < picks.size(); ++k) {
                expected(picks[k], t) = block[k, t];
            }
        }
    }
    const double filterError = raw_difference(dir / "trunc_filt_raw.fif", expected, picks);
    std::printf("analyze.preprocess.filter: largest deviation %.3g of the library's filter\n", filterError);
    CHECK(filterError < 1e-6);
    CHECK(!call(client, "edit.undo").is_null());
    CHECK(!is_open(client, filteredId));
    CHECK(!call(client, "edit.redo").is_null());
    CHECK(call(client, "analyze.files")["files"].to_array(JSONArray()).size() >= 2);
    check_processing_history(client, dir, raw, filteredId);
    CHECK(client.call("analyze.preprocess.filter", JSONObject{{"measurement", utf8_from_path(raw)}, {"h_freq", 0.0}}, 60s).error().code == "invalid_params");
    CHECK(client.call("analyze.preprocess.filter", JSONObject{{"measurement", utf8_from_path(raw)}, {"method", "fft"}}, 60s).error().code == "invalid_params");
    // A band above the Nyquist frequency of the recording (sampled at 300 Hz) is refused before a job reads it
    const CommandOutcome aboveNyquist = client.call("analyze.preprocess.filter", JSONObject{{"measurement", utf8_from_path(raw)}, {"h_freq", 200.0}}, 60s);
    CHECK(!aboveNyquist && aboveNyquist.error().code == "invalid_params" && aboveNyquist.error().hint.contains("Hz"));
    // A calibration that is not there is refused before the job (it failed only in the job, after the answer)
    const CommandOutcome noCalibration =
        client.call("analyze.preprocess.maxwell", JSONObject{{"measurement", utf8_from_path(raw)}, {"calibration", utf8_from_path(dir / "none.dat")}, {"file", utf8_from_path(dir / "none_sss_raw.fif")}}, 60s);
    CHECK(!noCalibration && noCalibration.error().code == "not_found" && noCalibration.error().hint.contains("sss_cal_mgh.dat"));
    CHECK(!std::filesystem::exists(dir / "none_sss_raw.fif"));
    // Raw data that is not there is refused before the job of every preprocessing command (no job started)
    for (const char* id : {"analyze.preprocess.filter", "analyze.preprocess.resample", "analyze.preprocess.maxwell", "analyze.preprocess.ssp", "analyze.preprocess.ica",
                           "analyze.preprocess.interpolate_bads"}) {
        const CommandOutcome noRaw = client.call(id, JSONObject{{"measurement", utf8_from_path(dir / "none_raw.fif")}, {"file", utf8_from_path(dir / "none_out_raw.fif")}}, 60s);
        CHECK(!noRaw && noRaw.error().code == "not_found" && noRaw.error().hint.contains("analyze.files"));
    }
    CHECK(!std::filesystem::exists(dir / "none_out_raw.fif"));
    // So are the files of the covariance, the average, the forward solution and the inverse operator
    const std::string none = utf8_from_path(dir / "none.fif");
    for (const auto& [id, key] : {std::pair{"analyze.covariance.compute", "measurement"}, std::pair{"analyze.evoked.average", "measurement"},
                                  std::pair{"analyze.forward.compute", "source_space"}, std::pair{"analyze.inverse.make", "forward"}, std::pair{"analyze.inverse.make", "covariance"}}) {
        JSONObject params{{key, none}, {"file", utf8_from_path(dir / "none_out-cov.fif")}};
        if (key == std::string_view("measurement")) {
            params.insert("events", JSONArray{1});
        }
        const CommandOutcome missing = client.call(id, params, 60s);
        CHECK(!missing && missing.error().code == "not_found" && missing.error().message.contains(key) && missing.error().hint.contains("analyze.files"));
    }
    // Cancelled, a preprocessing job ends at its next step and writes nothing (it ran to the end and wrote its file)
    const JSONValue cancelling = call(client, "analyze.preprocess.filter",
                                      JSONObject{{"measurement", utf8_from_path(raw)}, {"l_freq", 1.0}, {"h_freq", 40.0}, {"file", utf8_from_path(dir / "trunc_cancelled_raw.fif")}});
    CHECK(!call(client, "app.cancel", JSONObject{{"job", cancelling["job"]}}).is_null());
    const JSONValue cancelledFilter = call(client, "app.job", JSONObject{{"job", cancelling["job"]}, {"wait_s", 120}}, 130s);
    CHECK(cancelledFilter["state"].to_std_string() == "cancelled" && !cancelledFilter["error"]["hint"].to_std_string().empty());
    CHECK(!std::filesystem::exists(dir / "trunc_cancelled_raw.fif"));
    const JSONValue iir = run_job(client, "analyze.preprocess.filter", JSONObject{{"measurement", utf8_from_path(raw)}, {"l_freq", 1.0}, {"h_freq", 40.0}, {"method", "iir"}, {"notch", JSONArray{60.0}}, {"file", utf8_from_path(dir / "trunc_iir_raw.fif")}});
    CHECK(iir["state"].to_std_string() == "done" && iir["result"]["padlen"].to_integer() > 0);
    // Any design of the filter designer, as MNE Browse stores it: a causal Blackman FIR of minimum phase
    const JSONObject minimumDesign{{"family", "fir_window"}, {"window", "blackman"}, {"phase", "minimum"}};
    const JSONValue minimum = run_job(client, "analyze.preprocess.filter",
                                      JSONObject{{"measurement", utf8_from_path(raw)}, {"l_freq", 0.5}, {"h_freq", 40.0}, {"design", minimumDesign}, {"file", utf8_from_path(dir / "trunc_min_raw.fif")}});
    CHECK(minimum["state"].to_std_string() == "done" && minimum["result"]["design"].to_std_string().starts_with("FIR, window method (firwin), Blackman window"));
    {
        RawFilter settings;
        settings.highpass = 0.5;
        settings.lowpass = 40.0;
        settings.design.window = FilterWindow::Blackman;
        settings.design.phase = FilterPhase::Minimum;
        Matrix<double> block(picks.size(), data.cols());
        for (Eigen::Index t = 0; t < data.cols(); ++t) {
            for (std::size_t k = 0; k < picks.size(); ++k) {
                block[k, t] = data(picks[k], t);
            }
        }
        block = filter_raw(block, info.sfreq, settings);
        Eigen::MatrixXd minimumExpected = data;
        for (Eigen::Index t = 0; t < data.cols(); ++t) {
            for (std::size_t k = 0; k < picks.size(); ++k) {
                minimumExpected(picks[k], t) = block[k, t];
            }
        }
        CHECK(raw_difference(dir / "trunc_min_raw.fif", minimumExpected, picks) < 1e-6);
    }
    CHECK(client.call("analyze.preprocess.filter", JSONObject{{"measurement", utf8_from_path(raw)}, {"design", JSONObject{{"family", "chebyshev"}}}}, 60s).error().code ==
          "invalid_params");

    // analyze.preprocess.resample: raw.resample(100)
    const JSONValue resampled = run_job(client, "analyze.preprocess.resample", JSONObject{{"measurement", utf8_from_path(raw)}, {"sfreq", 100.0}, {"file", utf8_from_path(dir / "trunc_resamp_raw.fif")}});
    CHECK(resampled["state"].to_std_string() == "done" && resampled["result"]["sfreq"].to_double() == 100.0);
    CHECK(resampled["result"]["n_times"].to_integer() == Resample::resampledLength(data.cols(), 100.0, info.sfreq));
    const JSONValue polyphase = run_job(client, "analyze.preprocess.resample",
                                        JSONObject{{"measurement", utf8_from_path(raw)}, {"sfreq", 200.0}, {"method", "polyphase"}, {"file", utf8_from_path(dir / "trunc_poly_raw.fif")}});
    CHECK(polyphase["state"].to_std_string() == "done" && polyphase["result"]["sfreq"].to_double() == 200.0);

    // analyze.preprocess.maxwell: the bad channels found (MEG 2443, the known bad one) and SSS
    const JSONValue sss = run_job(client, "analyze.preprocess.maxwell",
                                  JSONObject{{"measurement", utf8_from_path(raw)}, {"duration", 2.0}, {"file", utf8_from_path(dir / "trunc_sss_raw.fif")}});
    CHECK(sss["state"].to_std_string() == "done");
    bool found2443 = false;
    for (const JSONValue& noisy : sss["result"]["noisy"].to_array(JSONArray())) {
        found2443 = found2443 || noisy.to_std_string() == "MEG 2443";
    }
    std::printf("analyze.preprocess.maxwell: noisy %s\n", compact(sss["result"]["noisy"]).c_str());
    CHECK(found2443);
    CHECK(sss["result"]["n_use_in"].to_integer() > 0);
    const JSONValue tsss = run_job(client, "analyze.preprocess.maxwell", JSONObject{{"measurement", utf8_from_path(raw)}, {"find_bads", false}, {"st_duration", 10.0}, {"file", utf8_from_path(dir / "trunc_tsss_raw.fif")}});
    CHECK(tsss["state"].to_std_string() == "done" && tsss["result"]["tsss"].to_bool());

    // analyze.preprocess.ssp: the ECG projectors
    const JSONValue projs = run_job(client, "analyze.preprocess.ssp", JSONObject{{"measurement", utf8_from_path(raw)}, {"kind", "ecg"}, {"file", utf8_from_path(dir / "trunc_ecg-proj.fif")}});
    CHECK(projs["state"].to_std_string() == "done" && projs["result"]["projectors"].to_array(JSONArray()).size() == 2);
    CHECK(projs["result"]["events"].to_integer() > 10);
    CHECK(client.call("analyze.preprocess.ssp", JSONObject{{"measurement", utf8_from_path(raw)}, {"kind", "emg"}}, 60s).error().code == "invalid_params");
    const JSONValue eogProjs = run_job(client, "analyze.preprocess.ssp", JSONObject{{"measurement", utf8_from_path(raw)}, {"kind", "eog"}, {"n_eeg", 1}, {"reject", true}, {"file", utf8_from_path(dir / "trunc_eog-proj.fif")}});
    CHECK(eogProjs["state"].to_std_string() == "done" && eogProjs["result"]["projectors"].to_array(JSONArray()).size() == 3);

    // analyze.preprocess.ica: the EOG component found and removed, its topography on the frontal sensors
    const JSONValue ica = run_job(client, "analyze.preprocess.ica", JSONObject{{"measurement", utf8_from_path(raw)}, {"file", utf8_from_path(dir / "trunc_ica_raw.fif")}});
    CHECK(ica["state"].to_std_string() == "done");
    std::printf("analyze.preprocess.ica: eog %s ecg %s components %s\n", compact(ica["result"]["eog"]).c_str(), compact(ica["result"]["ecg"]).c_str(),
                compact(ica["result"]["components"]).c_str());
    CHECK(!ica["result"]["eog"].to_array(JSONArray()).empty());
    // D45: the EOG component peaks on the frontal EEG electrodes
    bool frontal = false;
    for (const JSONValue& component : ica["result"]["components"].to_array(JSONArray())) {
        if (component["index"].to_integer() != ica["result"]["eog"].to_array(JSONArray()).at(0).to_integer()) {
            continue;
        }
        for (const JSONValue& peak : component["peaks"].to_array(JSONArray())) {
            const std::string name = peak.to_std_string();
            frontal = frontal || name == "EEG 001" || name == "EEG 002" || name == "EEG 003" || name == "EEG 004" || name == "EEG 005";
        }
    }
    CHECK(frontal);
    const JSONValue infomax = run_job(client, "analyze.preprocess.ica", JSONObject{{"measurement", utf8_from_path(raw)}, {"method", "extended-infomax"}, {"n_components", 10}, {"ecg_method", "ctps"}, {"find_eog", false}, {"exclude", JSONArray{9}}, {"file", utf8_from_path(dir / "trunc_infomax_raw.fif")}});
    CHECK(infomax["state"].to_std_string() == "done" && infomax["result"]["n_components"].to_integer() == 10);
    CHECK(client.call("analyze.preprocess.ica", JSONObject{{"measurement", utf8_from_path(raw)}, {"ecg_method", "slope"}}, 60s).error().code == "invalid_params");
    CHECK(client.call("analyze.preprocess.ica", JSONObject{{"measurement", utf8_from_path(raw)}, {"method", "picard"}}, 60s).error().code == "invalid_params");

    // analyze.preprocess.interpolate_bads: EEG 053 from the other EEG channels
    const JSONValue interpolated = run_job(client, "analyze.preprocess.interpolate_bads", JSONObject{{"measurement", utf8_from_path(raw)}, {"file", utf8_from_path(dir / "trunc_interp_raw.fif")}});
    CHECK(interpolated["state"].to_std_string() == "done");
    CHECK(interpolated["result"]["interpolated"].to_array(JSONArray()).size() == 1 && interpolated["result"]["interpolated"].to_array(JSONArray()).at(0).to_std_string() == "EEG 053");
    Info interpolatedInfo = info;
    Eigen::MatrixXd interpolatedData = data;
    CHECK(interpolate_bads(interpolatedInfo, interpolatedData).has_value());
    const double interpolationError = raw_difference(dir / "trunc_interp_raw.fif", interpolatedData, {info.channelIndex("EEG 053")});
    CHECK(interpolationError < 1e-6);
    CHECK(client.call("analyze.preprocess.interpolate_bads", JSONObject{{"measurement", utf8_from_path(raw)}, {"file", utf8_from_path(dir / "trunc_interp_raw.fif")}}, 60s)
              .error()
              .code == "exists");
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char** argv)
{
    // The part to check (each runs as a test of its own); all of them without an argument
    const std::string part = argc > 1 ? std::string(argv[1]) : std::string("all");
    if (part != "all" && part != "results" && part != "anatomy" && part != "cookbook" && part != "preprocess") {
        std::fprintf(stderr, "test_analyze_headless [results|anatomy|cookbook|preprocess]: unknown part '%s'\n", part.c_str());
        return 2;
    }
    const auto checks = [&part](const char* name) {
        return part == "all" || part == name;
    };
    const TemporaryDirectory dir("test_analyze_headless");
    const JSONDocument oracle = read_json(ORACLE_FILE);
    const std::filesystem::path sample = resource_path("data") / "MNE-sample-data";
    // The application finds the sample data through the environment it inherits
#ifdef _WIN32
    _putenv_s("MNE_DATASETS_SAMPLE_PATH", utf8_from_path(sample.parent_path()).c_str());
#else
    setenv("MNE_DATASETS_SAMPLE_PATH", utf8_from_path(sample.parent_path()).c_str(), 1);
#endif

    const std::vector<std::string> args{"--headless", "--control"};
    const Expected<std::int64_t> pid = start_detached_process(MNE_ANALYZE_EXECUTABLE, args, dir.path() / "mne_analyze.log");
    CHECK(pid.has_value());
    const std::optional<ApplicationInstance> instance = pid ? instance_of(*pid) : std::nullopt;
    CHECK(instance.has_value());
    if (!instance) {
        std::fprintf(stderr, "mne_analyze --headless did not start\n");
        return 1;
    }
    EngineExpected<std::unique_ptr<ControlClient>> connected = ControlClient::connect(*instance, "test_analyze_headless", ControlClientKind::Operator, 10s);
    CHECK(connected.has_value());
    if (!connected) {
        return 1;
    }
    ControlClient& client = **connected;

    // The registry: the analyze.* commands are served
    const JSONValue commands = call(client, "ui.commands");
    bool served = false;
    for (const JSONValue& command : commands["commands"].to_array(JSONArray())) {
        served = served || command["id"].to_std_string() == "analyze.sample.open";
    }
    CHECK(served);

    const char* figures = std::getenv("MNE_CPP_FIGURE_DIR");
    const std::filesystem::path shots = figures != nullptr && *figures != '\0' ? path_from_utf8(figures) : dir.path();
    std::filesystem::create_directories(shots);

    // The sample data with the dSPM of the MEG inverse operator; the brain drawn at once shows it (the estimate loads
    // on its own thread, and a screenshot waits for it rather than drawing the bare cortex)
    const JSONValue opened = call(client, "analyze.sample.open");
    check_peak("MEG inverse", opened["peak"], JSONValue(oracle.object()));
    const std::filesystem::path openedShot = shots / "mne_analyze_headless_sample_open.png";
    CHECK(call(client, "ui.screenshot", JSONObject{{"tile", "brain"}, {"width", 900}, {"height", 700}, {"file", utf8_from_path(openedShot)}})["width"].to_integer() == 900);
    const int coloured = estimate_pixels(openedShot);
    std::printf("brain right after analyze.sample.open: %d pixels of the estimate's colours\n", coloured);
    CHECK(coloured > 5000);
    const JSONValue status = call(client, "analyze.status");
    CHECK(status["head_to_mri"].to_std_string() == "sample_audvis_raw-trans.fif");

    if (checks("results")) {
        // The MEG and EEG inverse operator, applied to the same response
        const std::filesystem::path megEeg = sample / "MEG" / "sample" / "sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
        const JSONValue file = call(client, "analyze.file.open", JSONObject{{"file", utf8_from_path(megEeg)}});
        CHECK(file["kind"].to_std_string() == "inverse");
        const JSONValue applied = call(client, "analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}, {"snr", 3.0}, {"condition", 0}});
        CHECK(applied["method"].to_std_string() == "dSPM" && applied["condition"].to_std_string() == "Left Auditory");
        CHECK(applied["sources"].to_integer() == oracle["meg_eeg"]["nsource"].to_integer());
        check_peak("MEG and EEG inverse", applied["peak"], oracle["meg_eeg"]);

        // A view command and its undo, as the window's controls run them
        CHECK(!call(client, "analyze.view.surface", JSONObject{{"surface", "pial"}}).is_null());
        CHECK(call(client, "analyze.view.state")["surface"].to_std_string() == "pial");
        CHECK(!call(client, "edit.undo").is_null());
        CHECK(call(client, "analyze.view.state")["surface"].to_std_string() == "inflated");

        // The window state behind the headless frame, and a screenshot of it
        const JSONValue inspected = call(client, "ui.inspect");
        CHECK(inspected["application"].to_std_string() == "mne_analyze" && inspected["state"]["step"].to_std_string() == "results");
        CHECK(inspected["state"]["tiles_shown"].to_bool());
        const std::filesystem::path shot = shots / "mne_analyze_headless_meg_eeg.png";
        const JSONValue screenshot = call(client, "ui.screenshot", JSONObject{{"width", 1600}, {"height", 1000}, {"file", utf8_from_path(shot)}});
        CHECK(screenshot["width"].to_integer() == 1600 && std::filesystem::exists(shot) && std::filesystem::file_size(shot) > 10000);
        std::printf("wrote %s\n", utf8_from_path(shot).c_str());
    }

    if (checks("anatomy")) {
        check_anatomy(client, dir.path(), shots);
        check_coreg(client, sample, dir.path(), shots);
    }
    if (checks("cookbook")) {
        check_cookbook(client, sample, dir.path(), shots);
        check_estimators(client, sample, dir.path());
    }
    if (checks("preprocess")) {
        check_preprocess(client, dir.path());
        check_source_branch(client, sample, dir.path(), shots);
    }

    // app.quit ends the process
    CHECK(!call(client, "app.quit").is_null());
    client.close();
    bool ended = false;
    for (int i = 0; i < 300 && !ended; ++i) {
        ended = !process_running(*pid);
        std::this_thread::sleep_for(100ms);
    }
    CHECK(ended);
    if (g_failures > 0) {
        std::ifstream log(dir.path() / "mne_analyze.log");
        std::fprintf(stderr, "%s\n%d check(s) failed\n", std::string((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>()).c_str(), g_failures);
        return 1;
    }
    std::printf("test_analyze_headless %s: all checks passed\n", part.c_str());
    return 0;
}
