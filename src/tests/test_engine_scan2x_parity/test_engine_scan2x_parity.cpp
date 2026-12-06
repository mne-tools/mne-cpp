//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_scan2x_parity.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The engine nodes that replace the MNE Scan 2.x processing plugins, against the plugins' reference outputs.
 *
 * Every node is created through NodeRegistry from the attributes a setup gives it, prepared like the engine prepares
 * it and fed the blocks of the replay each 2.x plugin was captured on (src/tests/test_scan2x_references, see the
 * README there); its published results are compared with the references within their recorded tolerances. Where the
 * node intentionally differs from 2.x (a defect of 2.x fixed in 3.0), the case says so and checks the 3.0 behaviour.
 * Qt-free; the replays are read from MNE-sample-data and mne-cpp-test-data.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/scan2x_reference.h"
#include <mne/base/string_utils.h>
#include <mne/core/covariance.h>
#include <mne/core/evoked_set.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/engine/node.h>
#include <mne/engine/node_registry.h>
#include <mne/engine/nodes/connectivity_stream.h>
#include <mne/engine/nodes/covariance_stream.h>
#include <mne/engine/nodes/evoked_stream.h>
#include <mne/engine/nodes/head_position_stream.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kSampleRaw = "MNE-sample-data/MEG/sample/sample_audvis_raw.fif";
constexpr const char* kHpiRaw = "mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif";

int g_failures = 0;

bool check(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    if (!condition) {
        ++g_failures;
    }
    return condition;
}

/** The file below resources/data, $MNE_DATA or ~/mne_data, where MNE-Python keeps the sample data. */
std::filesystem::path data_path(std::string_view relative)
{
    std::vector<std::filesystem::path> roots{std::filesystem::path(SCAN2X_DATA_DIR), executable_dir() / ".." / "resources" / "data"};
    if (const char* mneData = std::getenv("MNE_DATA")) {
        roots.emplace_back(mneData);
    }
    if (const char* home = std::getenv("HOME")) {
        roots.push_back(std::filesystem::path(home) / "mne_data");
    }
    for (const std::filesystem::path& root : roots) {
        if (std::error_code ec; std::filesystem::exists(root / relative, ec)) {
            return root / relative;
        }
    }
    return roots.front() / relative;
}

/** Calibrated samples of a replay without projectors, as the 2.x capture read them. */
struct Replay
{
    std::shared_ptr<Info> info;
    Eigen::MatrixXd data;
    std::int64_t first = 0; /**< FIFF sample number of the first column. */

    [[nodiscard]] Eigen::Ref<const Eigen::MatrixXd> block(Eigen::Index index, Eigen::Index size) const
    {
        return data.middleCols(index * size, size);
    }
};

std::optional<Replay> replay(const char* file, Eigen::Index samples)
{
    auto raw = read_raw_fif(data_path(file));
    if (!raw) {
        return std::nullopt;
    }
    Replay result;
    result.info = std::make_shared<Info>(raw->info);
    result.first = raw->first_samp;
    Eigen::MatrixXd times;
    if (!raw->read_raw_segment(result.data, times, raw->first_samp, static_cast<int>(raw->first_samp + samples - 1))) {
        return std::nullopt;
    }
    return result;
}

std::optional<scan2x::ScanPluginReference> reference(const char* plugin)
{
    std::string error;
    auto loaded = scan2x::ScanPluginReference::load(scan2x::reference_root() / plugin, error);
    check(loaded.has_value(), std::format("the {} reference loads{}", plugin, error.empty() ? "" : ": " + error));
    return loaded;
}

/** Compares @p actual with the reference array @p name within its tolerance. */
bool matches_array(const scan2x::ScanPluginReference& ref, const std::string& name, const Eigen::MatrixXd& actual)
{
    std::string error;
    const auto expected = ref.array(name, error);
    if (!expected) {
        return check(false, std::format("{}: {}", name, error));
    }
    return check(scan2x::matches(actual, *expected, ref.tolerance_of(name), error), std::format("{} equals the 2.x reference{}", name, error.empty() ? "" : ": " + error));
}

