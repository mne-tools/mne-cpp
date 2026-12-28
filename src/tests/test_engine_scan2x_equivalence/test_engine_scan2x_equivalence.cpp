//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_scan2x_equivalence.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The engine nodes that replace the MNE Scan 2.x processing plugins, against the plugins' reference outputs.
 *
 * Every node is created through NodeRegistry from the attributes a setup gives it, prepared like the engine prepares
 * it and fed the blocks of the replay each 2.x plugin was captured on (src/tests/test_scan2x_references, see the
 * README there); its published results are compared with the references within their recorded tolerances. Where the
 * node intentionally differs from 2.x (a defect of 2.x fixed in 3.0), the case says so and checks the 3.0 behaviour.
 * Qt-free; the replays use the recordings in MNE-sample-data and mne-cpp-test-data.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/scan2x_reference.h"
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/covariance.h>
#include <mne/core/evoked_set.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/engine/node.h>
#include <mne/engine/node_registry.h>
#include <mne/engine/nodes/connectivity_stream.h>
#include <mne/engine/nodes/covariance_stream.h>
#include <mne/engine/nodes/evoked_stream.h>
#include <mne/engine/nodes/forward_stream.h>
#include <mne/engine/nodes/head_position_stream.h>
#include <mne/engine/nodes/noise_reduction_stream.h>
#include <mne/engine/nodes/source_estimate_stream.h>
#include <mne/fwd/forward.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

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
    for (const char* variable : {"HOME", "USERPROFILE"}) {
        if (const char* home = std::getenv(variable)) {
            roots.push_back(std::filesystem::path(home) / "mne_data");
        }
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
        const JSONValue item(value);
        array.append(item);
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
        // The summary tells a new publication without making the covariance; 2.x emitted it regularized as
        // Covariance::regularize(info, 0.05, 0.05, 0.1) with the projectors applied, where the node publishes the sample
        // covariance (mne.compute_raw_covariance) with nfree the effective number of samples less one
        if (const std::int64_t now = (*node->result_summary("covariance"))["version"].to_integer(); now != version) {
            version = now;
            Covariance cov;
            node->latest(cov);
            Covariance regularized = cov.regularize(*data->info, 0.05, 0.05, 0.1, true, {});
            regularized.nfree = cov.nfree + 1;
            emitted.push_back(std::move(regularized));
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
    // 2.x rounded each fit up to a block boundary: its first 300-sample window began at sample 100.
    const int offset = 2 * blockSize - attributes["window"].to_int();
    for (int index = 0; index < blocks; ++index) {
        const int skip = index == 0 ? offset : 0;
        processed = feed(*node, data.block(index, blockSize).rightCols(blockSize - skip), static_cast<std::uint64_t>(index) * blockSize + skip) && processed;
        // Fitted one block at a time, as 2.x did: a fit that is due waits for nothing else
        processed = node->wait_for_fits(std::chrono::seconds(60)) && processed;
        HeadPositionStream::Published fit;
        if (const std::uint64_t now = node->latest(fit); now != version) {
            version = now;
            fit.end_sample += static_cast<std::uint64_t>(offset);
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
        const JSONValue frequency(hz);
        frequencies.append(frequency);
    }
    JSONObject attributes{{"coil_frequencies", frequencies},
                          {"window", settings["window"].to_int()},
                          {"hop", blockSize},
                          {"continuous", settings["continuous"].to_bool()},
                          {"max_error", settings["max_error_mm"].to_double()},
                          {"rotation_threshold", settings["rotation_threshold_deg"].to_double()},
                          {"ssp", settings["ssp"].to_bool()}};

    if (!check(data->info->dev_head_t.from == FIFFV_COORD_DEVICE && data->info->dev_head_t.to == FIFFV_COORD_HEAD, "the reference maps device to head coordinates")) {
        return;
    }
    const Eigen::Matrix4d initial = data->info->dev_head_t.trans.cast<double>();
    const double threshold = settings["movement_threshold_mm"].to_double() / 1000.0;
    const double rotation = settings["rotation_threshold_deg"].to_double();
    attributes.insert("movement_threshold", settings["movement_threshold_mm"].to_double());
    const std::vector<HeadPositionStream::Published> fits = head_positions(*data, attributes, blockSize, blocks);
    const JSONValue& results = capture["results"];
    if (!check(std::ssize(fits) == results["fits"].to_int(), std::format("{} fits are accepted and published, as 2.x emitted {}", fits.size(), results["fits"].to_int()))) {
        return;
    }
    const auto count = std::ssize(fits);
    const auto coils = static_cast<Eigen::Index>(fits.front().errors.size());
    Eigen::MatrixXd transforms(16, count);
    Eigen::MatrixXd errors(coils, count);
    Eigen::MatrixXd gof(coils, count);
    const auto motion = [](const Eigen::Matrix4d& origin, const Eigen::Matrix4d& pose) {
        const Eigen::Matrix3d relative = pose.topLeftCorner<3, 3>() * origin.topLeftCorner<3, 3>().transpose();
        const double angle = Eigen::AngleAxisd(relative).angle() * 180.0 / std::numbers::pi;
        return Eigen::Vector2d((pose.topRightCorner<3, 1>() - origin.topRightCorner<3, 1>()).norm(), angle);
    };
    Eigen::Matrix4d legacyReference = initial;
    Eigen::MatrixXd legacyMovement(2, count);
    std::vector<int> ends;
    bool sameFlags = true;
    bool retained = true;
    for (Eigen::Index i = 0; i < count; ++i) {
        const HeadPositionStream::Published& fit = fits[static_cast<std::size_t>(i)];
        transforms.col(i) = fit.dev_head_t.reshaped();
        errors.col(i) = Eigen::Map<const Eigen::VectorXd>(fit.errors.data(), coils);
        gof.col(i) = fit.gof;
        ends.push_back(static_cast<int>(data->first + static_cast<std::int64_t>(fit.end_sample)));
        const Eigen::Vector2d expected = motion(initial, fit.dev_head_t);
        retained = retained && std::abs(fit.movement - expected.x()) < 1e-7 && std::abs(fit.rotation - expected.y()) < 1e-4 &&
            fit.large_movement == (expected.x() > threshold || expected.y() > rotation);

        // Reconstruct 2.x from the same poses: a 3 mm threshold acted as 3 m, and each alarm moved the reference.
        legacyMovement.col(i) = motion(legacyReference, fit.dev_head_t);
        const bool flagged = legacyMovement(0, i) > settings["movement_threshold_mm"].to_double() || legacyMovement(1, i) > rotation;
        sameFlags = sameFlags && flagged == results["large_movement"][static_cast<std::size_t>(i)].to_bool();
        if (flagged) {
            legacyReference = fit.dev_head_t;
        }
    }
    check(ends == int_list(results["end_samples"]), "the fitted windows end where those of 2.x ended");
    check(sameFlags, "the same transforms reproduce the 2.x movement flags under its rolling reference");

    // MNE-Python 1.13.2: compute_chpi_amplitudes(tmin=100/600, t_window=0.5, t_step_min=200/600),
    // compute_chpi_locs(t_step_max=200/600), then _fit_chpi_quat on all four coils, not the best three.
    // Inverse-transform the digitized points into device metres for [11300, 11600), during the turn.
    // Using the centre as Python's start shifts these landmarks by 3.3–6.0 mm; matched fits agree within 1 mm.
    const Eigen::Matrix<double, 4, 3> device{{0.0524526, 0.0727805, 0.0185058},
                                             {0.0722548, -0.0123150, -0.0552213},
                                             {-0.0704532, -0.0169504, -0.0589160},
                                             {-0.0501380, 0.0828862, 0.0141599}};
    const auto head = data->info->dig.pick_types({FIFFV_POINT_HPI});
    if (check(ends.size() > 23 && ends[23] == 11600 && head.size() == 4, "the turning-head window and four digitized coils are present")) {
        const auto& pose = fits[23].dev_head_t;
        for (Eigen::Index row = 0; row < device.rows(); ++row) {
            const auto& point = head[static_cast<std::size_t>(row)];
            const Eigen::Vector3d placed = pose.topLeftCorner<3, 3>() * device.row(row).transpose() + pose.topRightCorner<3, 1>();
            check((placed - Eigen::Vector3d(point.r[0], point.r[1], point.r[2])).norm() < 0.001,
                  std::format("coil {} lands within 1 mm of its digitized head position", point.ident));
        }
    }
    matches_array(*ref, "default/transforms", transforms);
    matches_array(*ref, "default/errors", errors);
    matches_array(*ref, "default/gof", gof);
    matches_array(*ref, "default/movement", legacyMovement);
    check(retained && fits.back().large_movement && fits.back().movement > 0.006, "the head stays over 6 mm from the initial dev_head_t after the alarms");

    // The rotation and movement cross their thresholds on the same fit here. Isolate the millimetre limit too.
    attributes.insert("rotation_threshold", 180.0);
    const auto translationOnly = head_positions(*data, attributes, blockSize, blocks);
    bool consistent = translationOnly.size() == fits.size();
    for (const auto& fit : translationOnly) {
        consistent = consistent && fit.large_movement == (motion(initial, fit.dev_head_t).x() > threshold);
    }
    check(consistent && translationOnly.back().large_movement, "the movement limit alone keeps flagging the displaced head");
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


//=============================================================================================================
// noisereduction -> NoiseReductionStream
//=============================================================================================================

Eigen::MatrixXd row_statistics(const Eigen::MatrixXd& matrix)
{
    Eigen::MatrixXd stats(matrix.rows(), 3);
    stats.col(0) = row_rms(matrix);
    stats.col(1) = matrix.rowwise().minCoeff();
    stats.col(2) = matrix.rowwise().maxCoeff();
    return stats;
}

void noise_reduction_stream_equals_noisereduction()
{
    std::println("noisereduction -> noise_reduction_stream");
    const auto ref = reference("noisereduction");
    if (!ref) {
        return;
    }
    const JSONValue& input = ref->manifest()["input"];
    const int blockSize = input["block_size"].to_int();
    const int blocks = input["blocks"].to_int();
    const auto data = replay(kSampleRaw, static_cast<Eigen::Index>(blockSize) * blocks);
    if (!check(data.has_value(), "the noise reduction replay is read")) {
        return;
    }
    // The settings the 2.x capture made through the panels; the SPHARA bases of MNE-CPP's resources
    const std::string bases = (std::filesystem::path(SCAN2X_DATA_DIR) / ".." / "general" / "sphara").lexically_normal().string();
    const std::vector<std::pair<const char*, JSONObject>> variants{
        {"passthrough", JSONObject{}},
        {"ssp", JSONObject{{"ssp", true}}},
        // The 2.x panel's default filter: band pass 1-40 Hz, order 128, cosine design, 0.1 Hz transition, all channels
        {"filter", JSONObject{{"filter", true}, {"filter_type", "bandpass"}, {"l_freq", 1.0}, {"h_freq", 40.0}, {"taps", 128}, {"transition", 0.1}, {"design", "Cosine"}, {"filter_channels", "All"}}},
        {"sphara", JSONObject{{"sphara", true}, {"sphara_system", "VectorView"}, {"sphara_first", 102}, {"sphara_second", 102}, {"sphara_dir", bases}}}};
    for (const auto& [id, attributes] : variants) {
        auto node = make_node<NoiseReductionStream>("noise_reduction_stream", attributes, data->info, blockSize);
        if (!node) {
            return;
        }
        Eigen::MatrixXd output(data->info->nchan, data->data.cols());
        bool processed = true;
        for (int index = 0; index < blocks; ++index) {
            const auto block = data->block(index, blockSize);
            const std::array inputs{BlockView(block.data(), block.rows(), block.cols(), static_cast<std::uint64_t>(index) * blockSize, data->info->sfreq)};
            const std::array outputs{BlockWriteView(output.middleCols(static_cast<Eigen::Index>(index) * blockSize, blockSize).data(), output.rows(), blockSize,
                                                    static_cast<std::uint64_t>(index) * blockSize, data->info->sfreq)};
            processed = node->process(inputs, outputs).has_value() && processed;
        }
        const std::string name(id);
        const bool unchanged = (output - data->data).cwiseAbs().maxCoeff() == 0.0;
        check(processed && unchanged == ref->capture(name)["results"]["output_equals_input"].to_bool(),
              std::format("{}: every block is processed; the output {} the input, as in 2.x", name, unchanged ? "equals" : "differs from"));
        matches_array(*ref, name + "/stats", row_statistics(output));
        if (name != "passthrough") {
            matches_array(*ref, name + "/picks", output(int_list(ref->capture(name)["results"]["picks"]), Eigen::placeholders::all));
        }
    }
}

//=============================================================================================================
// rtclustmne -> SourceEstimateStream
//=============================================================================================================

Eigen::MatrixXd estimate_statistics(const std::vector<Eigen::VectorXd>& estimates)
{
    Eigen::MatrixXd stats(3, std::ssize(estimates));
    for (Eigen::Index i = 0; i < stats.cols(); ++i) {
        const Eigen::VectorXd& estimate = estimates[static_cast<std::size_t>(i)];
        Eigen::Index peak = 0;
        stats(0, i) = estimate.norm();
        stats(1, i) = estimate.cwiseAbs().maxCoeff(&peak);
        stats(2, i) = static_cast<double>(peak);
    }
    return stats;
}

Eigen::MatrixXd every_fifth(const std::vector<Eigen::VectorXd>& estimates)
{
    const Eigen::Index sources = estimates.front().size();
    Eigen::MatrixXd values((sources + 4) / 5, std::ssize(estimates));
    for (Eigen::Index i = 0; i < values.cols(); ++i) {
        for (Eigen::Index row = 0; row < values.rows(); ++row) {
            values(row, i) = estimates[static_cast<std::size_t>(i)](5 * row);
        }
    }
    return values;
}

void source_estimate_stream_equals_rtclustmne()
{
    std::println("rtclustmne -> source_estimate_stream");
    const auto ref = reference("rtclustmne");
    if (!ref) {
        return;
    }
    const JSONValue& input = ref->manifest()["input"];
    const int blockSize = input["block_size"].to_int();
    const int blocks = input["blocks"].to_int();
    const auto data = replay(kSampleRaw, input["last_sample"].to_int() - input["first_sample"].to_int() + 1);
    if (!check(data.has_value(), "the source estimate replay is read")) {
        return;
    }
    const auto attributes_of = [&](const JSONValue& settings) {
        return JSONObject{{"forward", data_path(input["forward"].to_std_string()).string()},
                          {"covariance", data_path(input["covariance"].to_std_string()).string()},
                          {"method", settings["method"].to_std_string()},
                          {"lambda2", settings["lambda2"].to_double()},
                          {"pick_normal", settings["pick_normal"].to_bool()},
                          {"time_point", settings["time_point_samples"].to_double() / data->info->sfreq},
                          {"channel_types", "meg"},
                          {"reject_eog", 150e-6}};
    };

    // Raw blocks: lambda2 1 and the normal component as 2.x localized single blocks; blocks over the EOG limit dropped
    {
        const JSONValue& capture = ref->capture("raw");
        auto node = make_node<SourceEstimateStream>("source_estimate_stream", attributes_of(capture["settings"]), data->info, blockSize);
        if (!node) {
            return;
        }
        std::vector<Eigen::VectorXd> estimates;
        std::vector<int> accepted;
        const int sources = capture["results"]["sources"].to_int();
        std::uint64_t version = 0;
        bool processed = true;
        for (int index = 0; index < blocks; ++index) {
            const auto block = data->block(index, blockSize);
            Eigen::MatrixXd output(sources, blockSize);
            const std::array inputs{BlockView(block.data(), block.rows(), block.cols(), static_cast<std::uint64_t>(index) * blockSize, data->info->sfreq)};
            const std::array outputs{BlockWriteView(output.data(), output.rows(), output.cols(), static_cast<std::uint64_t>(index) * blockSize, data->info->sfreq)};
            processed = node->process(inputs, outputs).has_value() && processed;
            SourceEstimateStream::Published estimate;
            if (const std::uint64_t now = node->latest(estimate); now != version) {
                version = now;
                estimates.push_back(estimate.values);
                accepted.push_back(index);
                processed = estimate.values.isApprox(output.col(0)) && processed;
            }
        }
        const JSONValue& results = capture["results"];
        check(processed, "raw: every block is estimated; the published estimate is the block's first sample");
        check(accepted == int_list(results["inputs"]) && std::ssize(estimates) == results["estimates"].to_int(),
              std::format("raw: {} blocks pass the EOG check and are published, as 2.x estimated them; {} rejected", accepted.size(), node->rejected_blocks()));
        if (!estimates.empty() && check(estimates.front().size() == sources, std::format("raw: {} sources", estimates.front().size()))) {
            matches_array(*ref, "raw/sources", every_fifth(estimates));
            matches_array(*ref, "raw/stats", estimate_statistics(estimates));
        }
    }

    // Averages: lambda2 1/9 and the magnitude of free orientations, scaled by nave, at the first sample of the epoch
    {
        const JSONValue& capture = ref->capture("evoked");
        auto node = make_node<SourceEstimateStream>("source_estimate_stream", attributes_of(capture["settings"]), data->info, blockSize);
        if (!node) {
            return;
        }
        std::vector<Eigen::VectorXd> estimates;
        for (const int start : int_list(capture["results"]["inputs"])) {
            const Eigen::MatrixXd sources = node->apply(data->data.middleCols(start, 300), 4);
            estimates.push_back(sources.col(0));
        }
        if (check(!estimates.empty() && estimates.front().size() == capture["results"]["sources"].to_int(), "evoked: three averages are estimated")) {
            matches_array(*ref, "evoked/sources", every_fifth(estimates));
            matches_array(*ref, "evoked/stats", estimate_statistics(estimates));
        }
    }
}

//=============================================================================================================
// rtfwd -> ForwardStream
//=============================================================================================================

Eigen::MatrixXd every_nth(const Eigen::MatrixXd& matrix, Eigen::Index rows, Eigen::Index cols)
{
    Eigen::MatrixXd picked((matrix.rows() + rows - 1) / rows, (matrix.cols() + cols - 1) / cols);
    for (Eigen::Index r = 0; r < picked.rows(); ++r) {
        for (Eigen::Index c = 0; c < picked.cols(); ++c) {
            picked(r, c) = matrix(r * rows, c * cols);
        }
    }
    return picked;
}

void forward_stream_equals_rtfwd()
{
    std::println("rtfwd -> forward_stream");
    const auto ref = reference("rtfwd");
    const auto hpi = reference("hpi");
    if (!ref || !hpi) {
        return;
    }
    const JSONValue& input = ref->manifest()["input"];
    const JSONValue& settings = ref->capture("full")["settings"];
    const auto data = replay(kHpiRaw, static_cast<Eigen::Index>(hpi->manifest()["input"]["block_size"].to_int()) * hpi->manifest()["input"]["blocks"].to_int());
    if (!check(data.has_value(), "the forward replay is read")) {
        return;
    }
    // The single-layer BEM of the capture (the three-layer default needs about 2 GB); the measurement file gives the
    // sensors, so the registry computes the first solution when it creates the node
    const JSONObject attributes{{"bem", data_path(input["bem"].to_std_string()).string()},
                                {"src", data_path(input["src"].to_std_string()).string()},
                                {"mri_head", data_path(input["mri_head"].to_std_string()).string()},
                                {"meas", data_path(input["file"].to_std_string()).string()},
                                {"atlas", data_path("MNE-sample-data/subjects/sample/label").string()},
                                {"include_meg", settings["include_meg"].to_bool()},
                                {"include_eeg", settings["include_eeg"].to_bool()},
                                {"accurate", settings["accurate"].to_bool()},
                                {"mindist", settings["mindist_mm"].to_double()},
                                // 2.x recomputed for every head position the hpi plugin flagged; here every change counts
                                {"movement_threshold", 0.0},
                                {"rotation_threshold", 0.0}};
    auto node = make_node<ForwardStream>("forward_stream", attributes, data->info, 200);
    if (!node) {
        return;
    }
    const JSONArray& outputs = ref->capture("full")["results"]["outputs"].to_array();
    const auto compare = [&](const ForwardStream::Published& published, std::size_t index) {
        const JSONValue& expected = outputs[index];
        const Forward& fwd = *published.forward;
        std::vector<int> vertices;
        vertices.reserve(static_cast<std::size_t>(fwd.src.size()));
        for (std::int32_t space = 0; space < fwd.src.size(); ++space) {
            vertices.push_back(static_cast<int>(fwd.src[space].vertno.size()));
        }
        const std::string n = std::format("full/output_{}", index + 1);
        check(fwd.sol.row_names == expected["channels"].to_array().to_string_list() && fwd.nchan == expected["nchan"].to_int() && fwd.nsource == expected["nsource"].to_int() &&
                  fwd.sol.data.cols() == expected["gain_cols"].to_int() && fwd.source_ori == expected["source_ori"].to_int() && fwd.coord_frame == expected["coord_frame"].to_int() &&
                  vertices == int_list(expected["source_space_vertices"]) && !published.clustered,
              std::format("{}: channels, sources, orientation and frame equal 2.x", n));
        matches_array(*ref, n + "/gain_picks", every_nth(fwd.sol.data, 10, 100));
        matches_array(*ref, n + "/channel_norms", fwd.sol.data.rowwise().norm());
    };
    std::shared_ptr<const Forward> first;
    {
        ForwardStream::Published published;
        if (!check(node->latest(published) == 1 && published.forward, "the first solution is published")) {
            return;
        }
        compare(published, 0);
        first = published.forward;
    }

    // Starting with the opposite gain changes only the sign of signed dSPM. Binding the measured forward
    // must reverse every row before the first block, even though the channels and source count are unchanged.
    {
        Forward opposite = *first;
        opposite.sol.data *= -1.0;
        SourceEstimateStream fitted(*data->info, std::move(opposite), SourceEstimateStream::Settings{.depth = 0.0f});
        CovarianceStream noise(*data->info);
        noise.update(data->data);
        const auto covariance = noise.covariance();
        if (!check(covariance && fitted.update(*covariance), "the pre-fitted inverse has a noise model")) {
            return;
        }
        const Eigen::MatrixXd probe = data->data.leftCols(2);
        const auto before = fitted.apply(probe);
        const std::array signals{SignalInfo{.channels = data->info->nchan, .sfreq = data->info->sfreq, .info = data->info, .geometry = {}}};
        if (!check(fitted.observe("forward", node) && fitted.prepare(signals, 2), "the inverse adopts the published forward")) {
            return;
        }
        const auto after = fitted.apply(probe);
        check(before.norm() > 0 && after.isApprox(-before, 1e-9), "the observed gain replaces the fitted gain in every signed source row");
    }

    // The head position of the hpi capture's last fit, published by a head position node the forward node observes
    JSONObject fitting{{"window", 300}, {"hop", 200}, {"max_error", 10.0}, {"movement_threshold", 3000.0}, {"rotation_threshold", 5.0}};
    fitting.insert("coil_frequencies", JSONArray{166, 154, 161, 158});
    auto positions = make_node<HeadPositionStream>("head_position_stream", fitting, data->info, 200);
    if (!positions || !check(node->observe("head_position", positions).has_value(), "the forward node observes the head position node")) {
        return;
    }
    // Match the captured 2.x windows ending at 400, 600, ... rather than shifting the first window by 100 samples.
    for (Eigen::Index index = 0; index < data->data.cols() / 200; ++index) {
        const Eigen::Index skip = index == 0 ? 100 : 0;
        static_cast<void>(feed(*positions, data->block(index, 200).rightCols(200 - skip), static_cast<std::uint64_t>(index * 200 + skip)));
        static_cast<void>(positions->wait_for_fits(std::chrono::seconds(60)));
    }
    check(node->wait_until_idle(std::chrono::minutes(10)), "the side thread computed the solution for the new head position");
    std::int32_t sources = 0;
    {
        ForwardStream::Published second;
        if (!check(node->latest(second) >= 2 && second.forward && second.forward != first, "a new solution is published")) {
            return;
        }
        // 2.x changed the emitted solution in place; the first one still holds the gain of the first head position
        matches_array(*ref, "full/output_1/channel_norms", first->sol.data.rowwise().norm());
        first.reset();
        matches_array(*ref, "input/head_position", second.dev_head_t);
        compare(second, 1);
        sources = second.forward->nsource;
    }

    node.reset();
    positions.reset();

    // 3.0: clustering works on computed solutions and is deterministic with a seed (2.x crashed and seeded randomly)
    JSONObject clustering = attributes;
    clustering.insert("clustering", true);
    clustering.insert("seed", 7);
    auto clustered = make_node<ForwardStream>("forward_stream", clustering, data->info, 200);
    if (!clustered) {
        return;
    }
    ForwardStream::Published once;
    clustered->latest(once);
    check(clustered->stage_parameter("seed", std::int64_t{7}).has_value(), "a new seed is staged");
    check(clustered->wait_until_idle(std::chrono::minutes(10)), "the side thread clustered the solution again");
    ForwardStream::Published again;
    check(clustered->latest(again) == 2 && once.clustered && once.forward && again.forward && once.forward->nsource < sources && once.forward->sol.data == again.forward->sol.data,
          std::format("the clustered solution has {} sources and is the same for the same seed", once.forward ? once.forward->nsource : 0));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    if (!std::filesystem::exists(data_path(kSampleRaw)) || !std::filesystem::exists(data_path(kHpiRaw))) {
        std::println("MNE_TEST_SKIPPED: MNE-sample-data and mne-cpp-test-data are needed");
        return EXIT_SUCCESS;
    }
    // An argument runs only the plugins whose name contains it, e.g. "rtfwd"; without one, all but the source-level
    // ones, which CTest runs in processes of their own so that none needs more than 1 GB
    const std::string_view only = argc > 1 ? std::string_view(argv[1]) : std::string_view();
    const auto selected = [only](std::string_view plugin) {
        return only.empty() ? plugin != "rtclustmne" && plugin != "rtfwd" : (only == "all" || plugin.find(only) != std::string_view::npos);
    };
    const std::array<std::pair<std::string_view, void (*)()>, 8> cases{{{"averaging", &evoked_stream_equals_averaging},
                                                                        {"covariance", &covariance_stream_equals_covariance},
                                                                        {"hpi", &head_position_stream_equals_hpi},
                                                                        {"neuronalconnectivity", &connectivity_stream_equals_neuronalconnectivity},
                                                                        {"noisereduction", &noise_reduction_stream_equals_noisereduction},
                                                                        {"rtclustmne", &source_estimate_stream_equals_rtclustmne},
                                                                        {"rtfwd", &forward_stream_equals_rtfwd},
                                                                        {"writetofile", nullptr}}};
    for (const auto& [plugin, run] : cases) {
        // writetofile -> RecordingOutput is checked with the recording node (P5)
        if (run != nullptr && selected(plugin)) {
            run();
        }
    }
    std::println("{} failure(s)", g_failures);
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
