//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_browse_ubm_search.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Browse UBM search and predicted annotations on a synthetic FIFF clock.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <browse_commands.h>
#include <browse_session.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/info.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/command_schema.h>
#include <mne/io/channel_kinds_p.h>
#include <mne/io/fiff/fiff_raw_writer.h>
#include <mne/io/raw_writer.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/command_history.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <limits>
#include <numbers>
#include <vector>

using namespace mne;

namespace
{
constexpr auto command = "browse.ubm.search";
constexpr auto annotate = "browse.ubm.annotate";

JSONObject decode_report(const JSONValue& recording)
{
    const JSONObject features{{"model_id", "universal-brain-xtiny-eeg"}, {"mne_cpp.weights_licence", "CC-BY-NC-4.0"}, {"mne_cpp.attribution", "Example attribution, synthetic test"}, {"mne_cpp.device", "eeg"}};
    const JSONArray decisions{JSONObject{{"sample", 500}, {"actual", 7}, {"predicted", 41}, {"scores", JSONArray{0, -1}}},
                              JSONObject{{"sample", 750}, {"actual", 41}, {"predicted", 7}, {"scores", JSONArray{0, 2}}},
                              JSONObject{{"sample", 1499}, {"predicted", 7}}};
    return JSONObject{{"recording_id", recording}, {"file", "probe.json"}, {"first_sample", 500}, {"last_sample", 1499}, {"sfreq", 250}, {"features", features}, {"condition_ids", JSONArray{41, 7}}, {"decisions", decisions}};
}

JSONObject window(int begin, int sample, int end, double x, double y)
{
    return JSONObject{{"begin", begin}, {"sample", sample}, {"end", end}, {"embedding", JSONArray{x, y}}};
}

/** Write one EEG channel on the nonzero clock of the extraction example. @since 3.0.0 */
bool write_eeg_recording(const std::filesystem::path& path, const std::vector<float>& data)
{
    Info info;
    info.nchan = 1;
    info.sfreq = 500;
    info.lowpass = 250;
    info.ch_names.push_back("Cz");
    info.chs.push_back(mne::detail::make_channel("Cz", "eeg", 0));
    FIFFRawWriter writer;
    RawWriterOptions options;
    options.firstSample = 500;
    return writer.begin(path, info, options) && writer.append(0, RawBlockView(data.data(), 1, std::ssize(data), 1, 1)) && writer.finish();
}
} // namespace

class TestBrowseUBMSearch
{
public:
    void initTestCase()
    {
        MNE_VERIFY(m_dir.is_valid());
        const auto entry = m_app.registry().find(command);
        MNE_VERIFY(entry && entry->effects == EffectObserve && !entry->examples.empty());
        m_params = JSONObject{{"file", "example_raw.fif"}, {"first_sample", 500}, {"last_sample", 1499}, {"sfreq", 250}, {"query_sample", 500}, {"windows", JSONArray{window(500, 500, 750, 1, 0), window(750, 750, 1000, 3, 4)}}};
        const auto closed = m_app.run(command, m_params);
        MNE_VERIFY(!closed && closed.error().code == "disabled");

        const auto annotationEntry = m_app.registry().find(annotate);
        MNE_VERIFY(annotationEntry && annotationEntry->effects == EffectConfigure && !annotationEntry->examples.empty());
        const auto disabled = m_app.run(annotate, annotationEntry->examples.front());
        MNE_VERIFY(!disabled && disabled.error().code == "disabled");

        const auto path = m_dir.file_path("example_raw.fif");
        Info info;
        info.nchan = 1;
        info.sfreq = 250.0f;
        info.lowpass = 125.0f;
        info.ch_names.push_back("Cz");
        info.chs.push_back(mne::detail::make_channel("Cz", "eeg", 0));
        FIFFRawWriter writer;
        RawWriterOptions options;
        options.firstSample = 500;
        const std::array<float, 1000> data{};
        MNE_VERIFY(writer.begin(path, info, options));
        MNE_VERIFY(writer.append(0, RawBlockView(data.data(), 1, 1000, 1, 1)));
        MNE_VERIFY(writer.finish());
        const auto opened = m_app.run("browse.open", JSONObject{{"file", utf8_from_path(path)}});
        MNE_VERIFY2(opened, opened.error().message);
        m_params["file"] = (*opened)["file"];
    }