/** A node created by NodeRegistry from @p attributes, prepared for one input of @p info in blocks of @p block. */
template<class T>
std::shared_ptr<T> make_node(std::string_view type, const JSONObject& attributes, const std::shared_ptr<Info>& info, Eigen::Index block)
{
    auto created = NodeRegistry::instance().create(type, attributes);
    if (!check(created.has_value(), std::format("NodeRegistry creates {}{}", type, created ? "" : ": " + created.error().message))) {
        return nullptr;
    }
    auto node = std::dynamic_pointer_cast<T>(*created);
    const std::array inputs{SignalInfo{.channels = info->nchan, .sfreq = info->sfreq, .info = info, .geometry = {}}};
    auto prepared = node->prepare(inputs, block);
    if (!check(prepared.has_value(), std::format("{} prepares{}", type, prepared ? "" : ": " + prepared.error().message))) {
        return nullptr;
    }
    return node;
}

/** Hands one block to a node without outputs. */
bool feed(Node& node, const Eigen::Ref<const Eigen::MatrixXd>& block, std::uint64_t first)
{
    const std::array inputs{BlockView(block.data(), block.rows(), block.cols(), first, 0.0)};
    return node.process(inputs, {}).has_value();
}

JSONArray json_list(const std::vector<int>& values)
{
    JSONArray array;
    array.reserve(values.size());
    for (const int value : values) {
        array.append(value);
    }
    return array;
}

std::vector<int> int_list(const JSONValue& value)
{
    std::vector<int> list;
    if (value.is_array()) {
        list.reserve(value.to_array().size());
        for (std::size_t i = 0; i < value.to_array().size(); ++i) {
            list.push_back(value[i].to_int());
        }
    }
    return list;
}

Eigen::VectorXd row_rms(const Eigen::MatrixXd& matrix)
{
    return (matrix.rowwise().squaredNorm() / static_cast<double>(std::max<Eigen::Index>(1, matrix.cols()))).cwiseSqrt();
}

//=============================================================================================================
// averaging -> EvokedStream
//=============================================================================================================

