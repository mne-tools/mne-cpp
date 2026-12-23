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
#include <analyze_ubm_probe.h>
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/command_schema.h>
#include <mne/ml/decoding/universal_brain_probe_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>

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

MNE_TEST_MAIN(TestAnalyzeUBMProbe, MNE_TEST(heldOutDecisions), MNE_TEST(invalidInputs), MNE_TEST(overwritePermission))
