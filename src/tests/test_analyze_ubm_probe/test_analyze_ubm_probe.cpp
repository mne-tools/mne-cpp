//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_analyze_ubm_probe.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Synthetic held-out decisions, frozen interchange and failure semantics through the command registry.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../../apps/common/ubm_event_p.h"
#include <analyze_ubm_probe.h>
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/command_schema.h>
#include <mne/ml/decoding/universal_brain_probe_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

using namespace mne;

namespace
{
constexpr auto command = "analyze.ubm.probe";
constexpr std::int64_t anchor = 9007199254740993LL;

JSONObject held_out_event()
{
    return JSONObject{{"begin", anchor - 1}, {"sample", anchor}, {"end", anchor + 1}, {"condition_id", 7}, {"embedding", JSONArray{3}}};
}
} // namespace

class TestAnalyzeUBMProbe
{
public:
    void initTestCase()
    {
        MNE_VERIFY(m_dir.is_valid());
        MNE_VERIFY(m_registry.add(analyze_ubm_probe_command()));
        MNE_VERIFY(m_registry.add(analyze_ubm_decode_command()));
        const auto entry = m_registry.find(command);
        MNE_VERIFY(entry && !entry->examples.empty());
        MNE_VERIFY(entry->effects == EffectWriteFile);
        m_example = entry->examples.front();
    }

    void heldOutDecisions()
    {
        const auto file = m_dir.file_path("results/probe.json");
        auto params = m_example;
        params["file"] = utf8_from_path(file);
        const auto first = m_registry.invoke(command, params);
        MNE_VERIFY2(first, first.error().message);
        MNE_VERIFY(check_json_schema(*first, m_registry.find(command)->result).empty());
        // Training means 0 and 4, pooled ML variance 1: log odds for 7 against 41 are 4*x - 8.
        MNE_COMPARE((*first)["accuracy"].to_double(), 0.5);
        MNE_COMPARE((*first)["training_end"].to_integer(), 40);
        MNE_COMPARE((*first)["training_events"][1]["condition_id"].to_int(), 7);
        MNE_COMPARE((*first)["training_events"][1]["sample"].to_integer(), 12);
        const auto& decisions = (*first)["decisions"];
        MNE_COMPARE(decisions.to_array().size(), 2U);
        MNE_COMPARE(decisions[0]["scores"][1].to_double(), -8.0);
        MNE_COMPARE(decisions[1]["scores"][1].to_double(), -4.0);
        MNE_COMPARE(decisions[1]["sample"].to_integer(), 52);
        MNE_COMPARE(decisions[1]["actual"].to_int(), 7);
        MNE_COMPARE(decisions[1]["predicted"].to_int(), 41);
        const auto bytes = read_text_file(file);
        MNE_VERIFY(bytes);
        using Probe = mne::detail::UniversalBrainProbe;
        const Probe::Features features{"synthetic-meg", "meg", "synthetic", "none (synthetic)", "", "", "mean-v1", 1};
        const auto frozen = Probe::fromJson(*bytes, features);
        MNE_VERIFY(frozen);
        MNE_COMPARE(frozen->toJson(), *bytes);

        auto test = params["held_out"].to_object();
        test["events"] = JSONArray{held_out_event()};
        params["held_out"] = test;
        params["overwrite"] = true;
        const auto other = m_registry.invoke(command, JSONDocument::from_json(JSONDocument(params).to_json()).object());
        MNE_VERIFY2(other, other.error().message);
        MNE_COMPARE((*other)["accuracy"].to_double(), 1.0);
        const auto& prediction = (*other)["decisions"][0];
        MNE_COMPARE(prediction["sample"].to_integer(), anchor);
        MNE_COMPARE(prediction["predicted"].to_int(), 7);
        MNE_COMPARE(prediction["scores"][1].to_double(), 4.0);
        std::array<double, 2> scores{};
        const std::array point{3.0};
        MNE_VERIFY(frozen->predict(features, {anchor, point}, scores) == 7);
        MNE_COMPARE(scores[1], prediction["scores"][1].to_double());
        const auto again = read_text_file(file);
        MNE_VERIFY(again && *again == *bytes);
    }