    void rankAndLocate()
    {
        const auto example = m_app.run(command, m_params);
        MNE_VERIFY2(example, example.error().message);
        MNE_COMPARE((*example)["matches"][0]["similarity"].to_double(), 0.6);
        MNE_COMPARE((*example)["matches"][0]["time"].to_double(), 1.0);

        // Against (3,4) of length 5: parallel, two positive x axes, perpendicular and antiparallel.
        auto params = m_params;
        params["query_sample"] = 750;
        params["windows"] = JSONArray{window(1400, 1499, 1500, 1e300, 0), window(1200, 1250, 1300, -3, -4),
                                      window(950, 1000, 1050, 4, -3), window(700, 750, 800, 3, 4),
                                      window(500, 500, 750, 1, 0), window(600, 625, 700, 6e-300, 8e-300)};
        const auto result = m_app.run(command, JSONDocument::from_json(JSONDocument(params).to_json()).object());
        MNE_VERIFY2(result, result.error().message);
        MNE_VERIFY(check_json_schema(*result, m_app.registry().find(command)->result).empty());
        MNE_COMPARE((*result)["query"]["sample"].to_int(), 750);
        MNE_COMPARE((*result)["query"]["time"].to_double(), 1.0);
        const auto& matches = (*result)["matches"].to_array();
        const std::array anchors{625, 500, 1499, 1000, 1250};
        const std::array times{0.5, 0.0, 3.996, 2.0, 3.0};
        const std::array scores{1.0, 0.6, 0.6, 0.0, -1.0};
        MNE_COMPARE(matches.size(), anchors.size());
        for (std::size_t i = 0; i < anchors.size(); ++i) {
            MNE_COMPARE(matches[i]["sample"].to_int(), anchors[i]);
            MNE_COMPARE(matches[i]["time"].to_double(), times[i]);
            MNE_VERIFY(std::abs(matches[i]["similarity"].to_double() - scores[i]) < 1e-14);
        }
        MNE_COMPARE(matches[2]["begin"].to_int(), 1400);
        MNE_COMPARE(matches[2]["end"].to_int(), 1500);
        params["limit"] = 2;
        const auto top = m_app.run(command, params);
        MNE_VERIFY(top);
        MNE_COMPARE((*top)["matches"].to_array().size(), 2U);
        MNE_VERIFY((*top)["matches"][1] == matches[1]);
        MNE_VERIFY(!m_app.history().can_undo() && m_session.unsaved().empty());
    }

    void refuseInvalidInput()
    {
        const auto rejected = [this](const JSONObject& params) {
            const auto result = m_app.run(command, params);
            return !result && result.error().code == "invalid_params" && !result.error().hint.empty();
        };
        for (const auto& [key, value] : JSONObject{{"file", "other_raw.fif"}, {"first_sample", 0}, {"last_sample", 1500}, {"sfreq", 200}, {"query_sample", 501}, {"limit", 0}, {"windows", JSONArray{window(500, 500, 750, 1, 0)}}}) {
            auto params = m_params;
            params[key] = value;
            MNE_VERIFY2(rejected(params), key);
        }
        for (const auto& [key, value] : JSONObject{{"begin", 499}, {"end", 1501}, {"sample", 750.0}, {"valid", false}, {"unknown", true}}) {
            auto bad = window(750, 750, 1000, 3, 4);
            bad[key] = value;
            auto params = m_params;
            params["windows"] = JSONArray{window(500, 500, 750, 1, 0), bad};
            MNE_VERIFY2(rejected(params), key);
        }
        for (const auto& invalid : {window(500, 500, 600, 1, 0), window(600, 700, 700, 1, 0), window(700, 699, 800, 1, 0),
                                    window(700, 750, 800, 0, 0), window(700, 750, 800, 1, std::numeric_limits<double>::infinity()),
                                    JSONObject{{"begin", 700}, {"sample", 750}, {"end", 800}, {"embedding", JSONArray{1}}}}) {
            auto params = m_params;
            params["limit"] = 1;
            params["windows"] = JSONArray{window(500, 500, 750, 1, 0), window(600, 625, 700, 1, 0), invalid};
            MNE_VERIFY(rejected(params));
        }
        MNE_VERIFY(m_session.is_open() && !m_app.history().can_undo() && m_session.unsaved().empty());
    }

