//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_browse_core.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Qt-free core of MNE Browse and its browse.* commands, in process without a window: the processing
 *           against closed forms, the files it writes and reads, undo and redo of every edit, the session document,
 *           and on the MNE sample data the events, filter, projectors, averages and covariances against MNE-Python
 *           (data/browse_oracle.json), and MNE-Python's annotation files placed as raw.set_annotations places them
 *           (test_io_annotations_python/data/expected.json, written by MNE-Python).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <browse_commands.h>
#include <browse_filter_step.h>
#include <browse_sample_cache.h>
#include <browse_session.h>

#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/dsp/raw_processing.h>
#include <mne/dsp/raw_filter.h>
#include <mne/engine/command_registry.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_dir_node.h>
#include <mne/io/fiff/fiff_info_io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/command_history.h>
#include <mne/viz/forms/settings_form.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <fstream>
#include <iterator>
#include <numbers>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace std::chrono_literals;
using namespace mne;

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

std::filesystem::path data(const std::string& relative)
{
    return resource_path("data") / path_from_utf8(relative);
}

JSONDocument read_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

std::string read_text(const std::filesystem::path& path)
{
    std::ifstream in(path);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string read_bytes(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/** @return The result of the command, or null after printing the error and counting a failure. */
JSONValue run(viz::Application& application, std::string_view id, const JSONObject& params = {})
{
    const CommandOutcome outcome = application.run(id, params);
    if (!outcome) {
        std::fprintf(stderr, "%.*s: %s (%s)\n", static_cast<int>(id.size()), id.data(), outcome.error().message.c_str(), outcome.error().code.c_str());
        ++g_failures;
        return JSONValue();
    }
    return *outcome;
}

/** @return Whether the command fails. */
bool fails(viz::Application& application, std::string_view id, const JSONObject& params = {})
{
    return !application.run(id, params).has_value();
}

/** @return The largest absolute difference of @p got and @p want relative to the largest absolute value of @p want. */
double relative_difference(const Eigen::MatrixXd& got, const Eigen::MatrixXd& want)
{
    if (got.rows() != want.rows() || got.cols() != want.cols()) {
        return 1e300;
    }
    return (got - want).cwiseAbs().maxCoeff() / std::max(want.cwiseAbs().maxCoeff(), 1e-300);
}

Eigen::MatrixXd matrix_of(const JSONValue& rows)
{
    const JSONArray array = rows.to_array(JSONArray());
    if (array.size() == 0) {
        return {};
    }
    const JSONArray first = array.at(0).to_array(JSONArray());
    Eigen::MatrixXd matrix(static_cast<Eigen::Index>(array.size()), static_cast<Eigen::Index>(first.size()));
    for (std::size_t i = 0; i < array.size(); ++i) {
        const JSONArray row = array.at(i).to_array(JSONArray());
        for (std::size_t j = 0; j < row.size() && static_cast<Eigen::Index>(j) < matrix.cols(); ++j) {
            matrix(static_cast<Eigen::Index>(i), static_cast<Eigen::Index>(j)) = row.at(j).to_double();
        }
    }
    return matrix;
}

Eigen::RowVectorXd vector_of(const JSONValue& values)
{
    const JSONArray array = values.to_array(JSONArray());
    Eigen::RowVectorXd vector(static_cast<Eigen::Index>(array.size()));
    for (std::size_t i = 0; i < array.size(); ++i) {
        vector(static_cast<Eigen::Index>(i)) = array.at(i).to_double();
    }
    return vector;
}

void report(const std::string& name, double difference, double tolerance)
{
    std::printf("%-60s relative max |diff| %.2e (tolerance %.0e)\n", name.c_str(), difference, tolerance);
    CHECK(difference <= tolerance);
}

//=============================================================================================================
// Closed forms of the processing
//=============================================================================================================

void test_processing()
{
    // A 10 Hz sine passes a 1-40 Hz band-pass, a 60 Hz sine is removed by the notch, a constant by the high-pass
    const double sfreq = 1000.0;
    const int n = 20000;
    Eigen::MatrixXd data(3, n);
    for (int k = 0; k < n; ++k) {
        const double t = k / sfreq;
        data(0, k) = std::sin(2.0 * std::numbers::pi * 10.0 * t);
        data(1, k) = std::sin(2.0 * std::numbers::pi * 60.0 * t);
        data(2, k) = 1.0;
    }
    RawFilter filter{.highpass = 1.0, .lowpass = 40.0, .notch = {60.0}, .active = true};
    CHECK(raw_filter_problem(sfreq, filter).empty());
    const MatrixView<const double> inputSamples(data.data(), data.rows(), data.cols());
    const auto filtered = filter_raw(inputSamples, sfreq, filter);
    for (int k = n / 4; k < 3 * n / 4; ++k) {
        CHECK(std::abs(filtered[0, k] - data(0, k)) < 0.01);
        CHECK(std::abs(filtered[1, k]) < 0.01);
        CHECK(std::abs(filtered[2, k]) < 0.01);
    }
    const Expected<RawFilterDesign> designed = design_raw_filter(sfreq, filter);
    CHECK(designed.has_value() && designed->band && designed->notch);
    const auto kernel = designed->band->fir.view();
    CHECK(kernel.size() % 2 == 1 && kernel.size() > 1000);
    for (std::size_t i = 0; i < kernel.size() / 2; ++i) {
        CHECK(std::abs(kernel[i] - kernel[kernel.size() - i - 1]) < 1e-15); // zero phase
    }
    CHECK(raw_filter_margin(sfreq, filter) == static_cast<int>(kernel.size() + designed->notch->fir.size()));

    // One bin spans multiple processing blocks, including both recording edges.
    BrowseTraceInput input;
    input.first_sample = 1234;
    input.bins = 1;
    auto extrema = std::make_shared<Eigen::MatrixXd>(data);
    (*extrema)(2, 0) = -3.0;
    (*extrema)(2, n - 1) = 4.0;
    input.data = extrema;
    const auto overview = browse_overview(input);
    CHECK(overview && overview->minimum.col(0) == extrema->rowwise().minCoeff().cast<float>());
    CHECK(overview && overview->maximum.col(0) == extrema->rowwise().maxCoeff().cast<float>());

    // MNE's Hamming rule: ceil(3.3 / 0.001 * sfreq), rounded up to an odd tap count. Do not build this kernel.
    RawFilter longFilter;
    longFilter.highpass = 0.001;
    const std::string warning = browse_filter_warning(longFilter, 600.614990234375, 166800);
    CHECK(warning.find("1982031 taps") != std::string::npos && warning.find("166800 samples") != std::string::npos && warning.find("distortion") != std::string::npos);
    longFilter.design.family = FilterFamily::Butterworth;
    CHECK(browse_filter_warning(longFilter, sfreq, n).empty());
    longFilter.notch = {60.0};
    longFilter.notch_design.length = 20000;
    CHECK(browse_filter_warning(longFilter, sfreq, n).find("Notch FIR: about 20001 taps") != std::string::npos);
    CHECK(browse_filter_warning(longFilter, sfreq, n + 1).find("distortion") == std::string::npos);
    CHECK(browse_filter_warning(filter, sfreq, n).empty());

    // A band-stop (high-pass edge above the low-pass edge, as raw.filter): the 5 Hz sine passes, 25 Hz is removed
    RawFilter bandStop;
    bandStop.highpass = 40.0;
    bandStop.lowpass = 10.0;
    CHECK(raw_filter_problem(sfreq, bandStop).empty());
    Matrix<double> tones(2, n);
    for (int k = 0; k < n; ++k) {
        tones[0, k] = std::sin(2.0 * std::numbers::pi * 5.0 * k / sfreq);
        tones[1, k] = std::sin(2.0 * std::numbers::pi * 25.0 * k / sfreq);
    }
    const auto withoutBand = filter_raw(tones, sfreq, bandStop);
    for (int k = n / 4; k < 3 * n / 4; ++k) {
        CHECK(std::abs(withoutBand[0, k] - tones[0, k]) < 0.01);
        CHECK(std::abs(withoutBand[1, k]) < 0.01);
    }

    // An IIR design: a causal Butterworth delays, so its margin covers three times its ringing
    RawFilter iir = filter;
    iir.design.family = FilterFamily::Butterworth;
    iir.design.phase = FilterPhase::Forward;
    const Expected<RawFilterDesign> iirDesign = design_raw_filter(sfreq, iir);
    CHECK(iirDesign.has_value() && !iirDesign->band->is_fir());
    CHECK(raw_filter_margin(sfreq, iir) == 3 * iirDesign->band->padlen + static_cast<int>(iirDesign->notch->fir.size()));

    // What cannot be realised
    RawFilter swallowed;
    swallowed.highpass = 52.0;
    swallowed.lowpass = 48.0;
    CHECK(!raw_filter_problem(sfreq, swallowed).empty());
    CHECK(!raw_filter_problem(sfreq, RawFilter{.lowpass = 600.0}).empty());
    CHECK(!raw_filter_problem(sfreq, RawFilter{.notch = {700.0}}).empty());
    CHECK(raw_filter_problem(sfreq, RawFilter{}).empty());
    const auto unchanged = filter_raw(inputSamples, sfreq, RawFilter{});
    CHECK(unchanged.size() == inputSamples.size() && std::equal(data.data(), data.data() + data.size(), unchanged.data_handle()));

    // Fixed-length events as mne.make_fixed_length_events: start, step and the last full segment
    const Eigen::MatrixXi events = fixed_length_events(100, 1099, 100.0, 7, 0.0, std::nullopt, 2.0);
    CHECK(events.rows() == 5 && events.cols() == 3);
    CHECK(events(0, 0) == 100 && events(4, 0) == 900 && events(2, 2) == 7);
    const Eigen::MatrixXi stopped = fixed_length_events(100, 1099, 100.0, 1, 1.0, 5.0, 1.0);
    CHECK(stopped.rows() == 4 && stopped(0, 0) == 200);
}

//=============================================================================================================
// The commands on the short sample recording
//=============================================================================================================

void test_commands(const std::filesystem::path& dir)
{
    const std::filesystem::path raw = data("mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif");
    viz::Application application(browse_application_description(), dir / "settings");
    BrowseSession session;
    BrowseCommands commands(application, session);
    std::string stepped;
    commands.set_step_listener([&](const std::string& step) { stepped = step; });
    std::vector<BrowseSession::Change> changes;
    const int listener = session.add_listener([&](BrowseSession::Change change) { changes.push_back(change); });

    // The registry: browse.* commands with their schemas
    CHECK(application.registry().list("browse.").size() >= 50);
    CHECK(browse_steps().size() >= 5);
    CHECK(browse_application_description().title == "MNE Browse");

    // Without a recording the data commands fail and say why
    CHECK(fails(application, "browse.info") == false);
    CHECK(!run(application, "browse.info")["open"].to_bool(true));
    CHECK(fails(application, "browse.events.find"));
    CHECK(fails(application, "browse.average"));
    CHECK(fails(application, "browse.open", JSONObject{{"file", utf8_from_path(dir / "missing_raw.fif")}}));
    // A file that does not exist is not_found, with a hint
    const CommandOutcome missing = application.run("browse.open", JSONObject{{"file", utf8_from_path(dir / "missing_raw.fif")}});
    CHECK(!missing && missing.error().code == "not_found" && !missing.error().hint.empty());

    // Open
    const JSONValue info = run(application, "browse.open", JSONObject{{"file", utf8_from_path(raw)}});
    CHECK(info["channels"].to_integer() == 376 && info["first_sample"].to_integer() == 12900);
    CHECK(info["events"]["count"].to_integer() == 25); // sample_audvis_trunc_raw-eve.fif is not there: found in STI 014
    CHECK(session.is_open() && std::ranges::find(changes, BrowseSession::Change::Recording) != changes.end());
    CHECK(session.selections().size() > 10 && !session.layout().empty());
    for (const auto& selection : session.selections()) {
        CHECK(selection.first == std::string(trimmed(selection.first)));
    }

    // View, scroll, pages, selection, scales, display
    CHECK(run(application, "browse.view", JSONObject{{"start", 2.0}, {"duration", 5.0}})["start"].to_double() == 2.0);
    CHECK(run(application, "browse.scroll", JSONObject{{"pages", 1}})["start"].to_double() == 7.0);
    CHECK(!run(application, "browse.page.next").is_null() && session.view().start == 12.0);
    CHECK(!run(application, "browse.page.previous").is_null() && session.view().start == 7.0);
    CHECK(run(application, "browse.scroll", JSONObject{{"seconds", 1000.0}})["start"].to_double() == 20.002830757373932 - 5.0 ||
          session.view().start + session.view().duration <= session.samples() / session.sfreq() + 1e-9);
    CHECK(run(application, "browse.selection", JSONObject{{"name", "Left-temporal"}})["channels"].to_integer() > 10);
    CHECK(fails(application, "browse.selection", JSONObject{{"name", "Nowhere"}}));
    CHECK(run(application, "browse.scales", JSONObject{{"grad", 200.0}})["grad"].to_double() == 200.0);
    CHECK(run(application, "browse.display", JSONObject{{"butterfly", true}, {"hide_bads", true}})["butterfly"].to_bool());
    CHECK(session.view().butterfly && session.view().hide_bads);
    run(application, "browse.display", JSONObject{{"butterfly", false}, {"hide_bads", false}});
    CHECK(!session.view().butterfly && !session.view().hide_bads);
    CHECK(run(application, "browse.step", JSONObject{{"step", "average"}})["step"].to_std_string() == "average");
    CHECK(stepped == "average" && commands.step() == "average");
    CHECK(fails(application, "browse.step", JSONObject{{"step", "nowhere"}}));

    // Data as the traces show it
    const JSONValue shown = run(application, "browse.data", JSONObject{{"start", 1.0}, {"duration", 0.1}, {"channels", JSONArray{"MEG 0111", "EEG 001"}}});
    CHECK(shown["channels"].to_array(JSONArray()).size() == 2 && shown["first_sample"].to_integer() == 12900 + 300);
    const Eigen::MatrixXd traces = matrix_of(shown["data"]);
    const Eigen::MatrixXd segment = session.segment(13200, 13200 + static_cast<int>(traces.cols()) - 1);
    const int megRow = session.info().channelIndex("MEG 0111");
    CHECK(traces.cols() > 20 && std::abs(traces(0, 0) - segment(megRow, 0)) < 1e-25);
    CHECK(fails(application, "browse.data", JSONObject{{"start", 1.0}, {"duration", 0.1}, {"channels", JSONArray{"NOPE"}}}));

    // Bad channels: mark, undo, redo, replace, the text file of mne_browse_raw
    CHECK(session.bads() == StringList({"MEG 2443", "EEG 053"}));
    run(application, "browse.bads.set", JSONObject{{"channel", "MEG 0113"}, {"bad", true}});
    CHECK(session.bads().size() == 3);
    run(application, "edit.undo");
    CHECK(session.bads().size() == 2);
    run(application, "edit.redo");
    CHECK(session.bads().size() == 3);
    CHECK(fails(application, "browse.bads.set", JSONObject{{"channel", "NOPE"}, {"bad", true}}));
    const std::filesystem::path badsFile = dir / "bads.txt";
    run(application, "browse.bads.save", JSONObject{{"file", utf8_from_path(badsFile)}});
    CHECK(read_text(badsFile) == "MEG 2443\nEEG 053\nMEG 0113\n");
    run(application, "browse.bads.replace", JSONObject{{"channels", JSONArray{"EEG 001"}}});
    CHECK(session.bads() == StringList({"EEG 001"}));
    run(application, "browse.bads.load", JSONObject{{"file", utf8_from_path(badsFile)}});
    CHECK(session.bads().size() == 3);
    run(application, "edit.undo");
    CHECK(session.bads() == StringList({"EEG 001"}));
    run(application, "edit.undo");
    CHECK(session.bads().size() == 3);

    // Bad channels into the file itself (a copy), as mne_browse_raw's "Apply bad channels"
    const std::filesystem::path copy = dir / "copy_raw.fif";
    std::filesystem::copy_file(raw, copy);
    // Work that is not saved: opening another recording or closing is refused unless it is discarded. The bad
    // channels are those saved above again, so they are not unsaved work until they change
    CHECK(session.unsaved().empty() || session.unsaved().front().first != "Bad channels");
    run(application, "browse.bads.set", JSONObject{{"channel", "EEG 001"}, {"bad", true}});
    CHECK(!session.unsaved().empty());
    CHECK(fails(application, "browse.open", JSONObject{{"file", utf8_from_path(copy)}}) && session.file() == raw);
    CHECK(fails(application, "browse.close") && session.is_open());
    CHECK(run(application, "browse.info")["unsaved"].to_array(JSONArray()).size() == session.unsaved().size());
    run(application, "browse.open", JSONObject{{"file", utf8_from_path(copy)}, {"discard", true}});
    CHECK(session.unsaved().empty());
    run(application, "browse.bads.set", JSONObject{{"channel", "EEG 001"}, {"bad", true}});
    CHECK(session.unsaved().size() == 1 && session.unsaved().front().first == "Bad channels");
    // Undone back to the bad channels of the file, nothing is left to save; redone, it is again
    run(application, "edit.undo");
    CHECK(session.unsaved().empty());
    run(application, "edit.redo");
    CHECK(session.unsaved().size() == 1 && session.unsaved().front().first == "Bad channels");
    // A channel that is not there is refused with a hint
    const CommandOutcome unknown = application.run("browse.bads.set", JSONObject{{"channel", "EEG 999"}});
    CHECK(!unknown && !unknown.error().hint.empty());
    // Not into the file without confirmation
    const std::string original = read_bytes(copy);
    CHECK(fails(application, "browse.bads.apply"));
    CHECK(read_bytes(copy) == original);
    // Into a copy: the file with only its list of bad channels replaced
    const std::filesystem::path copied = dir / "copy_bads_raw.fif";
    run(application, "browse.bads.copy", JSONObject{{"file", utf8_from_path(copied)}});
    // Into the file itself, as mne_mark_bad_channels: it keeps its size (int16 data), only the list of bad channels changes
    run(application, "browse.bads.apply", JSONObject{{"confirm", true}});
    CHECK(session.unsaved().empty());
    for (const std::filesystem::path& written : {copy, copied}) {
        CHECK(std::filesystem::file_size(written) < original.size() + 256 && std::filesystem::file_size(written) + 65536 > original.size());
        BrowseSession reread;
        CHECK(reread.open(written).has_value());
        CHECK(reread.bads() == StringList({"MEG 2443", "EEG 053", "EEG 001"}));
        CHECK(reread.data() == session.data());
    }
    run(application, "browse.open", JSONObject{{"file", utf8_from_path(raw)}});

    // Direct commands stay non-interactive, warn on a long design and leave it unchanged. Never apply it to data.
    const int longLength = session.samples() + 2;
    const JSONValue longResult = run(application, "browse.filter", JSONObject{{"lowpass", 40.0}, {"length", longLength}, {"active", false}});
    CHECK(longResult["done"].to_std_string().find("distortion") != std::string::npos);
    CHECK(!session.filter().active && session.filter().design.length == longLength);
    run(application, "edit.undo");
    CHECK(session.filter().empty());

    // Filter: set, toggle, response, undo, what cannot be realised
    run(application, "browse.filter", JSONObject{{"highpass", 1.0}, {"lowpass", 40.0}, {"notch", JSONArray{60.0}}, {"active", true}});
    CHECK(session.filter().active && session.filter().notch.size() == 1);
    JSONValue response = run(application, "browse.filter.response");
    CHECK(response["band"]["taps"].to_integer() > 100 && std::abs(response["gain_db"]["40"].to_double()) < 0.1);
    // MNE-Python's FIR defaults: zero phase, the -6 dB points half a transition outside the edges (1 Hz: 0.5 Hz, 40 Hz: 45 Hz)
    CHECK(response["band"]["zero_phase"].to_bool() && response["band"]["cutoff_6db"].to_array().size() == 2);
    CHECK(std::abs(response["band"]["cutoff_6db"][1].to_double() - 45.0) < 0.1);
    CHECK(response["notch"]["notch_attenuation_db"][0].to_double() > 40.0);
    run(application, "browse.filter.toggle");
    CHECK(!session.filter().active);
    run(application, "edit.undo");
    CHECK(session.filter().active);
    // An overview computed for the same band but a different phase must not replace the current one.
    const auto originalInput = session.trace_input(8);
    auto oldOverview = browse_overview(originalInput);
    run(application, "browse.filter", JSONObject{{"phase", "linear"}});
    CHECK(oldOverview && !session.adopt_overview(std::move(*oldOverview), originalInput.key));
    run(application, "edit.undo");
    // A band-stop whose automatic transitions swallow its stop band cannot be realised (MNE-Python: "not sufficiently separated")
    CHECK(fails(application, "browse.filter", JSONObject{{"highpass", 12.0}, {"lowpass", 10.0}}));
    CHECK(fails(application, "browse.filter", JSONObject{{"family", "chebyshev"}}));
    // An IIR design: forward-backward Butterworth of order 4, its sections; a change of family keeps the causality
    run(application, "browse.filter", JSONObject{{"family", "butter"}, {"order", 4}});
    CHECK(session.filter().design.family == FilterFamily::Butterworth && session.filter().design.phase == FilterPhase::Zero);
    response = run(application, "browse.filter.response", JSONObject{{"coefficients", true}});
    CHECK(response["band"]["sections"].to_integer() == 4 && response["band"]["effective_order"].to_integer() == 16);
    CHECK(response["band"]["sos"].to_array().size() == 4 && response["band"]["stable"].to_bool());
    run(application, "browse.filter", JSONObject{{"phase", "forward"}});
    run(application, "browse.filter", JSONObject{{"family", "fir_window"}});
    CHECK(session.filter().design.phase == FilterPhase::Minimum);
    // The band type: a band-pass turns into the band-stop passing below 1 Hz and above 40 Hz, and back
    run(application, "browse.filter", JSONObject{{"band", "bandstop"}});
    CHECK(session.filter().highpass == 40.0 && session.filter().lowpass == 1.0);
    run(application, "browse.filter", JSONObject{{"band", "bandpass"}});
    CHECK(session.filter().highpass == 1.0 && session.filter().lowpass == 40.0);
    run(application, "browse.filter", JSONObject{{"phase", "zero"}, {"active", false}});
    CHECK(!session.filter().active && session.filter().highpass == 1.0 && session.filter().design.phase == FilterPhase::Zero);
    // The Filter step's form: an automatic parameter turns given with the value of MNE-Python's rule, so the design stays
    const JSONValue automatic = run(application, "browse.filter.response");
    const auto set_mode = [&](const char* key, const char* mode) {
        const std::optional<JSONObject> params = filter_form_params(key, viz::SettingValue(std::string(mode)), session);
        CHECK(params.has_value());
        run(application, "browse.filter", *params);
    };
    set_mode("filter.transitions", "given");
    set_mode("filter.length_mode", "given");
    CHECK(session.filter().design.l_trans_bandwidth == 1.0 && session.filter().design.h_trans_bandwidth == 10.0);
    CHECK(session.filter().design.length == automatic["band"]["taps"].to_integer());
    const JSONValue given = run(application, "browse.filter.response");
    CHECK(given["band"]["taps"].to_integer() == automatic["band"]["taps"].to_integer());
    CHECK(std::abs(given["band"]["cutoff_6db"][0].to_double() - automatic["band"]["cutoff_6db"][0].to_double()) < 1e-12);
    CHECK(std::abs(given["band"]["cutoff_6db"][1].to_double() - automatic["band"]["cutoff_6db"][1].to_double()) < 1e-12);
    set_mode("filter.transitions", "auto");
    set_mode("filter.length_mode", "auto");
    CHECK(session.filter().design.l_trans_bandwidth == 0.0 && session.filter().design.h_trans_bandwidth == 0.0 && session.filter().design.length == 0);
    // The least IIR order turns into the same order given; the notch width f / 200 into 0.3 Hz at 60 Hz
    // (MNE-Python's automatic 1 Hz transition at the 1 Hz edge puts the stop edge at 0 Hz, where no order meets gstop)
    CHECK(fails(application, "browse.filter", JSONObject{{"family", "butter"}, {"order", 0}}));
    run(application, "browse.filter", JSONObject{{"family", "butter"}, {"order", 0}, {"l_trans_bandwidth", 0.5}});
    const int least = static_cast<int>(run(application, "browse.filter.response")["band"]["order"].to_integer());
    set_mode("filter.order_mode", "given");
    CHECK(least > 0 && session.filter().design.order == least);
    set_mode("filter.notch_width_mode", "given");
    CHECK(std::abs(session.filter().notch_design.notch_width - 0.3) < 1e-12);
    set_mode("filter.notch_width_mode", "auto");
    set_mode("filter.order_mode", "auto");
    run(application, "browse.filter", JSONObject{{"family", "fir_window"}, {"phase", "zero"}, {"l_trans_bandwidth", 0.0}, {"active", false}});
    CHECK(session.filter().design.order == 0 && session.filter().notch_design.notch_width == 0.0 && !session.filter().active);

    // Events: find, list, add, edit, jump, remove, save and load -eve.fif and .eve
    CHECK(run(application, "browse.events.list", JSONObject{{"limit", 2}})["events"].to_array(JSONArray()).size() == 2);
    run(application, "browse.events.add", JSONObject{{"time", 3.0}, {"id", 7}});
    CHECK(session.events().rows() == 26);
    CHECK(run(application, "browse.events.list", JSONObject{{"id", 7}})["count"].to_integer() == 1);
    run(application, "browse.events.edit", JSONObject{{"index", 0}, {"id", 9}});
    CHECK(session.events()(0, 2) == 9);
    run(application, "edit.undo");
    CHECK(session.events()(0, 2) != 9);
    const JSONValue jumped = run(application, "browse.events.jump", JSONObject{{"direction", "next"}, {"id", 1}});
    CHECK(jumped["sample"].to_integer() > 0);
    const std::filesystem::path eveFif = dir / "browse-eve.fif";
    const std::filesystem::path eveText = dir / "browse.eve";
    run(application, "browse.events.save", JSONObject{{"file", utf8_from_path(eveFif)}});
    run(application, "browse.events.save", JSONObject{{"file", utf8_from_path(eveText)}});
    const Eigen::MatrixXi saved = session.events();
    run(application, "browse.events.remove", JSONObject{{"index", 0}});
    CHECK(session.events().rows() == 25);
    run(application, "browse.events.load", JSONObject{{"file", utf8_from_path(eveFif)}});
    CHECK(session.events() == saved);
    run(application, "browse.events.remove", JSONObject{{"index", 0}});
    run(application, "browse.events.load", JSONObject{{"file", utf8_from_path(eveText)}});
    CHECK(session.events() == saved);
    CHECK(fails(application, "browse.events.remove", JSONObject{{"index", 1000}}));
    run(application, "browse.events.find", JSONObject{{"stim_channel", "STI 014"}});
    CHECK(session.events().rows() == 25);

    // Annotations: add, list, remove, save and load
    run(application, "browse.annotations.add", JSONObject{{"onset", 1.0}, {"duration", 0.5}, {"description", "BAD_test"}});
    CHECK(session.annotations().size() == 1 && session.bad_spans().size() == 1);
    CHECK(run(application, "browse.annotations.list")["count"].to_integer() == 1);
    const std::filesystem::path annotationFile = dir / "browse-annot.fif";
    run(application, "browse.annotations.save", JSONObject{{"file", utf8_from_path(annotationFile)}});
    run(application, "browse.annotations.remove", JSONObject{{"index", 0}});
    CHECK(session.annotations().size() == 0);
    run(application, "browse.annotations.load", JSONObject{{"file", utf8_from_path(annotationFile)}});
    CHECK(session.annotations().size() == 1 && session.bad_spans().at(0).description == "BAD_test");
    // A file that cannot be opened leaves the recording and what was done with it
    for (const std::filesystem::path& bad : {dir / "nonexistent.fif", annotationFile}) {
        CHECK(fails(application, "browse.open", JSONObject{{"file", utf8_from_path(bad)}, {"discard", true}}));
        CHECK(session.is_open() && session.file() == raw && session.annotations().size() == 1 && session.events().rows() == 25);
    }
    // The formats of mne.Annotations.save: FIFF (32-bit onsets from the measurement date), text, CSV (dates in microseconds)
    for (const char* name : {"browse-annot.fif", "browse.txt", "browse.csv"}) {
        const std::filesystem::path formatFile = dir / name;
        run(application, "browse.annotations.save", JSONObject{{"file", utf8_from_path(formatFile)}});
        run(application, "browse.annotations.load", JSONObject{{"file", utf8_from_path(formatFile)}});
        CHECK(session.annotations().size() == 1 && std::abs(session.annotations()[0].onset - 1.0) < 1e-5 && std::abs(session.annotations()[0].duration - 0.5) < 1e-5);
        CHECK(!read_text(formatFile).starts_with("{")); // no JSON under another extension
        run(application, "edit.undo");
    }
    CHECK(fails(application, "browse.annotations.save", JSONObject{{"file", utf8_from_path(dir / "browse.xyz")}}));
    CHECK(!std::filesystem::exists(dir / "browse.xyz"));

    // Projectors: toggle, all, average EEG reference, save, load, remove, compute
    CHECK(session.projectors().size() == 4 && session.projectors().at(3).desc == "Average EEG reference");
    run(application, "browse.proj.toggle", JSONObject{{"index", 0}, {"on", false}});
    CHECK(!session.projectors().at(0).active);
    run(application, "edit.undo");
    CHECK(session.projectors().at(0).active);
    run(application, "browse.proj.all", JSONObject{{"on", false}});
    CHECK(session.projector().size() == 0 || session.projector().isIdentity());
    run(application, "browse.proj.all", JSONObject{{"on", true}});
    run(application, "browse.proj.remove", JSONObject{{"index", 3}});
    CHECK(session.projectors().size() == 3);
    run(application, "browse.proj.eeg_reference");
    CHECK(session.projectors().size() == 4);
    // As mne.set_eeg_reference(projection=True): no second average reference
    const CommandOutcome second = application.run("browse.proj.eeg_reference", JSONObject());
    CHECK(!second && second.error().code == "exists" && second.error().hint.find("browse.proj.toggle") != std::string::npos);
    CHECK(session.projectors().size() == 4);
    const std::filesystem::path projFile = dir / "browse-proj.fif";
    run(application, "browse.proj.save", JSONObject{{"file", utf8_from_path(projFile)}});
    run(application, "browse.proj.remove", JSONObject{{"index", 3}});
    CHECK(session.projectors().size() == 3);
    run(application, "browse.proj.load", JSONObject{{"file", utf8_from_path(projFile)}, {"keep", false}});
    CHECK(session.projectors().size() == 4);
    run(application, "edit.undo");
    CHECK(session.projectors().size() == 3);
    const JSONValue computed = run(application, "browse.proj.compute", JSONObject{{"duration", 1.0}, {"n_grad", 1}, {"n_mag", 1}, {"n_eeg", 1}});
    CHECK(session.projectors().size() == 6 && session.projectors().at(3).desc.starts_with("planar-Raw-"));
    CHECK(run(application, "browse.proj.list")["projectors"].to_array(JSONArray()).size() == 6);
    run(application, "edit.undo");
    CHECK(session.projectors().size() == 3);
    (void)computed;

    // An edit in Averaging Preferences changes only the given fields, including when an endpoint is cleared.
    run(application, "browse.average.parameters", JSONObject{{"tmin", -0.15}, {"baseline_min", -0.12}, {"reject_eeg", 100.0}, {"flat_eog", 30.0}, {"proj", false}});
    const JSONValue merged = run(application, "browse.average.parameters", JSONObject{{"tmax", 0.4}});
    CHECK(merged["tmin"].to_double() == -0.15 && merged["baseline_min"].to_double() == -0.12 && !merged["proj"].to_bool());
    CHECK(merged["reject"]["eeg"].to_double() == 100.0 && merged["flat"]["eog"].to_double() == 30.0);
    CHECK(fails(application, "browse.average.parameters", JSONObject{{"tmin", -0.1}, {"flat_eog", 0.0}}));
    CHECK(run(application, "browse.average.parameters") == merged);
    run(application, "edit.undo");
    CHECK(session.epoch_parameters().tmax == 0.5);
    run(application, "edit.redo");
    CHECK(run(application, "browse.average.list")["parameters"] == merged);
    run(application, "browse.average.parameters", JSONObject{{"baseline_min", nullptr}, {"reject_eeg", 0.0}, {"flat_eog", 0.0}, {"proj", true}});
    CHECK(!session.epoch_parameters().baseline_min && !session.epoch_parameters().reject.contains("eeg") && session.epoch_parameters().flat.empty());

    // Averages: parameters, conditions, show, save and load -ave.fif
    run(application, "browse.average.parameters", JSONObject{{"tmin", -0.1}, {"tmax", 0.3}, {"reject_grad", 4000.0}, {"reject_mag", 4000.0}, {"reject_eog", 150.0}});
    CHECK(session.epoch_parameters().tmin == -0.1 && std::abs(session.epoch_parameters().reject.at("mag") - 4e-12) < 1e-24);
    const JSONValue averaged = run(application, "browse.average", JSONObject{{"conditions", JSONArray{JSONObject{{"name", "auditory/left"}, {"id", 1}}, JSONObject{{"name", "visual/left"}, {"id", 3}}}}});
    const JSONArray averages = averaged["averages"].to_array(JSONArray());
    CHECK(averages.size() == 2 && averages.at(0)["nave"].to_integer() > 0);
    // As mne.Epochs: an event id without events is no average, and the averages stay
    const CommandOutcome none = application.run("browse.average", JSONObject{{"conditions", JSONArray{JSONObject{{"name", "none"}, {"id", 77}}}}});
    CHECK(!none && none.error().code == "not_found" && !none.error().hint.empty());
    CHECK(fails(application, "browse.average", JSONObject{{"conditions", JSONArray{}}}));
    CHECK(fails(application, "browse.average.conditions", JSONObject{{"conditions", JSONArray{JSONObject{{"ids", JSONArray{1, 77}}}}}}));
    CHECK(fails(application, "browse.average.conditions", JSONObject{{"conditions", JSONArray{JSONObject{{"name", "empty"}, {"ids", JSONArray{}}}}}}));
    CHECK(fails(application, "browse.average.conditions", JSONObject{{"conditions", JSONArray{JSONObject{{"id", 1}}, JSONObject{{"name", "again"}, {"id", 1}}}}}));
    CHECK(run(application, "browse.average.list") == averaged);
    CHECK(session.averages().size() == 2);
    CHECK(averaged["parameters"]["reject"]["mag"].to_double() == 4000.0);
    CHECK(run(application, "browse.average.show", JSONObject{{"type", "mag"}, {"layout", "topography"}, {"condition", "visual/left"}})["type"].to_std_string() == "mag");
    CHECK(session.view().evoked_layout == "topography" && session.view().evoked_condition == "visual/left");
    CHECK(fails(application, "browse.average.show", JSONObject{{"condition", "nope"}}));
    const std::filesystem::path aveFile = dir / "browse-ave.fif";
    run(application, "browse.average.save", JSONObject{{"file", utf8_from_path(aveFile)}});
    run(application, "browse.average.load", JSONObject{{"file", utf8_from_path(aveFile)}});
    CHECK(session.averages().size() == 2 && session.averages().at(1).name == "visual/left");
    CHECK(session.averages().at(0).evoked.nave == averages.at(0)["nave"].to_integer());
    // Averages computed or opened replace the previous ones; edit.undo brings those back
    run(application, "browse.average", JSONObject{{"conditions", JSONArray{JSONObject{{"name", "auditory/left"}, {"id", 1}}}}});
    CHECK(session.averages().size() == 1);
    run(application, "edit.undo");
    CHECK(session.averages().size() == 2 && session.averages().at(1).name == "visual/left");
    run(application, "edit.undo");
    CHECK(session.averages().size() == 2);
    run(application, "edit.redo");
    run(application, "edit.redo");
    CHECK(session.averages().size() == 1 && session.averages().at(0).name == "auditory/left");
    run(application, "edit.undo");

    // Covariance of the raw data and of the epochs, saved as -cov.fif
    const JSONValue rawCov = run(application, "browse.covariance.raw", JSONObject{{"tstep", 0.2}});
    CHECK(rawCov["source"].to_std_string() == "raw" && rawCov["nfree"].to_integer() > 1000);
    CHECK(run(application, "browse.covariance.info")["computed"].to_bool());
    const JSONValue epochsCov = run(application, "browse.covariance.epochs", JSONObject{{"event_ids", JSONArray{1, 2, 3, 4}}, {"tmax", 0.0}});
    CHECK(epochsCov["source"].to_std_string() == "epochs");
    CHECK((epochsCov["event_ids"].to_array() == JSONArray{1, 2, 3, 4}));
    CHECK(fails(application, "browse.covariance.epochs", JSONObject{{"event_ids", JSONArray{1, 77}}}));
    CHECK(fails(application, "browse.covariance.epochs", JSONObject{{"event_ids", JSONArray{1, 1}}}));
    CHECK(fails(application, "browse.covariance.epochs", JSONObject{{"event_ids", JSONArray{}}}));
    CHECK(run(application, "browse.covariance.info") == epochsCov);
    // A covariance replaces the one before; edit.undo brings it back and edit.redo the new one
    run(application, "edit.undo");
    CHECK(session.covariance() && session.covariance()->source == "raw" && session.covariance()->covariance.nfree == rawCov["nfree"].to_integer());
    run(application, "edit.undo");
    CHECK(!session.covariance() && !run(application, "browse.covariance.info")["computed"].to_bool());
    run(application, "edit.redo");
    run(application, "edit.redo");
    const std::filesystem::path covFile = dir / "browse-cov.fif";
    run(application, "browse.covariance.save", JSONObject{{"file", utf8_from_path(covFile)}});
    CHECK(std::filesystem::file_size(covFile) > 100000);
    CHECK(session.covariance() && session.covariance()->source == "epochs");

    // Independent whole-record reference on the short fixture only.
    const auto filtered_data = [&session]() {
        Eigen::MatrixXd reference = session.data();
        const auto picks = data_channel_picks(session.info(), true);
        CHECK(filter_raw_in_place(MatrixView<double>(reference.data(), reference.rows(), reference.cols()), session.sfreq(), session.filter(), picks));
        return reference;
    };

    // Raw data saved filtered, in single and double precision
    run(application, "browse.filter", JSONObject{{"highpass", 1.0}, {"lowpass", 40.0}, {"active", true}});
    const std::filesystem::path filtFile = dir / "browse_filt_raw.fif";
    run(application, "browse.raw.save", JSONObject{{"file", utf8_from_path(filtFile)}, {"filtered", true}, {"precision", "double"}});
    {
        BrowseSession reread;
        CHECK(reread.open(filtFile).has_value());
        const Eigen::MatrixXd reference = filtered_data();
        CHECK(relative_difference(reread.data(), reference) < 1e-12);

        // The epoch reader runs before baseline and projection; SSP fitting requests only a subset of rows.
        const auto expectedCov = epochs_covariance(reference, session.info(), session.first_sample(), session.events(), {1, 2},
                                                   session.epoch_parameters(), session.projector(), session.bad_spans(), std::nullopt, 0.0);
        run(application, "browse.covariance.epochs", JSONObject{{"event_ids", JSONArray{1, 2}}, {"tmax", 0.0}});
        CHECK(expectedCov && session.covariance() && expectedCov->nfree == session.covariance()->covariance.nfree &&
              relative_difference(session.covariance()->covariance.data, expectedCov->data) < 1e-12);
        run(application, "edit.undo");
        const auto expectedProjs = raw_projectors(reference, session.info(), session.first_sample(), 0.0, std::nullopt, 1.0, 1, 1, 1, {}, {}, session.bad_spans());
        const auto before = session.projectors().size();
        run(application, "browse.proj.compute", JSONObject{{"duration", 1.0}, {"n_grad", 1}, {"n_mag", 1}, {"n_eeg", 1}});
        CHECK(expectedProjs && session.projectors().size() == before + expectedProjs->size());
        if (expectedProjs) {
            for (std::size_t i = 0; i < expectedProjs->size() && before + i < session.projectors().size(); ++i) {
                const auto& got = session.projectors()[before + i].data;
                const auto& want = (*expectedProjs)[i].data;
                CHECK(got.col_names == want.col_names && relative_difference(got.data, want.data) < 1e-12);
            }
        }
        run(application, "edit.undo");
    }
    run(application, "browse.raw.save", JSONObject{{"file", utf8_from_path(filtFile)}, {"filtered", false}, {"precision", "single"}});
    {
        BrowseSession reread;
        CHECK(reread.open(filtFile).has_value());
        CHECK(relative_difference(reread.data(), session.data()) < 1e-6);
        // The annotations travel with the raw data, as raw.save keeps raw.annotations
        CHECK(reread.annotations().size() == 1 && reread.annotations()[0].description == "BAD_test" && std::abs(reread.annotations()[0].onset - 1.0) < 1e-5);
    }

    // Cropping must not reset recursive filter state at either edge, nor move the projector before filtering.
    {
        const RawFilter savedFilter = session.filter();
        RawFilter recursive = savedFilter;
        recursive.design.family = FilterFamily::Butterworth;
        recursive.design.order = 4;
        recursive.notch.clear();
        CHECK(session.set_filter(recursive).has_value());
        const int first = session.first_sample() + session.samples() / 2;
        const int last = first + 150;
        CHECK(session.write_raw(filtFile, true, true, true, false, std::pair{first, last}).has_value());
        BrowseSession reread;
        CHECK(reread.open(filtFile).has_value());
        CHECK(reread.first_sample() == first && reread.last_sample() == last);
        const Eigen::MatrixXd expected = session.projector() * filtered_data().middleCols(first - session.first_sample(), last - first + 1);
        for (Eigen::Index row = 0; row < expected.rows(); ++row) {
            CHECK(relative_difference(reread.data().row(row), expected.row(row)) < 1e-12);
        }
        CHECK(session.set_filter(savedFilter).has_value());
    }

    // The session document holds the file and what was done with it, the filter with its design
    run(application, "browse.filter", JSONObject{{"window", "kaiser"}, {"kaiser_beta", 6.0}, {"phase", "linear"}, {"notch_method", "iir"}, {"notch_quality", 25.0}});
    const RawFilter stored = session.filter();
    const std::filesystem::path document = dir / "browse_session.json";
    run(application, "app.save", JSONObject{{"file", utf8_from_path(document)}});
    const JSONDocument saved_document = read_json(document);
    CHECK(read_text(document).find("sample_audvis_trunc_raw.fif") != std::string::npos);
    CHECK(fails(application, "browse.close") && session.is_open());
    run(application, "browse.close", JSONObject{{"discard", true}});
    CHECK(!session.is_open());
    run(application, "app.open", JSONObject{{"file", utf8_from_path(document)}});
    CHECK(session.is_open() && session.filter().active && session.annotations().size() == 1);
    CHECK(session.filter() == stored && session.filter().design.window == FilterWindow::Kaiser);
    (void)saved_document;

    session.remove_listener(listener);
}

//=============================================================================================================
// The MNE sample data against MNE-Python
//=============================================================================================================

void test_analysis_jobs(const std::filesystem::path& dir)
{
    viz::Application application(browse_application_description(), dir / "settings_jobs");
    BrowseSession session;
    BrowseCommands commands(application, session);
    const auto raw = data("mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif");
    CHECK(session.open(raw).has_value());
    const auto wait = [&](const std::string& id) {
        const auto until = std::chrono::steady_clock::now() + 60s;
        while (std::chrono::steady_clock::now() < until) {
            application.process_posted();
            const auto status = application.job(id);
            if (!status || status->state != viz::JobState::Running) {
                return status.value_or(viz::JobStatus{});
            }
            std::this_thread::sleep_for(1ms);
        }
        return viz::JobStatus{};
    };
    // No frame update yet: even if a worker is fast, its result cannot have been published.
    const auto cancel = application.start("browse.covariance.raw");
    CHECK(cancel && !session.covariance() && run(application, "browse.info")["open"].to_bool());
    const auto busy = application.run("browse.average");
    CHECK(!busy && busy.error().code == "busy");
    CHECK(cancel && application.cancel_job(*cancel));
    CHECK(cancel && wait(*cancel).state == viz::JobState::Cancelled);
    CHECK(!session.covariance() && !application.history().can_undo());

    // The window's cooperative stop interrupts the reader, even if app.cancel has not set the frame flag.
    int read = 0;
    const int listener = application.add_job_listener([&](const viz::JobStatus& job) {
        if (job.state == viz::JobState::Running) {
            commands.watch_analysis([&]() { return ++read < 2; });
        }
    });
    const auto interrupted = application.start("browse.covariance.raw");
    CHECK(interrupted && wait(*interrupted).state == viz::JobState::Cancelled);
    CHECK(read == 2 && !session.covariance() && !application.history().can_undo());
    application.remove_job_listener(listener);

    const auto stale = application.start("browse.proj.compute");
    const auto previous = session.projectors().size();
    run(application, "browse.bads.set", JSONObject{{"channel", "MEG 0113"}, {"bad", true}});
    CHECK(stale && wait(*stale).error == "stale" && session.projectors().size() == previous);
    run(application, "edit.undo");
    CHECK(!application.history().can_undo());

    const JSONObject params{{"conditions", JSONArray{JSONObject{{"name", "pooled"}, {"ids", JSONArray{1, 2}}}}}};
    const auto average = application.start("browse.average", params);
    run(application, "browse.view", JSONObject{{"start", 1.0}});
    CHECK(average && wait(*average).state == viz::JobState::Done);
    CHECK(session.averages().size() == 1 && session.averages().front().name == "pooled" && session.view().start == 1.0);
    const auto after = run(application, "browse.average.list");
    run(application, "edit.undo");
    CHECK(session.averages().empty() && !session.chosen_conditions());
    run(application, "edit.redo");
    CHECK(run(application, "browse.average.list") == after);
    const auto covariance = application.start("browse.covariance.epochs", JSONObject{{"tmax", 0.0}});
    run(application, "browse.close", JSONObject{{"discard", true}});
    CHECK(covariance && wait(*covariance).error == "stale");
    CHECK(!session.is_open() && !session.covariance() && !application.history().can_undo());
}

void check_drops(const JSONValue& average, const JSONValue& expected)
{
    CHECK(average["nave"] == expected["nave"]);
    JSONArray dropped;
    JSONObject counts;
    for (const JSONValue& entry : average["drop_log"].to_array()) {
        dropped.append(JSONArray{entry["sample"], entry["reasons"]});
        for (const JSONValue& reason : entry["reasons"].to_array()) {
            const std::string name = reason.to_std_string();
            counts[name] = JSONValue(counts[name].to_integer() + 1);
            if (name.starts_with("EOG ")) {
                CHECK(entry["channel_types"][name].to_string() == "eog");
            }
        }
    }
    CHECK(dropped == expected["drop_log"].to_array());
    CHECK(counts == average["reasons"].to_object());
}

void test_sample_data(const std::filesystem::path& dir)
{
    const JSONDocument oracle_document = read_json(path_from_utf8(DATA_DIR) / "browse_oracle.json");
    const JSONValue oracle(oracle_document.object());
    viz::Application application(browse_application_description(), dir / "settings_sample");
    BrowseSession session;
    BrowseCommands commands(application, session);
    run(application, "browse.open", JSONObject{{"file", utf8_from_path(data("MNE-sample-data/MEG/sample/sample_audvis_raw.fif"))}});
    CHECK(session.is_open());
    if (!session.is_open()) {
        return;
    }

    // Events as mne.find_events
    run(application, "browse.events.find", JSONObject{{"stim_channel", "STI 014"}});
    const Eigen::MatrixXi& events = session.events();
    CHECK(events.rows() == oracle["events"]["count"].to_integer());
    std::printf("events: %d (MNE-Python %lld)\n", static_cast<int>(events.rows()), static_cast<long long>(oracle["events"]["count"].to_integer()));
    const JSONArray firstEvents = oracle["events"]["first"].to_array(JSONArray());
    for (std::size_t i = 0; i < firstEvents.size(); ++i) {
        for (int j = 0; j < 3; ++j) {
            CHECK(events(static_cast<Eigen::Index>(i), j) == firstEvents.at(i).to_array(JSONArray()).at(static_cast<std::size_t>(j)).to_integer());
        }
    }
    CHECK(events(events.rows() - 1, 0) == oracle["events"]["last"].to_array(JSONArray()).at(0).to_integer());

    std::vector<int> rows;
    for (const JSONValue& name : oracle["channels"].to_array(JSONArray())) {
        rows.push_back(session.info().channelIndex(name.to_std_string()));
    }
    const int first = static_cast<int>(oracle["first"].to_integer());
    const int count = static_cast<int>(oracle["count"].to_integer());
    auto picked = [&](const Eigen::MatrixXd& matrix, int column) {
        Eigen::MatrixXd out(static_cast<Eigen::Index>(rows.size()), count);
        for (std::size_t r = 0; r < rows.size(); ++r) {
            out.row(static_cast<Eigen::Index>(r)) = matrix.row(rows[r]).segment(column, count);
        }
        return out;
    };

    // The three projectors of the file applied, as raw.apply_proj()
    run(application, "browse.proj.all", JSONObject{{"on", true}});
    const Eigen::MatrixXd projected = session.segment(session.first_sample() + first, session.first_sample() + first + count - 1);
    report("traces with the projectors of the file (raw.apply_proj)", relative_difference(picked(projected, 0), matrix_of(oracle["projected"])), 1e-9);

    // The filter as raw.filter(1, 40).notch_filter([60, 120, 180])
    run(application, "browse.filter", JSONObject{{"highpass", 1.0}, {"lowpass", 40.0}, {"notch", JSONArray{60.0, 120.0, 180.0}}, {"active", true}});
    BrowseTraceInput unprojected = session.trace_input();
    unprojected.removed_u.resize(0, 0);
    unprojected.removed_w.resize(0, 0);
    const int startSample = session.first_sample() + first;
    const Eigen::MatrixXd filtered = browse_segment(unprojected, startSample, startSample + count - 1);
    report("filtered data (raw.filter, notch_filter)", relative_difference(picked(filtered, 0), matrix_of(oracle["filter"])), 1e-9);

    // The overview bar's bins: the smallest and largest value of every channel in each bin of the whole recording as
    // the traces show it (filtered, projected), against the samples segment() gives for the bin; the first and the
    // last bin include the ends of the recording
    {
        const auto started = std::chrono::steady_clock::now();
        const BrowseOverview& overview = session.overview(4096);
        std::printf("overview of %d bins of %d channels in %.0f ms\n", overview.bins, static_cast<int>(overview.minimum.rows()),
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
        CHECK(overview.bins == 4096 && overview.first_sample == session.first_sample() && overview.sample_count == session.samples());
        CHECK(overview.minimum.rows() == session.info().nchan && overview.maximum.cols() == 4096 && overview.bin_start(4096) == session.last_sample() + 1);
        double worst = 0.0;
        for (const int bin : {0, 1, 517, 2048, 3333, 4094, 4095}) {
            const Eigen::MatrixXd samples = session.segment(overview.bin_start(bin), overview.bin_start(bin + 1) - 1);
            CHECK(samples.cols() == overview.bin_start(bin + 1) - overview.bin_start(bin) && samples.cols() >= 40);
            for (Eigen::Index ch = 0; ch < samples.rows(); ++ch) {
                const double low = samples.row(ch).minCoeff();
                const double high = samples.row(ch).maxCoeff();
                const double scale = std::max({std::abs(low), std::abs(high), 1e-30});
                worst = std::max({worst, std::abs(low - overview.minimum(ch, bin)) / scale, std::abs(high - overview.maximum(ch, bin)) / scale});
            }
        }
        report("overview bins (min and max of segment() per bin)", worst, 1e-6);
        // Kept until what it depends on changes: the projectors
        const Eigen::MatrixXf before = overview.maximum;
        CHECK(session.overview(4096).maximum == before);
        run(application, "browse.proj.all", JSONObject{{"on", false}});
        CHECK(!(session.overview(4096).maximum == before));
        run(application, "browse.proj.all", JSONObject{{"on", true}});
        CHECK(session.overview(4096).maximum == before);
        // and the filter: the whole recording is filtered anew
        run(application, "browse.filter", JSONObject{{"lowpass", 30.0}});
        const auto refiltered = std::chrono::steady_clock::now();
        CHECK(!(session.overview(4096).maximum == before));
        std::printf("overview after a filter change in %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - refiltered).count());
        run(application, "edit.undo");
        CHECK(session.filter().lowpass == 40.0 && session.overview(4096).maximum == before);
    }

    // The sample cache: blocks computed ahead of the view on its thread equal segment() (filtered and projected), in
    // the direction of motion start, within the bound of its memory; another filter forgets them
    {
        const std::size_t perBlock = static_cast<std::size_t>(session.info().nchan) * BrowseSampleCache::block_samples * sizeof(float);
        BrowseSampleCache cache(12 * perBlock);
        cache.set_input(session.trace_input());
        const int span = 6006;
        const int start = session.first_sample() + 60000;
        cache.set_view(start, span, 1);
        const auto waited = std::chrono::steady_clock::now();
        while (!cache.idle() && std::chrono::steady_clock::now() - waited < 120s) {
            std::this_thread::sleep_for(10ms);
        }
        CHECK(cache.idle() && cache.computed_now() == 0 && cache.block_count() == 12 && cache.bytes() <= cache.max_bytes());
        // Ahead: four windows forward are there, one window back
        CHECK(cache.holds(start, start + span - 1) && cache.holds(start + span, start + 4 * span) && cache.holds(start - span, start - 1));
        const std::vector<std::vector<float>> copied = cache.copy(start - 1000, start + span + 999);
        const Eigen::MatrixXd segment = session.segment(start - 1000, start + span + 999);
        double worst = 0.0;
        for (Eigen::Index ch = 0; ch < segment.rows(); ++ch) {
            const double scale = std::max(segment.row(ch).cwiseAbs().maxCoeff(), 1e-30);
            for (Eigen::Index k = 0; k < segment.cols(); ++k) {
                worst = std::max(worst, std::abs(copied[static_cast<std::size_t>(ch)][static_cast<std::size_t>(k)] - segment(ch, k)) / scale);
            }
        }
        report("sample cache against segment() (filtered, projected; float)", worst, 1e-6);
        // Moving back: the blocks behind are computed, the farthest ahead go
        cache.set_view(start - 6 * span, span, -1);
        while (!cache.idle() && std::chrono::steady_clock::now() - waited < 240s) {
            std::this_thread::sleep_for(10ms);
        }
        CHECK(cache.holds(start - 8 * span, start - 5 * span) && !cache.holds(start + 3 * span, start + 4 * span) && cache.bytes() <= cache.max_bytes());
        // Missing samples are computed at once when a command needs them
        cache.set_view(session.last_sample() - 100, 100, 1);
        CHECK(cache.compute_now(session.last_sample() - 100, session.last_sample()) <= 1 && cache.holds(session.last_sample() - 100, session.last_sample()));
        run(application, "browse.filter", JSONObject{{"lowpass", 30.0}});
        cache.set_input(session.trace_input());
        CHECK(cache.block_count() == 0 && !cache.holds(start, start + 10));
        run(application, "edit.undo");
    }
    run(application, "browse.proj.all", JSONObject{{"on", false}});
    const Eigen::MatrixXd shown = session.segment(session.first_sample() + first, session.first_sample() + first + count - 1);
    report("filtered traces (segment with margins)", relative_difference(picked(shown, 0), matrix_of(oracle["filter"])), 1e-9);
    run(application, "browse.filter", JSONObject{{"active", false}});

    // Projectors computed as mne.compute_proj_raw(n_grad=2, n_mag=2, n_eeg=2)
    run(application, "browse.proj.compute", JSONObject{{"duration", 1.0}, {"n_grad", 2}, {"n_mag", 2}, {"n_eeg", 2}});
    const JSONArray wanted = oracle["projectors"].to_array(JSONArray());
    CHECK(session.projectors().size() == 3 + wanted.size());
    for (std::size_t k = 0; k < wanted.size() && 3 + k < session.projectors().size(); ++k) {
        const Projection& proj = session.projectors().at(3 + k);
        CHECK(proj.desc == wanted.at(k)["desc"].to_std_string());
        CHECK(proj.data.ncol == wanted.at(k)["channels"].to_integer());
        Eigen::RowVectorXd vector = proj.data.data.row(0);
        Eigen::Index largest = 0;
        vector.cwiseAbs().maxCoeff(&largest);
        vector *= vector(largest) < 0.0 ? -1.0 : 1.0;
        report("projector " + proj.desc + " (compute_proj_raw)", relative_difference(vector, vector_of(wanted.at(k)["vector"])), 1e-7);
    }
    run(application, "edit.undo");
    run(application, "browse.proj.all", JSONObject{{"on", true}});

    // Averages with MNE's standard epochs, as mne.Epochs(...).average()
    run(application, "browse.average.parameters", JSONObject{{"tmin", -0.2}, {"tmax", 0.5}, {"baseline", true}, {"baseline_max", 0.0}, {"reject_grad", 4000.0}, {"reject_mag", 4000.0}, {"reject_eog", 150.0}, {"proj", true}});
    const JSONValue epochs(read_json(path_from_utf8(DATA_DIR) / "browse_epochs_oracle.json").object());
    const JSONValue standard = run(application, "browse.average");
    for (const JSONValue& item : standard["averages"].to_array()) {
        const JSONValue& expected = epochs["standard"][item["name"].to_string()];
        CHECK(item["events"] == expected["events"]);
        check_drops(item, expected);
    }
    CHECK(session.averages().size() == 4);
    for (const BrowseAverage& average : session.averages()) {
        const JSONValue want = oracle["evoked"][average.name];
        std::printf("nave %s: %d (MNE-Python %lld)\n", average.name.c_str(), average.evoked.nave, static_cast<long long>(want["nave"].to_integer()));
        CHECK(average.evoked.nave == want["nave"].to_integer());
        CHECK(average.evoked.info.nchan == want["channels"].to_integer());
        CHECK(std::abs(average.evoked.times(0) - want["tmin"].to_double()) < 1e-6); // times in single precision
        const JSONArray names = oracle["evoked_channels"].to_array(JSONArray());
        Eigen::MatrixXd got(static_cast<Eigen::Index>(names.size()), average.evoked.data.cols());
        for (std::size_t r = 0; r < names.size(); ++r) {
            got.row(static_cast<Eigen::Index>(r)) = average.evoked.data.row(average.evoked.info.channelIndex(names.at(r).to_std_string()));
        }
        report("evoked " + average.name + " (mne.Epochs.average)", relative_difference(got, matrix_of(want["data"])), 1e-9);
    }

    // Saved as mne.write_evokeds: the band of the data that was averaged and the baseline (None, 0) of the epochs
    auto check_saved = [&](const std::string& name, double highpass, double lowpass) {
        const std::filesystem::path aveFile = dir / (name + "-ave.fif");
        run(application, "browse.average.save", JSONObject{{"file", utf8_from_path(aveFile)}});
        const Expected<Info> written = read_info(aveFile);
        CHECK(written.has_value());
        if (written) {
            std::printf("%s: highpass %g Hz, lowpass %g Hz\n", aveFile.filename().string().c_str(), written->highpass, written->lowpass);
            CHECK(std::abs(written->highpass - highpass) < 1e-4 && std::abs(written->lowpass - lowpass) < 1e-3);
        }
        FIFFStream stream(aveFile);
        CHECK(stream.open());
        const std::vector<std::shared_ptr<FIFFDirNode>> evoked = stream.dirtree()->dir_tree_find(FIFFB_EVOKED);
        CHECK(evoked.size() == session.averages().size());
        for (const std::shared_ptr<FIFFDirNode>& node : evoked) {
            const std::optional<FIFFTag> bmin = node->find_tag(stream, FIFF_MNE_BASELINE_MIN);
            const std::optional<FIFFTag> bmax = node->find_tag(stream, FIFF_MNE_BASELINE_MAX);
            CHECK(bmin && bmax && std::abs(*bmin->to_float() - oracle["evoked"]["auditory/left"]["tmin"].to_double()) < 1e-6 && *bmax->to_float() == 0.0F);
        }
    };
    check_saved("sample", session.info().highpass, session.info().lowpass); // 0.1 and 172.2 Hz, as recorded

    // Annotation files of MNE-Python (test_io_annotations_python/data) placed as raw.set_annotations(mne.read_annotations(file))
    {
        const JSONDocument annotationOracle = read_json(path_from_utf8(ANNOTATIONS_DIR) / "expected.json");
        const JSONValue files(annotationOracle.object()["files"]);
        for (const char* name : {"orig-annot.fif", "orig.txt", "orig.csv", "noorig-annot.fif", "noorig.txt", "extras-annot.fif", "extras.txt", "extras.csv"}) {
            run(application, "browse.annotations.load", JSONObject{{"file", utf8_from_path(path_from_utf8(ANNOTATIONS_DIR) / name)}});
            const JSONArray onsets = files[name]["placed"]["onset"].to_array(JSONArray());
            CHECK(session.annotations().size() == onsets.size());
            double largest = 0.0;
            for (std::size_t i = 0; i < onsets.size() && i < session.annotations().size(); ++i) {
                largest = std::max(largest, std::abs(session.annotations()[i].onset - onsets.at(i).to_double()));
                CHECK(session.annotations()[i].description == files[name]["placed"]["description"].to_array(JSONArray()).at(i).to_std_string());
            }
            report(std::string("annotations of ") + name + " (raw.set_annotations)", largest, 1e-9);
            run(application, "edit.undo");
        }
        // An undated CSV of MNE-Python puts every annotation 32 years before the recording: refused, nothing replaced
        CHECK(fails(application, "browse.annotations.load", JSONObject{{"file", utf8_from_path(path_from_utf8(ANNOTATIONS_DIR) / "noorig.csv")}}));
        CHECK(session.annotations().empty());
    }

    // A BAD annotation drops the epochs that overlap it (reject_by_annotation)
    run(application, "browse.annotations.add", JSONObject{{"onset", oracle["annotated"]["onset"].to_double()}, {"duration", oracle["annotated"]["duration"].to_double()}, {"description", "BAD_parity"}});
    const JSONValue annotated = run(application, "browse.average", JSONObject{{"conditions", JSONArray{JSONObject{{"name", "auditory/left"}, {"id", 1}}}}});
    CHECK(annotated["averages"].to_array(JSONArray()).at(0)["nave"].to_integer() == oracle["annotated"]["nave"].to_integer());
    run(application, "edit.undo");
    run(application, "edit.undo");

    // Covariance as mne.compute_covariance(epochs, tmax=0) and mne.compute_raw_covariance(raw, tstep=0.2)
    auto check_covariance = [&](const std::string& name, const JSONValue& want) {
        CHECK(session.covariance().has_value());
        if (!session.covariance()) {
            return;
        }
        const Covariance& cov = session.covariance()->covariance;
        const JSONArray names = want["channels"].to_array(JSONArray());
        CHECK(static_cast<std::size_t>(cov.dim) == names.size());
        CHECK(cov.names.size() == names.size() && cov.names.front() == names.at(0).to_std_string() && cov.names.back() == names.at(names.size() - 1).to_std_string());
        CHECK(cov.nfree == want["nfree"].to_integer());
        std::printf("%s: nfree %d (MNE-Python %lld)\n", name.c_str(), cov.nfree, static_cast<long long>(want["nfree"].to_integer()));
        report(name + " (diagonal)", relative_difference(cov.data.diagonal().transpose(), vector_of(want["diagonal"])), 1e-9);
        report(name + " (block)", relative_difference(cov.data.topLeftCorner(8, 8), matrix_of(want["block"])), 1e-9);
    };
    const JSONValue covariance = run(application, "browse.covariance.epochs");
    CHECK((covariance["event_ids"].to_array() == JSONArray{1, 2, 3, 4}));
    check_covariance("covariance of epochs (compute_covariance)", oracle["covariance_epochs"]);
    run(application, "browse.covariance.raw", JSONObject{{"tstep", 0.2}});
    check_covariance("covariance of raw data (compute_raw_covariance)", oracle["covariance_raw"]);

    // Grouping preserves the chronological order and weights each epoch, not each id, equally.
    const JSONValue& combined = epochs["combined"];
    run(application, "browse.average.conditions", JSONObject{{"conditions", JSONArray{JSONObject{{"name", combined["name"]}, {"ids", combined["ids"]}}}}});
    const JSONValue auditory = run(application, "browse.average");
    CHECK(auditory["averages"][0]["nave"] == combined["nave"] && auditory["averages"][0]["ids"] == combined["ids"]);
    if (session.averages().size() == 1) {
        const Evoked& evoked = session.averages().front().evoked;
        const Eigen::MatrixXd expected = matrix_of(combined["data"]);
        Eigen::Index row = 0;
        for (const JSONValue& name : epochs["channels"].to_array()) {
            const int channel = evoked.info.channelIndex(name.to_std_string());
            CHECK(channel >= 0);
            if (channel >= 0) {
                report("auditory " + name.to_std_string(), relative_difference(evoked.data.row(channel), expected.row(row)), 1e-9);
            }
            ++row;
        }
    }
    const JSONValue selected = run(application, "browse.covariance.epochs");
    CHECK(selected["event_ids"] == combined["ids"] && selected["segments"] == combined["nave"]);
    run(application, "browse.average.conditions", JSONObject{{"defaults", true}});
    CHECK(session.conditions().size() == 4 && session.event_name(5) == "smiley" && session.event_name(32) == "buttonpress");

    // Compare every drop_log entry, including simultaneous reasons and both recording boundaries.
    run(application, "browse.average.parameters", JSONObject{{"reject_eeg", 100.0}, {"flat_eog", 30.0}});
    const JSONValue limited = run(application, "browse.average", JSONObject{{"conditions", JSONArray{JSONObject{{"id", 1}}}}});
    check_drops(limited["averages"][0], epochs["limits"]);
    run(application, "browse.average.parameters", JSONObject{{"reject_eeg", 0.0}, {"flat_eog", 0.0}});
    const Eigen::MatrixXi savedEvents = session.events();
    const Eigen::MatrixXi edges = matrix_of(epochs["edges"]["events"]).cast<int>();
    run(application, "browse.average.conditions", JSONObject{{"defaults", true}});
    Eigen::MatrixXi responses = edges;
    responses.col(2).setConstant(32);
    session.set_events(responses);
    CHECK(session.conditions().empty() && fails(application, "browse.covariance.epochs"));
    session.set_events(edges);
    const JSONValue edge = run(application, "browse.average", JSONObject{{"conditions", JSONArray{JSONObject{{"id", 9}}}}});
    check_drops(edge["averages"][0], epochs["edges"]);
    session.set_events(edges.topRows(1));
    CHECK(fails(application, "browse.average"));
    CHECK(run(application, "browse.average.list")["averages"] == edge["averages"]);
    session.set_events(savedEvents);
    run(application, "browse.average.conditions", JSONObject{{"defaults", true}});

    for (const JSONValue& example : epochs["baselines"].to_array()) {
        const JSONValue before = run(application, "browse.average.list");
        const JSONObject params{{"tmin", example["tmin"]}, {"tmax", example["tmax"]}, {"baseline_min", example["baseline"][0]}, {"baseline_max", example["baseline"][1]}};
        const CommandOutcome updated = application.run("browse.average.parameters", params);
        CHECK(updated.has_value() == example["accepted"].to_bool());
        if (!updated) {
            CHECK(!updated.error().hint.empty() && run(application, "browse.average.list") == before);
        }
    }
    run(application, "browse.average.parameters", JSONObject{{"baseline_min", nullptr}, {"baseline_max", 0.0}});

    // Averages of filtered data carry the band of the filter, as raw.filter(1, 40) sets info['highpass'] and info['lowpass']
    run(application, "browse.filter", JSONObject{{"highpass", 1.0}, {"lowpass", 40.0}, {"notch", JSONArray{}}, {"active", true}});
    run(application, "browse.average", JSONObject{{"conditions", JSONArray{JSONObject{{"name", "auditory/left"}, {"id", 1}}}}});
    check_saved("sample_filt", 1.0, 40.0);
}


//=============================================================================================================
// The Filter step's form
//=============================================================================================================

/** @return The text of an Info row of the form; empty if it has none. */
std::string row_text(const viz::SettingsForm& form, const std::string& key)
{
    const viz::SettingField* field = form.field(key);
    const std::string* text = field != nullptr ? std::get_if<std::string>(&field->default_value) : nullptr;
    return text != nullptr ? *text : std::string();
}

/** @return Whether @p actual is @p expected; prints both if not. */
bool same(const std::string& actual, const std::string& expected)
{
    if (actual != expected) {
        std::fprintf(stderr, "'%s' is not '%s'\n", actual.c_str(), expected.c_str());
    }
    return actual == expected;
}

/** @return Whether the form has an editable field @p key. */
bool editable(const viz::SettingsForm& form, const std::string& key)
{
    const viz::SettingField* field = form.field(key);
    return field != nullptr && field->kind != viz::SettingField::Kind::Info;
}

/** @return Whether any Warning row of the form shows @p text. */
bool warned(const viz::SettingsForm& form, const std::string& text)
{
    return std::ranges::any_of(form.fields(), [&](const viz::SettingField& field) {
        const std::string* shown = std::get_if<std::string>(&field.default_value);
        return field.key.find(".warning.") != std::string::npos && shown != nullptr && *shown == text;
    });
}

void test_filter_form()
{
    BrowseSession session;
    const auto form_of = [&](const std::string& error = {}) {
        auto form = std::make_unique<viz::SettingsForm>();
        add_filter_form(*form, session, error);
        return form;
    };
    // Without a recording the design has no sampling rate yet; the fields' changes are already parameters
    CHECK(row_text(*form_of(), "filter.closed") == "Open a recording");
    CHECK(filter_form_params("filter.active", viz::SettingValue(true), session) == (JSONObject{{"active", true}}));
    CHECK(filter_form_params("filter.notch", viz::SettingValue(std::string("50, 100 150")), session) == (JSONObject{{"notch", JSONArray{50.0, 100.0, 150.0}}}));
    CHECK(filter_form_params("filter.stop_lower", viz::SettingValue(10.0), session) == (JSONObject{{"lowpass", 10.0}}));
    CHECK(filter_form_params("filter.stop_upper", viz::SettingValue(20), session) == (JSONObject{{"highpass", 20.0}}));
    CHECK(filter_form_params("filter.length_mode", viz::SettingValue(std::string("given")), session) == (JSONObject{{"length", 0.0}}));
    CHECK(filter_form_params("filter.order_mode", viz::SettingValue(std::string("given")), session) == (JSONObject{{"order", 4.0}}));
    CHECK(!filter_form_params("filter.other_mode", viz::SettingValue(std::string("given")), session).has_value());
    CHECK(!filter_form_params("filter.nothing", viz::SettingValue(1.0), session).has_value());
    CHECK(!filter_form_params("view.start", viz::SettingValue(1.0), session).has_value());
    CHECK(!filter_form_params("filter.lowpass", std::nullopt, session).has_value());

    // The band types of browse.filter's "band": the edges that fit are kept, the others are MNE Browse's defaults
    const double sfreq = 600.614990234375;
    RawFilter bandpass;
    bandpass.highpass = 1.0;
    bandpass.lowpass = 40.0;
    const auto band = [&](const RawFilter& from, const char* type) {
        const Expected<RawFilter> to = apply_browse_filter_params(from, JSONObject{{"band", type}}, sfreq);
        return to ? std::pair{to->highpass, to->lowpass} : std::pair{-1.0, -1.0};
    };
    CHECK(band(bandpass, "lowpass") == std::pair(0.0, 40.0));
    CHECK(band(bandpass, "highpass") == std::pair(1.0, 0.0));
    CHECK(band(bandpass, "none") == std::pair(0.0, 0.0));
    RawFilter lowpass;
    lowpass.lowpass = 40.0;
    CHECK(band(lowpass, "bandstop") == std::pair(80.0, 20.0));
    RawFilter stop;
    stop.highpass = 80.0;
    stop.lowpass = 20.0;
    CHECK(band(stop, "bandpass") == std::pair(20.0, 80.0));
    RawFilter high;
    high.highpass = 50.0;
    CHECK(band(high, "bandpass") == std::pair(1.0, 40.0)); // 50 Hz above the default 40 Hz: the default band
    CHECK(!apply_browse_filter_params(bandpass, JSONObject{{"band", "comb"}}, sfreq).has_value());

    // The truncated sample recording, decimated to 300.307 Hz
    CHECK(session.open(data("mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif")).has_value());
    const double rate = session.sfreq();
    const auto set = [&](const RawFilter& filter) {
        const Expected<void> stored = session.set_filter(filter);
        if (!stored) {
            std::fprintf(stderr, "set_filter: %s\n", stored.error().what());
        }
        return stored.has_value();
    };
    const auto designed = [&](const RawFilter& filter) {
        const Expected<RawFilterDesign> d = design_raw_filter(session.sfreq(), filter, session.samples());
        return d && d->band ? *d->band : DesignedFilter{};
    };

    // Low-pass at 40 Hz: MNE-Python's automatic transition min(max(0.25 f, 2 Hz), Nyquist - f) = 10 Hz
    RawFilter filter = lowpass;
    filter.active = true;
    CHECK(set(filter));
    auto form = form_of();
    CHECK(editable(*form, "filter.lowpass") && !form->field("filter.highpass"));
    CHECK(row_text(*form, "filter.h_trans_bandwidth_auto") == "10.00 Hz");
    CHECK(row_text(*form, "filter.band_filter.transitions") == "10 Hz");
    CHECK(row_text(*form, "filter.band_filter.delay") == "none, non-causal");
    CHECK(same(row_text(*form, "filter.sfreq"), std::format("{:.3f} Hz", rate / 2.0)));
    // Applied once, causal: (N - 1) / 2 samples of delay at every frequency
    filter.design.phase = FilterPhase::Linear;
    CHECK(set(filter));
    const DesignedFilter linear = designed(filter);
    CHECK(same(row_text(*form_of(), "filter.band_filter.delay"), std::format("{:.4g} ms, causal", (static_cast<double>(linear.fir.size()) - 1.0) / 2.0 * 1000.0 / rate)));
    CHECK(same(browse_filter_summary(rate, filter), std::format("FIR Hamming, {} taps, causal", linear.fir.size())));

    // High-pass with a given transition and a Kaiser window
    filter = RawFilter{};
    filter.highpass = 2.0;
    filter.active = true;
    filter.design.l_trans_bandwidth = 1.5;
    filter.design.window = FilterWindow::Kaiser;
    filter.design.kaiser_beta = 8.0;
    CHECK(set(filter));
    form = form_of();
    CHECK(editable(*form, "filter.highpass") && editable(*form, "filter.l_trans_bandwidth") && editable(*form, "filter.kaiser_beta"));
    CHECK(form->get<std::string>("filter.transitions") == "given");
    CHECK(row_text(*form, "filter.band_filter.design").starts_with("firwin, Kaiser"));
    CHECK(browse_filter_summary(rate, filter).starts_with("FIR Kaiser"));
    // Its parameters given: the length the rule gives now, so the design stays
    const DesignedFilter kaiser = designed(filter);
    CHECK(filter_form_params("filter.length_mode", viz::SettingValue(std::string("given")), session) == (JSONObject{{"length", static_cast<double>(kaiser.fir.size())}}));

    // Band-stop of 20 to 80 Hz: its two edges, passing below and above
    filter = RawFilter{};
    filter.highpass = 80.0;
    filter.lowpass = 20.0;
    filter.active = true;
    filter.design.window = FilterWindow::Blackman;
    CHECK(set(filter));
    form = form_of();
    CHECK(form->get<double>("filter.stop_lower") == 20.0 && form->get<double>("filter.stop_upper") == 80.0);
    CHECK(form->get<std::string>("filter.band") == "bandstop");
    CHECK(browse_filter_summary(rate, filter).starts_with("FIR Blackman"));

    // Equiripple of given length: its targets are fields; shorter than Kaiser's estimate (83 taps for 0.1 dB, 60 dB and
    // the 10 Hz transition at 40 Hz), it says that it misses them
    filter = lowpass;
    filter.active = true;
    filter.design.family = FilterFamily::FirEquiripple;
    filter.design.length = 41;
    CHECK(set(filter));
    form = form_of();
    CHECK(editable(*form, "filter.passband_ripple") && editable(*form, "filter.stopband_attenuation") && editable(*form, "filter.length"));
    CHECK(row_text(*form, "filter.band_filter.design") == "FIR equiripple");
    CHECK(warned(*form, "Targets not met"));
    CHECK(browse_filter_summary(rate, filter) == "FIR equiripple, 41 taps, zero phase");
    // A short firwin2 design attenuates its stop band by less than 20 dB
    filter.design.family = FilterFamily::FirWindow;
    filter.design.fir_design = FirDesign::Firwin2;
    filter.design.length = 31;
    CHECK(set(filter));
    CHECK(warned(*form_of(), "Stop band below 20 dB"));

    // Butterworth of order 4, band-pass, forward-backward: 2 N = 8 poles in 4 sections, effective order 16
    filter = bandpass;
    filter.active = true;
    filter.design.family = FilterFamily::Butterworth;
    filter.design.phase = FilterPhase::Zero;
    filter.design.order = 4;
    CHECK(set(filter));
    form = form_of();
    CHECK(form->get<int>("filter.order") == 4 && !form->field("filter.passband_ripple") && !form->field("filter.stopband_attenuation"));
    CHECK(row_text(*form, "filter.band_filter.order") == "8 in 4 SOS, 16 applied");
    CHECK(row_text(*form, "filter.band_filter.design") == "butter, order 4");
    CHECK(form->field("filter.band_filter.stability")->tone == viz::SettingField::Tone::Positive);
    CHECK(browse_filter_summary(rate, filter) == "IIR butter 4, zero phase");
    // Elliptic shows rp and rs, Chebyshev II rs only, the least order both as gpass and gstop
    filter.design.family = FilterFamily::Elliptic;
    filter.design.phase = FilterPhase::Forward;
    CHECK(set(filter));
    form = form_of();
    CHECK(form->field("filter.passband_ripple")->label == "Ripple rp" && form->field("filter.stopband_attenuation")->label == "Atten. rs");
    CHECK(row_text(*form, "filter.band_filter.delay").ends_with(" ms, causal") && row_text(*form, "filter.band_filter.delay").find("\xE2\x80\x93") != std::string::npos);
    filter.design.family = FilterFamily::ChebyshevII;
    CHECK(set(filter));
    form = form_of();
    CHECK(!form->field("filter.passband_ripple") && form->field("filter.stopband_attenuation")->label == "Atten. rs");
    filter.design.family = FilterFamily::ChebyshevI;
    filter.design.order = 0;
    filter.design.l_trans_bandwidth = 0.5;
    CHECK(set(filter));
    form = form_of();
    CHECK(row_text(*form, "filter.order_auto") == std::format("{}", designed(filter).order) && designed(filter).order > 0);
    CHECK(form->field("filter.passband_ripple")->label == "Loss gpass" && form->field("filter.stopband_attenuation")->label == "Atten. gstop");
    // A Butterworth low-pass at 0.05 Hz rings for longer than the 20 s of the recording
    filter = RawFilter{};
    filter.lowpass = 0.05;
    filter.active = true;
    filter.design.family = FilterFamily::Butterworth;
    CHECK(set(filter));
    CHECK(designed(filter).padlen > session.samples());
    CHECK(warned(*form_of(), "Rings longer than the data"));

    // Notches: the IIR notch's Q, the FIR notch's given width; the attenuation at the lines
    filter = RawFilter{};
    filter.notch = {60.0, 120.0};
    filter.active = true;
    filter.notch_design.method = NotchMethod::IirNotch;
    CHECK(set(filter));
    form = form_of();
    CHECK(editable(*form, "filter.notch_quality") && !form->field("filter.notch_width_mode"));
    CHECK(row_text(*form, "filter.notch_filter.design") == "iirnotch, Q 30");
    CHECK(row_text(*form, "filter.notch_filter.attenuation").ends_with(" dB"));
    CHECK(form->get<std::string>("filter.band") == "none" && !form->is_enabled("filter.family"));
    filter.notch_design.method = NotchMethod::Fir;
    filter.notch_design.notch_width = 2.0;
    CHECK(set(filter));
    form = form_of();
    CHECK(form->get<double>("filter.notch_width") == 2.0 && row_text(*form, "filter.notch_filter.design") == "FIR band-stops");
    CHECK(browse_filter_summary(rate, filter).empty()); // no band filter
    // Nothing to filter, and why the last change was not made
    CHECK(set(RawFilter{}));
    form = form_of("the stop band vanishes");
    CHECK(row_text(*form, "filter.none") == "Nothing is filtered");
    CHECK(row_text(*form, "filter.error") == "the stop band vanishes");
    CHECK(!form->is_enabled("filter.active") && !form->is_enabled("filter.notch_method"));
}
} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const TemporaryDirectory dir("test_browse_core");
    test_processing();
    test_commands(dir.path());
    test_analysis_jobs(dir.path());
    test_sample_data(dir.path());
    test_filter_form();
    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("test_browse_core: all checks passed\n");
    return 0;
}