    void invalidInputs()
    {
        const auto file = m_dir.file_path("not-created/probe.json");
        auto params = m_example;
        params["file"] = utf8_from_path(file);
        const auto rejected = [this](const JSONObject& input) {
            const auto result = m_registry.invoke(command, input);
            return !result && result.error().code == "invalid_params";
        };
        auto test = params["held_out"].to_object();
        for (const auto& [key, value] : JSONObject{{"begin", 39}, {"sample", static_cast<double>(anchor)}, {"condition_id", 1}, {"valid", false}, {"embedding", JSONArray{1, 2}}, {"unexpected", 1}}) {
            auto bad = held_out_event();
            bad[key] = value;
            test["events"] = JSONArray{bad};
            params["held_out"] = test;
            MNE_VERIFY2(rejected(params), key);
        }
        JSONArray rows;
        test["events"] = rows;
        params["held_out"] = test;
        MNE_VERIFY(rejected(params));
        auto badValue = held_out_event();
        badValue["embedding"] = JSONArray{std::numeric_limits<double>::infinity()};
        test["events"] = JSONArray{badValue};
        params["held_out"] = test;
        MNE_VERIFY(rejected(params));
        for (int i = 40; i < 40 + 257; ++i) {
            rows.append(JSONObject{{"begin", i}, {"sample", i}, {"end", i + 1}, {"condition_id", 7}, {"embedding", JSONArray{3}}});
        }
        test["events"] = rows;
        params["held_out"] = test;
        MNE_VERIFY(rejected(params));
        test["events"] = JSONArray{held_out_event()};
        test["recording_id"] = "another-clock";
        params["held_out"] = test;
        MNE_VERIFY(rejected(params));
        test["recording_id"] = params["training"]["recording_id"];
        auto features = test["features"].to_object();
        features["feature_id"] = "other-pooling";
        test["features"] = features;
        params["held_out"] = test;
        MNE_VERIFY(rejected(params));
        params["held_out"] = m_example["held_out"];
        params["condition_ids"] = JSONArray{41, 41};
        MNE_VERIFY(rejected(params));
        params["condition_ids"] = JSONArray{41, 7};
        params["shrinkage"] = 0;
        MNE_VERIFY(rejected(params));
        params.remove("shrinkage");
        params.remove("file");
        MNE_VERIFY(rejected(params));
        params["file"] = "";
        MNE_VERIFY(rejected(params));
        MNE_VERIFY(!std::filesystem::exists(file.parent_path()));
    }

    void eventPooling()
    {
        // Two channels with two features each. Neither channel's surrounding context contributes.
        InferenceTensor tokens(std::vector<float>(64, 1000.0f), {1, 32, 2});
        for (int patch : {4, 5, 20, 21}) {
            tokens.data()[2 * patch] = static_cast<float>(patch);
            tokens.data()[2 * patch + 1] = static_cast<float>(-2 * patch);
        }
        const auto pooled = mne::detail::pool_ubm_event(tokens);
        MNE_VERIFY(pooled && pooled->size() == 2);
        MNE_COMPARE((*pooled)[0], 12.5);
        MNE_COMPARE((*pooled)[1], -25.0);
        tokens.data()[40] = std::numeric_limits<float>::infinity();
        MNE_VERIFY(!mne::detail::pool_ubm_event(tokens));
        MNE_VERIFY(!mne::detail::pool_ubm_event(tokens.reshape({2, 16, 2})));
    }

    void recordingIntervals()
    {
        const auto entry = m_registry.find("analyze.ubm.decode");
        MNE_VERIFY(entry && entry->effects == EffectWriteFile && !entry->examples.empty());
        auto params = entry->examples.front();
        const auto file = m_dir.file_path("missing-model/decoded.json");
        params["file"] = utf8_from_path(file);
        params["model"] = utf8_from_path(m_dir.file_path("unavailable.onnx"));
        const auto absent = m_registry.invoke(entry->id, params);
        MNE_VERIFY(!absent && absent.error().code == "not_found" && !absent.error().hint.empty());
#ifdef MNE_ANALYZE_HAS_ONNX
        // A valid encoder port layout is not proof of the model's provenance.
        params["model"] = MNE_UBM_TEST_DATA "ubm_test_encoder.onnx";
        const auto standIn = m_registry.invoke(entry->id, params);
        MNE_VERIFY(!standIn && standIn.error().message.contains("UBM encoder metadata"));
#endif
        auto held = params["held_out"].to_object();
        held["begin"] = params["training"]["end"].to_integer() - 1;
        params["held_out"] = held;
        const auto overlap = m_registry.invoke(entry->id, params);
        MNE_VERIFY(!overlap && overlap.error().code == "invalid_params");
        MNE_VERIFY(!std::filesystem::exists(file.parent_path()));
    }