    void extractFrozenWindows()
    {
        BrowseSession session;
        viz::Application app{browse_application_description(), m_dir.file_path("extract-settings")};
        BrowseCommands commands{app, session};
        const auto entry = app.registry().find("browse.ubm.extract");
        MNE_VERIFY(entry && app.computes(entry->id) && !entry->examples.empty());
        auto params = entry->examples.front();
        const auto disabled = app.run(entry->id, params);
        MNE_VERIFY(!disabled && disabled.error().code == "disabled");

        const auto path = m_dir.file_path("synthetic_raw.fif");
        MNE_VERIFY(write_eeg_recording(path, std::vector<float>(40000, 0.0f)));
        MNE_VERIFY(app.run("browse.open", JSONObject{{"file", utf8_from_path(path)}}));
        auto decode = params["decode"].to_object();
        decode["recording_id"] = utf8_from_path(path);
        decode["held_out_embeddings"] = JSONArray{window(0, 1, 2, 1, 0)};
        params["decode"] = decode;
#ifdef MNE_UBM_TEST_DATA
        params["model"] = MNE_UBM_TEST_DATA "test_only_eeg_moments.onnx";
        const auto result = app.run(entry->id, params);
        MNE_VERIFY2(result, result.error().message);
        MNE_VERIFY(check_json_schema(*result, entry->result).empty());
        MNE_VERIFY((*result)["features"] == decode["features"] && (*result)["model_sha256"] == params["model_sha256"]);
        // The weight-free graph returns mean and mean square. Zero input with the supplied training
        // median 6 and scale 3 gives (-2, 4); refitting on this interval would give (0, 0).
        const JSONArray expected{window(20500, 21500, 24500, -2, 4), window(21000, 22000, 25000, -2, 4), window(36500, 37500, 40500, -2, 4)};
        MNE_VERIFY((*result)["windows"].to_array() == expected);
        auto search = result->to_object();
        search.remove("features");
        search.remove("model_sha256");
        search["query_sample"] = 37500;
        const auto ranked = app.run(command, search);
        MNE_VERIFY2(ranked, ranked.error().message);
        MNE_COMPARE((*ranked)["matches"][0]["sample"].to_int(), 21500);
        MNE_COMPARE((*ranked)["matches"][1]["time"].to_double(), 43.0);
        MNE_VERIFY(std::abs((*ranked)["matches"][1]["similarity"].to_double() - 1) < 1e-14);

        const auto originalView = session.view();
        const auto revision = session.analysis_revision();
        auto request = params;
        request["query_sample"] = 37500;
        const auto direct = app.run(entry->id, request);
        MNE_VERIFY2(direct, direct.error().message);
        MNE_VERIFY(check_json_schema(*direct, entry->result).empty());
        MNE_VERIFY(!direct->to_object().contains("windows"));
        auto mixed = result->to_object();
        mixed.insert("query", (*direct)["query"]);
        MNE_VERIFY(!check_json_schema(mixed, entry->result).empty());
        mixed.insert("matches", (*direct)["matches"]);
        MNE_VERIFY(!check_json_schema(mixed, entry->result).empty());
        MNE_VERIFY(!check_json_schema(result->to_object().without({"windows"}), entry->result).empty());
        for (const auto key : {"file", "first_sample", "last_sample", "sfreq", "features", "model_sha256"}) {
            MNE_VERIFY2((*direct)[key] == (*result)[key], key);
        }
        MNE_VERIFY((*direct)["query"] == (*ranked)["query"] && (*direct)["matches"] == (*ranked)["matches"]);

        // Equal vectors tie by original sample, not request order. Neither location is on the 200 Hz grid.
        request["samples"] = JSONArray{37500, 22001, 31000, 35001, 30000, 28500, 25500};
        request["query_sample"] = 35001;
        const auto five = app.run(entry->id, request);
        MNE_VERIFY2(five, five.error().message);
        MNE_COMPARE((*five)["matches"].to_array().size(), 5U);
        request["limit"] = 1;
        const auto top = app.run(entry->id, request);
        MNE_VERIFY2(top, top.error().message);
        const JSONObject query{{"sample", 35001}, {"begin", 34001}, {"end", 38001}, {"time", 69.002}};
        MNE_VERIFY((*top)["query"] == query);
        MNE_COMPARE((*top)["matches"].to_array().size(), 1U);
        const auto& best = (*top)["matches"][0];
        MNE_VERIFY(best == (*five)["matches"][0]);
        MNE_COMPARE(best["sample"].to_int(), 22001);
        MNE_COMPARE(best["begin"].to_int(), 21001);
        MNE_COMPARE(best["end"].to_int(), 25001);
        MNE_COMPARE(best["time"].to_double(), 43.002);
        MNE_VERIFY(std::abs(best["similarity"].to_double() - 1) < 1e-14);

        const auto rejected = [&](const std::string& key, const JSONValue& value) {
            auto bad = params;
            bad[key] = value;
            const auto outcome = app.run(entry->id, bad);
            return !outcome && outcome.error().code == "invalid_params" && !outcome.error().hint.empty();
        };
        MNE_VERIFY(rejected("model_sha256", std::string(64, '0')));
        for (const auto& anchors : {JSONArray{21499, 22000}, JSONArray{21500, 37501}, JSONArray{21500, 21501}, JSONArray{21500, 22000.0}, JSONArray{21500}}) {
            MNE_VERIFY(rejected("samples", anchors));
        }
        MNE_VERIFY(rejected("limit", 1));
        MNE_VERIFY(rejected("query_sample", 21501));
        MNE_VERIFY(rejected("query_sample", 21500.0));
        auto changed = decode["features"].to_object();
        changed["mne_cpp.weights"] = "random initialisation, seed 33";
        for (const auto& [key, value] : JSONObject{{"recording_id", "other.fif"}, {"first_sample", 0}, {"sfreq", 200}, {"training_end", 20499}, {"held_out", JSONObject{{"begin", 20499}, {"end", 40500}}}, {"features", changed}, {"channels", JSONArray{JSONObject{{"name", "Cz"}, {"median", 5}, {"iqr_scale", 3}}}}}) {
            auto bad = decode;
            bad[key] = value;
            MNE_VERIFY2(rejected("decode", bad), key);
        }
        params["query_sample"] = 21500;
        MNE_VERIFY(rejected("limit", 0) && rejected("limit", 256));
        MNE_VERIFY(rejected("model_sha256", std::string(64, '0')));
        MNE_VERIFY(rejected("samples", JSONArray{21500, 21501}));
        auto overlap = decode;
        overlap["held_out"] = JSONObject{{"begin", 20499}, {"end", 40500}};
        MNE_VERIFY(rejected("decode", overlap));
        MNE_VERIFY(session.view() == originalView && session.analysis_revision() == revision && session.annotations().empty());
        MNE_VERIFY(!app.history().can_undo() && session.unsaved().empty());
        MNE_VERIFY(app.run("browse.annotations.add", JSONObject{{"onset", 40.0}, {"description", "BAD movement"}}));
        const auto contaminatedRanking = app.run(entry->id, params);
        MNE_VERIFY(!contaminatedRanking && contaminatedRanking.error().message.contains("BAD movement"));
        params.remove("query_sample");
        const auto contaminated = app.run(entry->id, params);
        MNE_VERIFY(!contaminated && contaminated.error().message.contains("BAD movement"));
#else
        const auto unavailable = app.run(entry->id, params);
        MNE_VERIFY(!unavailable && unavailable.error().message.contains("ONNX Runtime"));
#endif
    }