void evoked_stream_equals_averaging()
{
    std::println("averaging -> evoked_stream");
    const auto ref = reference("averaging");
    if (!ref) {
        return;
    }
    const JSONValue& input = ref->manifest()["input"];
    const int blockSize = input["block_size"].to_int();
    const int blocks = input["blocks"].to_int();
    const auto data = replay(kSampleRaw, static_cast<Eigen::Index>(blockSize) * blocks);
    if (!check(data.has_value(), "the averaging replay is read")) {
        return;
    }
    for (const char* id : {"default", "baseline_reject"}) {
        const JSONValue& capture = ref->capture(id);
        const JSONValue& settings = capture["settings"];
        // The 2.x panels in ms; the node in samples, as the 2.x plugin converted them (int(ms / 1000 * sfreq))
        JSONObject attributes{{"pre_stim", settings["pre_stim_samples"].to_int()},
                              {"post_stim", settings["post_stim_samples"].to_int()},
                              {"trigger_channel", index_of(data->info->ch_names, settings["stim_channel"].to_std_string())},
                              {"trigger_threshold", settings["trigger_threshold"].to_double()},
                              {"averages", settings["num_averages"].to_int()}};
        // The engine averages the declared event codes (allocated in prepare()); 2.x added every code it met
        std::vector<int> codes;
        for (const std::string& code : capture["results"]["nave"].to_object().keys()) {
            codes.push_back(std::stoi(code));
        }
        attributes.insert("event_codes", json_list(codes));
        if (settings["baseline_ms"].is_array()) {
            attributes.insert("baseline", JSONArray{settings["baseline_ms"][0].to_double() / 1000.0, settings["baseline_ms"][1].to_double() / 1000.0});
        }
        if (settings["reject"].is_object()) {
            for (const std::string& type : settings["reject"].to_object().keys()) {
                attributes.insert("reject_" + type, settings["reject"][type].to_double());
            }
        }
        auto node = make_node<EvokedStream>("evoked_stream", attributes, data->info, blockSize);
        if (!node) {
            return;
        }
        // An emission is a block after which a new evoked set was published; its codes are those whose average changed
        std::vector<std::vector<int>> emissions;
        std::uint64_t version = 0;
        EvokedSet previous;
        EvokedSet latest;
        bool processed = true;
        for (int index = 0; index < blocks; ++index) {
            processed = feed(*node, data->block(index, blockSize), static_cast<std::uint64_t>(index) * blockSize) && processed;
            const std::uint64_t now = node->latest(latest);
            if (now == version) {
                continue;
            }
            version = now;
            std::vector<int> changed;
            for (const Evoked& evoked : latest.evoked) {
                const auto before = std::ranges::find(previous.evoked, evoked.comment, &Evoked::comment);
                if (before == previous.evoked.end() || before->nave != evoked.nave || before->data != evoked.data) {
                    changed.push_back(std::stoi(evoked.comment));
                }
            }
            emissions.push_back(std::move(changed));
            previous = latest;
        }
        check(processed, std::format("{}: every block is processed", id));
        const JSONArray& expected = capture["results"]["changed_codes_per_emission"].to_array();
        bool sameSequence = emissions.size() == expected.size();
        for (std::size_t i = 0; sameSequence && i < emissions.size(); ++i) {
            sameSequence = int_list(expected[i]) == emissions[i];
        }
        check(sameSequence, std::format("{}: the emission sequence equals 2.x ({} emissions, 2.x {})", id, emissions.size(), expected.size()));

        // nave per code, the RMS of every channel and the evoked file of the last emission
        std::string error;
        const auto stored = ref->evoked_set(std::string(id) + "/evoked", error);
        if (!check(stored.has_value(), std::format("{}: the 2.x evoked file is read{}", id, error))) {
            continue;
        }
        Eigen::MatrixXd rms(data->info->nchan, static_cast<Eigen::Index>(stored->evoked.size()));
        bool naveEqual = true;
        bool fileEqual = true;
        const scan2x::Tolerance fileTolerance = ref->tolerance_of(std::string(id) + "/evoked");
        for (std::size_t i = 0; i < stored->evoked.size(); ++i) {
            const Evoked& expectedEvoked = stored->evoked[i];
            const auto actual = std::ranges::find(latest.evoked, expectedEvoked.comment, &Evoked::comment);
            if (actual == latest.evoked.end()) {
                naveEqual = false;
                continue;
            }
            naveEqual = naveEqual && actual->nave == capture["results"]["nave"][expectedEvoked.comment].to_int();
            rms.col(static_cast<Eigen::Index>(i)) = row_rms(actual->data);
            std::vector<int> rows;
            rows.reserve(expectedEvoked.info.ch_names.size());
            for (const std::string& name : expectedEvoked.info.ch_names) {
                rows.push_back(index_of(data->info->ch_names, name));
            }
            std::string message;
            fileEqual = fileEqual && scan2x::matches(actual->data(rows, Eigen::placeholders::all), expectedEvoked.data, fileTolerance, message);
            if (!message.empty()) {
                std::println("        code {}: {}", expectedEvoked.comment, message);
            }
        }
        check(naveEqual, std::format("{}: nave per code equals 2.x", id));
        check(fileEqual, std::format("{}: the evoked responses equal the 2.x evoked file within {}", id, fileTolerance.reason));
        matches_array(*ref, std::string(id) + "/rms", rms);
    }
}

//=============================================================================================================
// covariance -> CovarianceStream
//=============================================================================================================