    void closedFormReplay()
    {
#ifdef MNE_ANALYZE_HAS_ONNX
        checkReplay(MNE_UBM_TEST_DATA "test_only_eeg_moments.onnx", true);
#else
        MNE_SKIP("No ONNX backend");
#endif
    }

    void sampleDecoding()
    {
#ifdef MNE_ANALYZE_HAS_ONNX
        const char* cache = std::getenv("MNE_CPP_UBM_PARITY_DIR");
        if (!cache || !*cache) {
            MNE_SKIP("Set MNE_CPP_UBM_PARITY_DIR to the deterministic xtiny encoder cache");
        }
        checkReplay(utf8_from_path(path_from_utf8(cache) / "universal-brain-xtiny-eeg-fp32-seed33.onnx"), false);
#else
        MNE_SKIP("No ONNX backend");
#endif
    }

    void checkReplay(const std::string& model, bool closedForm)
    {
        const auto raw = resource_path("data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif");
        if (closedForm && !std::filesystem::is_regular_file(raw)) {
            MNE_SKIP("MNE sample recording unavailable");
        }
        const auto entry = m_registry.find("analyze.ubm.decode");
        MNE_VERIFY(entry);
        auto params = entry->examples.front();
        params["raw"] = utf8_from_path(raw);
        params["model"] = model;
        const auto probe = m_dir.file_path(closedForm ? "moments-probe.json" : "sample-probe.json");
        params["file"] = utf8_from_path(probe);
        if (closedForm) {
            params["map_feature"] = 2;
            MNE_VERIFY(!m_registry.invoke(entry->id, params) && !std::filesystem::exists(probe));
            params["map_feature"] = 0;
        }
        const auto decoded = m_registry.invoke(entry->id, params);
        MNE_VERIFY2(decoded, decoded.error().message);
        MNE_VERIFY(check_json_schema(*decoded, entry->result).empty());
        MNE_COMPARE((*decoded)["training_end"].to_integer(), 90000);
        MNE_COMPARE((*decoded)["features"]["mne_cpp.weights"].to_string(), std::string_view(closedForm ? "random initialisation, seed 0" : "random initialisation, seed 33"));
        MNE_COMPARE((*decoded)["channels"].to_array().size(), 60U);
        const auto& rows = (*decoded)["held_out_embeddings"];
        MNE_COMPARE(rows[0]["sample"].to_integer(), 110574);
        if (closedForm) {
            // MNE-Python 1.13.2 and a training-only RobustScaler. Mean and mean square of
            // the first 200 post-event samples across 60 channels, independent of token layout.
            constexpr std::array means{0.6631492635, -0.2138441909, 0.5033817115, -0.2035570132};
            constexpr std::array powers{2.3232117357, 0.4974086843, 0.9530836292, 0.4522057001};
            const auto& map = (*decoded)["sensor_map"];
            MNE_VERIFY(map["frame"].to_string() == "MNI305" && map["feature"].to_int(-1) == 0);
            MNE_COMPARE(map["sensors"].to_array().size(), 60U);
            MNE_COMPARE(map["events"].to_array().size(), 4U);
            // MNE-Python: transform the EEG locations through fsaverage-trans.fif. Average the
            // training-scaled 200 post-event samples at each sensor before taking the maximum.
            constexpr std::array peakNames{"EEG 002", "EEG 053", "EEG 025", "EEG 036"};
            constexpr std::array peaks{1.544085600, 0.372581206, 1.504326342, 0.648867635};
            constexpr double xyz[4][3]{{-0.01343359, 0.07743862, 0.04135503}, {-0.05299708, -0.09402924, 0.01998671}, {-0.08568200, -0.04182114, -0.00551960}, {-0.07650749, -0.06647100, -0.01329056}};
            for (std::size_t i = 0; i < means.size(); ++i) {
                const auto& event = map["events"][i];
                MNE_VERIFY(event["sample"] == rows[i]["sample"]);
                const auto& values = event["values"].to_array();
                MNE_COMPARE(values.size(), 60U);
                std::size_t peak = 0;
                double sum = 0;
                for (std::size_t j = 0; j < values.size(); ++j) {
                    MNE_VERIFY(map["sensors"][j]["name"] == (*decoded)["channels"][j]["name"]);
                    sum += values[j].to_double();
                    if (values[j].to_double() > values[peak].to_double()) {
                        peak = j;
                    }
                }
                MNE_VERIFY(std::abs(sum / 60 - means[i]) < 1e-6);
                MNE_VERIFY(map["sensors"][peak]["name"].to_string() == peakNames[i]);
                MNE_VERIFY(std::abs(values[peak].to_double() - peaks[i]) < 1e-6);
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    MNE_VERIFY(std::abs(map["sensors"][peak]["position_m"][axis].to_double() - xyz[i][axis]) < 1e-7);
                }
                MNE_VERIFY(std::abs(rows[i]["embedding"][0].to_double() - means[i]) < 1e-6);
                MNE_VERIFY(std::abs(rows[i]["embedding"][1].to_double() - powers[i]) < 1e-6);
            }
        } else {
            MNE_VERIFY(!decoded->to_object().contains("sensor_map"));
            // PyTorch xtiny seed 33, float64 mean over tokens 4 and 5, all EEG channels.
            MNE_VERIFY(std::abs(rows[0]["embedding"][0].to_double() + 0.01763166) < 1e-5);
        }
        const auto predictions = closedForm ? std::array{1, 4, 1, 4} : std::array{3, 2, 1, 4};
        for (std::size_t i = 0; i < predictions.size(); ++i) {
            const auto& decision = (*decoded)["decisions"][i];
            MNE_COMPARE(decision["sample"].to_integer(), params["held_out"]["events"][i]["sample"].to_integer());
            MNE_COMPARE(decision["predicted"].to_int(), predictions[i]);
        }
        const auto saved = read_text_file(probe);
        MNE_VERIFY(saved && JSONDocument::from_json(*saved)["training_end"].to_integer() == 90000);
#ifdef MNE_SCAN_EXECUTABLE
        const auto file = m_dir.file_path("held-out.json");
        auto report = decoded->to_object();
        report.remove("training_embeddings");
        report.remove("held_out_embeddings");
        report.remove("decisions");
        report.remove("accuracy");
        MNE_VERIFY(write_text_file(file, JSONDocument(report).to_json()));
        const std::vector<std::string> args{"--headless", "--ubm-replay", utf8_from_path(file), "--probe", params["file"].to_std_string(),
                                            "--ubm-raw", params["raw"].to_std_string(), "--ubm-model", params["model"].to_std_string()};
        const auto result = run_process(path_from_utf8(MNE_SCAN_EXECUTABLE), args);
        MNE_VERIFY2(result.exit_code == 0, result.std_err);
        const auto replay = JSONDocument::from_json(result.std_out).object();
        MNE_COMPARE(replay["mode"].to_std_string(), std::string("offline_raw"));
        MNE_VERIFY(replay["prepare_ns"].is_integer());
        MNE_COMPARE(replay["encode_ns"].to_array().size(), predictions.size());
        MNE_COMPARE(replay["predict_ns"].to_array().size(), predictions.size());
        MNE_COMPARE(replay["accuracy"].to_double(), (*decoded)["accuracy"].to_double());
        MNE_COMPARE(replay["decisions"].to_array().size(), predictions.size());
        for (std::size_t i = 0; i < predictions.size(); ++i) {
            const auto& decision = replay["decisions"][i];
            MNE_COMPARE(decision["sample"].to_integer(), params["held_out"]["events"][i]["sample"].to_integer());
            MNE_COMPARE(decision["predicted"].to_int(), predictions[i]);
            MNE_VERIFY(decision["scores"] == (*decoded)["decisions"][i]["scores"]);
        }
        if (closedForm) {
            // At 600.614990234375 Hz only the second event lands on this grid. Mapping its model
            // anchor back to raw would give 116526, not the true trigger sample 116527.
            report["held_out_embeddings"] = "ignored";
            report["decisions"] = JSONArray{};
            report["accuracy"] = 1.0;
            MNE_VERIFY(write_text_file(file, JSONDocument(report).to_json()));
            auto sliding = args;
            sliding.insert(sliding.end(), {"--ubm-stride-samples", "813"});
            const auto output = run_process(path_from_utf8(MNE_SCAN_EXECUTABLE), sliding);
            MNE_VERIFY2(output.exit_code == 0, output.std_err);
            const auto timeline = JSONDocument::from_json(output.std_out).object();
            MNE_COMPARE(timeline["mode"].to_std_string(), std::string("offline_raw_sliding"));
            MNE_VERIFY(!timeline["causal"].to_bool(true) && !timeline["limitations"].to_string().empty());
            MNE_COMPARE(timeline["model_samples"].to_integer(), 13986);
            MNE_COMPARE(timeline["stride_samples"].to_integer(), 813);
            MNE_VERIFY(timeline["decisions"] == replay["decisions"]);
            MNE_VERIFY(timeline["accuracy"] == replay["accuracy"]);
            const auto& windows = timeline["windows"].to_array();
            MNE_COMPARE(windows.size(), 19U);
            MNE_COMPARE(windows[2]["begin"].to_integer(), 110441);
            MNE_COMPARE(windows[2]["sample"].to_integer(), 111643);
            MNE_COMPARE(windows[2]["end"].to_integer(), 115247);
            MNE_VERIFY(windows[0]["scores"] != windows[2]["scores"]);
            constexpr std::array eventStarts{457, 2439, 4195, 6162};
            std::size_t scored = 0;
            int grid = 0;
            for (const auto& window : windows) {
                const auto start = window["model_begin"].to_integer();
                MNE_COMPARE(window["model_sample"].to_integer(), start + 400);
                MNE_COMPARE(window["model_end"].to_integer(), start + 1600);
                MNE_VERIFY(window["encode_ns"].is_integer() && window["predict_ns"].is_integer());
                MNE_VERIFY(window["predicted"].is_integer() && window["scores"].to_array().size() == 4);
                if (window["on_grid"].to_bool()) {
                    MNE_COMPARE(start, grid * 813);
                    ++grid;
                }
                if (!window["scored"].to_bool()) {
                    MNE_VERIFY(!window.to_object().contains("actual"));
                    continue;
                }
                MNE_VERIFY(scored < eventStarts.size());
                MNE_COMPARE(start, eventStarts[scored]);
                const auto& decision = replay["decisions"][scored];
                for (const auto* key : {"begin", "sample", "end", "actual", "predicted", "scores"}) {
                    MNE_VERIFY(window[key] == decision[key]);
                }
                MNE_VERIFY(window["encode_ns"] == timeline["encode_ns"][scored]);
                MNE_VERIFY(window["predict_ns"] == timeline["predict_ns"][scored]);
                ++scored;
            }
            MNE_COMPARE(scored, 4U);
            MNE_COMPARE(grid, 16);
        }
        report["first_sample"] = report["first_sample"].to_integer() - 1;
        MNE_VERIFY(write_text_file(file, JSONDocument(report).to_json()));
        MNE_COMPARE(run_process(path_from_utf8(MNE_SCAN_EXECUTABLE), args).exit_code, 1);
#endif
    }

    void overwritePermission()
    {
        const auto file = m_dir.file_path("existing.json");
        MNE_VERIFY(write_text_file(file, "keep"));
        auto params = m_example;
        params["file"] = utf8_from_path(file);
        const auto denied = m_registry.invoke(command, params);
        MNE_VERIFY(!denied && denied.error().code == "exists");
        params["overwrite"] = true;
        params["held_out"] = params["training"];
        const auto overlap = m_registry.invoke(command, params);
        MNE_VERIFY(!overlap && overlap.error().code == "invalid_params");
        const auto unchanged = read_text_file(file);
        MNE_VERIFY(unchanged && *unchanged == "keep");
        params["held_out"] = m_example["held_out"];
        MNE_VERIFY(m_registry.invoke(command, params));
        const auto replaced = read_text_file(file);
        MNE_VERIFY(replaced && JSONDocument::from_json(*replaced)["schema"].to_string() == "mne-cpp.ubm-linear-probe/1");
    }

private:
    TemporaryDirectory m_dir;
    CommandRegistry m_registry;
    JSONObject m_example;
};

MNE_TEST_MAIN(TestAnalyzeUBMProbe, MNE_TEST(heldOutDecisions), MNE_TEST(invalidInputs), MNE_TEST(eventPooling), MNE_TEST(recordingIntervals), MNE_TEST(closedFormReplay), MNE_TEST(sampleDecoding), MNE_TEST(overwritePermission))