    void rankExtractedSignal()
    {
        BrowseSession session;
        viz::Application app{browse_application_description(), m_dir.file_path("rank-settings")};
        BrowseCommands commands{app, session};
        const auto path = m_dir.file_path("burst_raw.fif");
        std::vector<float> data(40000, 0.0f);
        for (int i = 22000; i < 27000; ++i) {
            data[i] = static_cast<float>(12 * std::sin(2 * std::numbers::pi * 10 * i / 500));
        }
        MNE_VERIFY(write_eeg_recording(path, data));
        MNE_VERIFY(app.run("browse.open", JSONObject{{"file", utf8_from_path(path)}}));
        const auto entry = app.registry().find("browse.ubm.extract");
        MNE_VERIFY(entry && !entry->examples.empty());
        auto params = entry->examples.front();
        auto decode = params["decode"].to_object();
        decode["recording_id"] = utf8_from_path(path);
        params["decode"] = decode;
        params["samples"] = JSONArray{25500, 37500, 36000};
        params["query_sample"] = 37500;
#ifdef MNE_UBM_TEST_DATA
        params["model"] = MNE_UBM_TEST_DATA "test_only_eeg_moments.onnx";
        const auto ranked = app.run(entry->id, params);
        MNE_VERIFY2(ranked, ranked.error().message);
        // Silence has moments (-2, 4); the scaled 10 Hz burst adds 4^2 / 2 to the second moment.
        // Allow for passband ripple and the finite burst, but require the later silent window first.
        const auto& matches = (*ranked)["matches"].to_array();
        MNE_COMPARE(matches.size(), 2U);
        MNE_COMPARE(matches[0]["sample"].to_int(), 36000);
        MNE_COMPARE(matches[1]["sample"].to_int(), 25500);
        MNE_VERIFY(std::abs(matches[0]["similarity"].to_double() - 1) < 1e-6);
        MNE_VERIFY(std::abs(matches[1]["similarity"].to_double() - 52 / std::sqrt(20.0 * 148)) < 0.001);

        // Independent threshold on the second moment. Silent windows are below 8, the burst is above.
        decode["condition_ids"] = JSONArray{41, 7};
        decode["shrinkage"] = 0.1;
        decode["decisions"] = JSONArray{JSONObject{{"sample", 25500}, {"predicted", 41}}};
        params["decode"] = decode;
        const JSONObject probe{{"schema", "mne-cpp.ubm-linear-probe/1"}, {"features", decode["features"]}, {"condition_ids", decode["condition_ids"]}, {"training_end", 20500}, {"shrinkage", 0.1}, {"origin", JSONArray{0, 0}}, {"weights", JSONArray{0, 1}}, {"bias", JSONArray{0, -8}}};
        for (const auto& [key, value] : JSONObject{{"training_end", 20499}, {"condition_ids", JSONArray{7, 41}}, {"shrinkage", 0.2}, {"weights", JSONArray{1}}}) {
            auto bad = probe;
            bad[key] = value;
            params["probe"] = bad;
            MNE_VERIFY2(!app.run(entry->id, params), key);
        }
        params["probe"] = probe;
        const auto scored = app.run(entry->id, params);
        MNE_VERIFY2(scored, scored.error().message);
        MNE_VERIFY(check_json_schema(*scored, entry->result).empty());
        MNE_VERIFY((*scored)["matches"] == (*ranked)["matches"] && session.annotations().empty());
        const auto& predictions = (*scored)["predictions"];
        const auto& rows = predictions["decisions"].to_array();
        MNE_COMPARE(rows.size(), 3U);
        const std::array samples{25500, 36000, 37500};
        for (std::size_t i = 0; i < samples.size(); ++i) {
            MNE_COMPARE(rows[i]["sample"].to_int(), samples[i]);
            MNE_COMPARE(rows[i]["predicted"].to_int(), i == 0 ? 7 : 41);
            MNE_COMPARE(rows[i]["scores"][0].to_double(), 0.0);
            MNE_VERIFY(std::abs(rows[i]["scores"][1].to_double() - (i == 0 ? 4.0 : -4.0)) < 0.1);
        }
        params.remove("query_sample");
        const auto vectors = app.run(entry->id, params);
        MNE_VERIFY(vectors && (*vectors)["predictions"] == predictions && check_json_schema(*vectors, entry->result).empty());
        MNE_VERIFY(app.run(annotate, JSONObject{{"decode", predictions}}));
        MNE_COMPARE(session.annotations().size(), 3U);
        MNE_VERIFY(session.annotations()[0].description == "UBM/7" && session.annotations()[0].onset == 50.0);
        MNE_VERIFY(session.annotations()[1].description == "UBM/41" && session.annotations()[1].onset == 71.0);
#else
        const auto unavailable = app.run(entry->id, params);
        MNE_VERIFY(!unavailable && unavailable.error().message.contains("ONNX Runtime"));
#endif
    }