void covariance_stream_equals_covariance()
{
    std::println("covariance -> covariance_stream");
    const auto ref = reference("covariance");
    if (!ref) {
        return;
    }
    const JSONValue& input = ref->manifest()["input"];
    const int blockSize = input["block_size"].to_int();
    const int blocks = input["blocks"].to_int();
    const auto data = replay(kSampleRaw, static_cast<Eigen::Index>(blockSize) * blocks);
    if (!check(data.has_value(), "the covariance replay is read")) {
        return;
    }
    const JSONValue& capture = ref->capture("default");
    // 2.x had one setting, estimationSamples: an emission every that many new samples and a half-life of
    // samples * ln2 / (2 * sfreq) s; the node has the two as parameters of their own
    const int samples = capture["settings"]["estimation_samples"].to_int();
    const double sfreq = data->info->sfreq;
    auto node = make_node<CovarianceStream>("covariance_stream",
                                            JSONObject{{"half_life", samples * std::numbers::ln2 / (2.0 * sfreq)}, {"publish_interval", samples / sfreq}},
                                            data->info, blockSize);
    if (!node) {
        return;
    }
    std::vector<Covariance> emitted;
    std::int64_t version = 0;
    bool processed = true;
    for (int index = 0; index < blocks; ++index) {
        processed = feed(*node, data->block(index, blockSize), static_cast<std::uint64_t>(index) * blockSize) && processed;
        // The summary tells a new publication without regularizing it
        if (const std::int64_t now = (*node->result_summary("covariance"))["version"].to_integer(); now != version) {
            version = now;
            Covariance cov;
            node->latest(cov);
            emitted.push_back(std::move(cov));
        }
    }
    check(processed, "every block is processed");
    const JSONValue& results = capture["results"];
    if (!check(std::ssize(emitted) == results["emissions"].to_int(), std::format("{} covariances are published, as 2.x emitted", emitted.size()))) {
        return;
    }
    const auto expectedNames = results["names"].to_array().to_string_list();
    for (std::size_t i = 0; i < emitted.size(); ++i) {
        const Covariance& cov = emitted[i];
        const std::string n = std::to_string(i + 1);
        check(cov.names == expectedNames && cov.nfree == results["nfree"][i].to_int(), std::format("emission {}: channels and nfree ({}) equal 2.x", n, cov.nfree));
        matches_array(*ref, "default/diagonal_" + n, cov.data.diagonal());
        std::string error;
        const auto stored = ref->covariance("default/covariance_" + n, error);
        if (!check(stored.has_value(), std::format("emission {}: the 2.x covariance file is read{}", n, error))) {
            continue;
        }
        std::vector<int> picks;
        for (const std::string& name : stored->names) {
            picks.push_back(index_of(cov.names, name));
        }
        std::string message;
        check(scan2x::matches(cov.data(picks, picks), stored->data, ref->tolerance_of("default/covariance_" + n), message),
              std::format("emission {}: the covariance equals the 2.x file{}", n, message.empty() ? "" : ": " + message));
    }
}


//=============================================================================================================
// hpi -> HeadPositionStream
//=============================================================================================================

/** The accepted fits a head position node publishes on the replay, fitted on its fit thread one block at a time. */
std::vector<HeadPositionStream::Published> head_positions(const Replay& data, const JSONObject& attributes, int blockSize, int blocks)
{
    std::vector<HeadPositionStream::Published> fits;
    auto node = make_node<HeadPositionStream>("head_position_stream", attributes, data.info, blockSize);
    if (!node) {
        return fits;
    }
    std::uint64_t version = 0;
    bool processed = true;
    for (int index = 0; index < blocks; ++index) {
        processed = feed(*node, data.block(index, blockSize), static_cast<std::uint64_t>(index) * blockSize) && processed;
        // Fitted one block at a time, as 2.x did: a fit that is due waits for nothing else
        processed = node->wait_for_fits(std::chrono::seconds(60)) && processed;
        HeadPositionStream::Published fit;
        if (const std::uint64_t now = node->latest(fit); now != version) {
            version = now;
            fits.push_back(std::move(fit));
        }
    }
    check(processed, "every block is processed and fitted");
    return fits;
}