    void rejectInvalidPredictions()
    {
        auto report = decode_report(m_params["file"]);
        const auto rejected = [this, &report](const std::string& key, const JSONValue& value) {
            auto bad = report;
            bad[key] = value;
            const auto result = m_app.run(annotate, JSONObject{{"decode", bad}});
            return !result && result.error().code == "invalid_params" && !result.error().hint.empty() && m_session.annotations().empty() &&
                !m_app.history().can_undo() && m_session.unsaved().empty();
        };
        for (const auto& [key, value] : JSONObject{{"recording_id", "probe.json"}, {"first_sample", 0}, {"last_sample", 1500}, {"sfreq", 200}, {"decisions", JSONArray{}}, {"condition_ids", JSONArray{41, 41}}, {"held_out", JSONObject{}}}) {
            MNE_VERIFY2(rejected(key, value), key);
        }
        for (const auto& [key, value] : JSONObject{{"model_id", " "}, {"mne_cpp.attribution", ""}, {"mne_cpp.weights_licence", ""}}) {
            auto features = report["features"].to_object();
            features[key] = value;
            MNE_VERIFY2(rejected("features", features), key);
        }
        const auto first = report["decisions"][0];
        for (const auto& bad : {JSONObject{{"sample", 500}, {"predicted", 7}}, JSONObject{{"sample", 499}, {"predicted", 7}},
                                JSONObject{{"sample", 1500}, {"predicted", 7}}, JSONObject{{"sample", 750.0}, {"predicted", 7}},
                                JSONObject{{"sample", 750}, {"actual", 41}}, JSONObject{{"sample", 750}, {"predicted", 1}},
                                JSONObject{{"sample", 750}, {"predicted", 7.0}}, JSONObject{{"sample", 750}, {"predicted", 7}, {"scores", JSONArray{0, 1, 2}}},
                                JSONObject{{"sample", 750}, {"predicted", 7}, {"scores", JSONArray{0, -1}}},
                                JSONObject{{"sample", 750}, {"predicted", 7}, {"scores", JSONArray{0, 0}}},
                                JSONObject{{"sample", 750}, {"predicted", 7}, {"scores", JSONArray{1, 2}}}}) {
            MNE_VERIFY(rejected("decisions", JSONArray{first, bad}));
        }
        MNE_VERIFY(rejected("held_out", JSONObject{{"begin", 500}, {"end", 1500}, {"events", JSONArray{JSONObject{{"sample", 500}}, JSONObject{{"sample", 751}}, JSONObject{{"sample", 1499}}}}}));
    }

    void annotatePredictions()
    {
        MNE_VERIFY(m_app.run("browse.annotations.add", JSONObject{{"onset", 0.25}, {"description", "existing"}}));
        MNE_VERIFY(m_app.run("browse.annotations.save", JSONObject{{"file", utf8_from_path(m_dir.file_path("existing-annot.fif"))}}));
        MNE_VERIFY(m_session.unsaved().empty());
        auto report = decode_report(m_params["file"]);
        report["held_out"] = JSONObject{{"begin", 500}, {"end", 1500}, {"events", JSONArray{JSONObject{{"sample", 500}}, JSONObject{{"sample", 750}}, JSONObject{{"sample", 1499}}}}};
        const JSONObject params{{"decode", report}};
        const auto result = m_app.run(annotate, JSONDocument::from_json(JSONDocument(params).to_json()).object());
        MNE_VERIFY2(result, result.error().message);
        MNE_VERIFY(check_json_schema(*result, m_app.registry().find(annotate)->result).empty());
        const auto& rows = (*result)["annotations"].to_array();
        MNE_COMPARE(rows.size(), 3U);
        MNE_COMPARE(m_session.annotations().size(), 4U);
        MNE_VERIFY(!m_session.unsaved().empty() && m_session.bad_spans().empty());
        // MNE-Python 1.13.2 events_from_annotations at 250 Hz, first_samp=500: samples 500, 750 and 1499.
        const std::array times{0.0, 1.0, 3.996};
        const std::array descriptions{"UBM/41", "UBM/7", "UBM/7"};
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto& point = m_session.annotations()[i + 1];
            MNE_COMPARE(point.onset, times[i]);
            MNE_COMPARE(point.duration, 0.0);
            MNE_VERIFY(point.description == descriptions[i]);
            MNE_VERIFY(rows[i] == browse_annotation_json(point));
            const auto& extras = rows[i]["extras"];
            MNE_VERIFY(extras["sample"] == report["decisions"][i]["sample"] && extras["predicted"] == report["decisions"][i]["predicted"]);
            MNE_VERIFY(!extras.to_object().contains("actual"));
            for (const auto key : {"model_id", "mne_cpp.weights_licence", "mne_cpp.attribution"}) {
                MNE_VERIFY(extras[key] == report["features"][key]);
            }
        }
        const auto listed = m_app.run("browse.annotations.list");
        MNE_VERIFY(listed && (*listed)["annotations"][1]["extras"] == rows[0]["extras"]);
        MNE_VERIFY(m_app.run("edit.undo"));
        MNE_VERIFY(m_session.annotations().size() == 1 && m_session.annotations()[0].description == "existing" && m_session.unsaved().empty());
        report["recording_id"] = "wrong.fif";
        MNE_VERIFY(!m_app.run(annotate, JSONObject{{"decode", report}}));
        MNE_VERIFY(m_app.run("edit.redo"));
        const auto redone = m_app.run("browse.annotations.list");
        MNE_VERIFY(redone && *redone == *listed);