void head_position_stream_equals_hpi()
{
    std::println("hpi -> head_position_stream");
    const auto ref = reference("hpi");
    if (!ref) {
        return;
    }
    const JSONValue& input = ref->manifest()["input"];
    const int blockSize = input["block_size"].to_int();
    const int blocks = input["blocks"].to_int();
    const auto data = replay(kHpiRaw, static_cast<Eigen::Index>(blockSize) * blocks);
    if (!check(data.has_value(), "the hpi replay is read")) {
        return;
    }
    const JSONValue& capture = ref->capture("default");
    const JSONValue& settings = capture["settings"];
    JSONArray frequencies;
    for (const int hz : int_list(settings["coil_frequencies"])) {
        frequencies.append(hz);
    }
    JSONObject attributes{{"coil_frequencies", frequencies},
                          {"window", settings["window"].to_int()},
                          {"hop", settings["hop"].to_int()},
                          {"continuous", settings["continuous"].to_bool()},
                          {"max_error", settings["max_error_mm"].to_double()},
                          {"rotation_threshold", settings["rotation_threshold_deg"].to_double()},
                          {"ssp", settings["ssp"].to_bool()}};

    // 2.x compared the movement in m with the threshold in mm: a threshold of 3 mm acted as 3 m. Given as 3000 mm,
    // the node reproduces 2.x, reference positions included
    JSONObject as2x = attributes;
    as2x.insert("movement_threshold", 1000.0 * settings["movement_threshold_mm"].to_double());
    const std::vector<HeadPositionStream::Published> fits = head_positions(*data, as2x, blockSize, blocks);
    const JSONValue& results = capture["results"];
    if (!check(std::ssize(fits) == results["fits"].to_int(), std::format("{} fits are accepted and published, as 2.x emitted {}", fits.size(), results["fits"].to_int()))) {
        return;
    }
    const auto count = std::ssize(fits);
    const auto coils = static_cast<Eigen::Index>(fits.front().errors.size());
    Eigen::MatrixXd transforms(16, count);
    Eigen::MatrixXd errors(coils, count);
    Eigen::MatrixXd gof(coils, count);
    Eigen::MatrixXd movement(2, count);
    std::vector<int> ends;
    bool sameFlags = true;
    for (Eigen::Index i = 0; i < count; ++i) {
        const HeadPositionStream::Published& fit = fits[static_cast<std::size_t>(i)];
        transforms.col(i) = fit.dev_head_t.reshaped();
        errors.col(i) = Eigen::Map<const Eigen::VectorXd>(fit.errors.data(), coils);
        gof.col(i) = fit.gof;
        movement(0, i) = fit.movement;
        movement(1, i) = fit.rotation;
        ends.push_back(static_cast<int>(data->first + static_cast<std::int64_t>(fit.end_sample)));
        sameFlags = sameFlags && fit.large_movement == results["large_movement"][static_cast<std::size_t>(i)].to_bool();
    }
    check(ends == int_list(results["end_samples"]), "the fitted windows end where those of 2.x ended");
    check(sameFlags, "large head movements are flagged where 2.x flagged them (2.x thresholds)");
    matches_array(*ref, "default/transforms", transforms);
    matches_array(*ref, "default/errors", errors);
    matches_array(*ref, "default/gof", gof);
    matches_array(*ref, "default/movement", movement);

    // 3.0: the threshold in mm. The head moves 6 mm in the replay, so movements now flag fits that 2.x did not
    JSONObject fixed = attributes;
    fixed.insert("movement_threshold", settings["movement_threshold_mm"].to_double());
    const std::vector<HeadPositionStream::Published> tracked = head_positions(*data, fixed, blockSize, blocks);
    const double threshold = settings["movement_threshold_mm"].to_double() / 1000.0;
    const double rotation = settings["rotation_threshold_deg"].to_double();
    bool consistent = tracked.size() == fits.size();
    int byMovement = 0;
    for (const HeadPositionStream::Published& fit : tracked) {
        consistent = consistent && fit.large_movement == (fit.movement > threshold || fit.rotation > rotation);
        byMovement += fit.large_movement && fit.movement > threshold ? 1 : 0;
    }
    check(consistent && byMovement > 0, std::format("with the movement threshold in mm, {} fit(s) are flagged by their movement (2.x: none)", byMovement));
}


//=============================================================================================================
// neuronalconnectivity -> ConnectivityStream
//=============================================================================================================

Eigen::MatrixXd upper_triangle(const Eigen::MatrixXd& matrix)
{
    const Eigen::Index n = matrix.rows();
    Eigen::MatrixXd values(n * (n + 1) / 2, 1);
    Eigen::Index k = 0;
    for (Eigen::Index col = 0; col < n; ++col) {
        for (Eigen::Index row = 0; row <= col; ++row) {
            values(k++, 0) = matrix(row, col);
        }
    }
    return values;
}

void connectivity_stream_equals_neuronalconnectivity()
{
    std::println("neuronalconnectivity -> connectivity_stream");
    const auto ref = reference("neuronalconnectivity");
    if (!ref) {
        return;
    }
    const JSONValue& input = ref->manifest()["input"];
    const int trialSize = input["block_size"].to_int();
    const int trials = input["blocks"].to_int();
    const auto data = replay(kSampleRaw, static_cast<Eigen::Index>(trialSize) * trials);
    if (!check(data.has_value(), "the connectivity replay is read")) {
        return;
    }
    // 2.x took every incoming block as a trial (one second, int(sfreq) samples); the node cuts trials of trial_length
    // seconds from blocks of any size, here a third of a trial
    const int blockSize = trialSize / 3;
    for (const char* id : {"cor", "coh"}) {
        const JSONValue& capture = ref->capture(id);
        const JSONValue& settings = capture["settings"];
        const JSONObject attributes{{"metric", settings["metric"].to_std_string()},
                                    {"trials", settings["trials"].to_int()},
                                    {"window", settings["window"].to_std_string()},
                                    {"l_freq", settings["band_hz"][0].to_double()},
                                    {"h_freq", settings["band_hz"][1].to_double()},
                                    {"trial_length", 1.0},
                                    {"channels", "grad"}};
        auto node = make_node<ConnectivityStream>("connectivity_stream", attributes, data->info, blockSize);
        if (!node) {
            return;
        }
        std::vector<ConnectivityStream::Published> networks;
        std::uint64_t version = 0;
        bool processed = true;
        for (int index = 0; index < 3 * trials; ++index) {
            processed = feed(*node, data->block(index, blockSize), static_cast<std::uint64_t>(index) * blockSize) && processed;
            processed = node->wait_for_trials(std::chrono::seconds(60)) && processed;
            ConnectivityStream::Published network;
            if (const std::uint64_t now = node->latest(network); now != version) {
                version = now;
                networks.push_back(std::move(network));
            }
        }
        check(processed && node->dropped_trials() == 0, std::format("{}: every block is processed, no trial dropped", id));
        const JSONValue& results = capture["results"];
        if (!check(std::ssize(networks) == results["networks"].to_int() && networks.front().matrix.rows() == results["nodes"].to_int(),
                   std::format("{}: {} networks of {} nodes, as 2.x", id, networks.size(), networks.front().matrix.rows()))) {
            continue;
        }
        bool sameBins = true;
        for (std::size_t i = 0; i < networks.size(); ++i) {
            sameBins = sameBins && networks[i].used_freq_bins == results["used_freq_bins"][i].to_int();
        }
        check(sameBins, std::format("{}: the frequency bins of every network equal 2.x", id));
        for (const int stored : int_list(results["stored_networks"])) {
            matches_array(*ref, std::format("{}/network_{}", id, stored), upper_triangle(networks[static_cast<std::size_t>(stored - 1)].matrix));
        }
    }
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    if (!std::filesystem::exists(data_path(kSampleRaw)) || !std::filesystem::exists(data_path(kHpiRaw))) {
        std::println("MNE_TEST_SKIPPED: MNE-sample-data and mne-cpp-test-data are needed");
        return EXIT_SUCCESS;
    }
    evoked_stream_equals_averaging();
    covariance_stream_equals_covariance();
    head_position_stream_equals_hpi();
    connectivity_stream_equals_neuronalconnectivity();
    std::println("{} failure(s)", g_failures);
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