        const JSONObject document{{"file", utf8_from_path(m_dir.file_path("session.json"))}};
        MNE_VERIFY(m_app.run("app.save", document));
        MNE_VERIFY(m_app.run("browse.close", JSONObject{{"discard", true}}));
        MNE_VERIFY(m_app.run("app.open", document));
        const auto restored = m_app.run("browse.annotations.list");
        MNE_VERIFY(restored && *restored == *listed);

        const JSONObject file{{"file", utf8_from_path(m_dir.file_path("predictions-annot.fif"))}};
        MNE_VERIFY(m_app.run("browse.annotations.save", file));
        MNE_VERIFY(m_app.run("browse.annotations.load", file));
        // FIFF sorts by onset: the existing annotation at 0.25 s now follows the first prediction.
        const auto loaded = m_app.run("browse.annotations.list");
        MNE_VERIFY(loaded && (*loaded)["annotations"][0]["extras"] == rows[0]["extras"]);
        MNE_VERIFY((*loaded)["annotations"][3]["extras"] == rows[2]["extras"]);
        MNE_COMPARE((*loaded)["annotations"][3]["onset"].to_double(), 3.996);
    }

private:
    TemporaryDirectory m_dir{"test_browse_ubm_search"};
    BrowseSession m_session;
    viz::Application m_app{browse_application_description(), m_dir.file_path("settings")};
    BrowseCommands m_commands{m_app, m_session};
    JSONObject m_params;
};

MNE_TEST_MAIN(TestBrowseUBMSearch, MNE_TEST(rankAndLocate), MNE_TEST(refuseInvalidInput), MNE_TEST(extractFrozenWindows), MNE_TEST(rankExtractedSignal), MNE_TEST(rejectInvalidPredictions), MNE_TEST(annotatePredictions))
