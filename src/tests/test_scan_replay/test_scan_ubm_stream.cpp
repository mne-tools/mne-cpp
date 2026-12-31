//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_scan_ubm_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    In-memory acquisition, analytic token grid and frozen two-condition UBM discriminant.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "scan_session.h"
#include "scan_ubm_stream.h"
#include <mne/acq/sample_stream.h>
#include <mne/base/json.h>
#include <mne/mna/engine_setup.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <limits>
#include <semaphore>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

using namespace mne;
using namespace std::chrono_literals;

namespace
{
using Stream = ScanUBMStream;
constexpr double unit = 0x1p-20;

std::vector<Stream::Channel> calibration()
{
    return {{"A", unit, 2 * unit, {-0.04f, 0, 0.07f}}, {"B", -unit, unit, {0.04f, 0, 0.07f}}};
}

StreamInfo input()
{
    StreamInfo info;
    info.sfreq = 200;
    info.format = SampleFormat::Float64;
    info.replayFirstSample = 25800;
    for (const auto& channel : calibration()) {
        auto& row = info.channels.emplace_back();
        row.name = channel.name;
        row.kind = StreamChannelKind::Eeg;
        row.unit = StreamUnit::Volt;
    }
    return info;
}

std::string probe(const std::string& recipe = Stream::recipe(calibration()), const std::string& modality = "eeg", std::int64_t trainingEnd = 25800)
{
    const JSONObject features{{"model_id", "synthetic-" + modality}, {"mne_cpp.device", modality}, {"mne_cpp.weights", "synthetic"}, {"mne_cpp.weights_licence", "none (synthetic)"}, {"mne_cpp.weights_sha256", ""}, {"mne_cpp.attribution", ""}, {"feature_id", recipe}, {"dimensions", 1}};
    return JSONDocument(JSONObject{{"schema", "mne-cpp.ubm-linear-probe/1"}, {"features", features}, {"condition_ids", JSONArray{7, 2}}, {"training_end", trainingEnd}, {"shrinkage", 0.1}, {"origin", JSONArray{0}}, {"weights", JSONArray{4}}, {"bias", JSONArray{0, -8}}}).to_json();
}

// Each token is the first value of its 100-sample patch. Pooling must average patches 4 and 5 on both rows.
InferenceTensor tokens(const InferenceTensor& x, const InferenceTensor& positions)
{
    if (x.shape() != std::vector<std::int64_t>{1, 2, 1600} || positions.shape() != std::vector<std::int64_t>{1, 2, 3} ||
        positions.data()[0] != -0.04f || positions.data()[3] != 0.04f) {
        return {};
    }
    std::vector<float> grid(32);
    for (std::size_t i = 0; i < grid.size(); ++i) {
        grid[i] = x.data()[100 * i];
    }
    return InferenceTensor(std::move(grid), {1, 32, 1});
}

Stream::Encoder encoder()
{
    return {{"synthetic-eeg", "eeg", "synthetic", "none (synthetic)", {}, {}, {}, 1}, tokens, 2};
}
} // namespace

class TestScanUBMStream
{
public:
    void readsIrregularBlocks();
    void excludesTrainingPrefix();
    void countsOnlyHeldOutLoss();
    void rejectsInvalidTraining();
    void invalidatesBeforeReaderCatchesUp();
    void withdrawsOnUnreadOverrun();
    void observesSyntheticSession();
    void rejectsIncompatibleCalibration();
    void checksMegUnitsAndPositions();
    void restartsAfterGaps();
    void dropsWithoutWaiting();
    void recoversAfterFailure();
};

void TestScanUBMStream::readsIrregularBlocks()
{
    SampleStreamOptions options;
    options.capacitySamples = 2048;
    options.mirror = false;
    options.lockMemory = false;
    auto writer = StreamWriter::create(input(), options);
    MNE_VERIFY(writer);
    auto channels = calibration();
    auto backend = encoder();
    std::vector<std::vector<float>> windows;
    backend.encode = [&](const InferenceTensor& x, const InferenceTensor& positions) {
        windows.emplace_back(x.data(), x.data() + x.size());
        return tokens(x, positions);
    };
    auto stream = Stream::attach(writer->stream(), channels, 813, probe(), std::move(backend));
    MNE_VERIFY(stream);
    channels[0].iqr = 100;
    std::size_t delivered = 0;
    for (const std::size_t count : {1000, 599, 1, 813}) {
        auto view = writer->beginWrite(count);
        MNE_VERIFY(view);
        std::vector<double> data(count * 2, unit);
        for (std::size_t i = 0; i < count; ++i) {
            const auto sample = delivered + i;
            data[2 * i] = unit + 2 * unit * (sample == 0 ? -100.0 : static_cast<double>(sample) / 128);
        }
        MNE_VERIFY(encode(StridedMatrixRef<const double>::columnMajor(data.data(), 2, count), *view));
        writer->commit(count);
        std::size_t read = 0;
        while (read < count) {
            const auto block = (*stream)->poll();
            MNE_VERIFY(block && *block > 0 && *block <= 200);
            read += *block;
        }
        const auto idle = (*stream)->poll();
        MNE_VERIFY(idle && *idle == 0);
        (*stream)->drain();
        delivered += count;
        const auto report = (*stream)->report();
        MNE_VERIFY(report.replay && report.lookahead == 6s);
        if (delivered < 1600) {
            MNE_VERIFY(!report.latest && windows.empty());
            MNE_COMPARE(report.queueWait.count, 0u);
            continue;
        }
        MNE_VERIFY(report.latest);
        const auto& result = *report.latest;
        const auto offset = static_cast<std::int64_t>(delivered) - 1600;
        MNE_COMPARE(result.window.begin, 25800 + offset);
        MNE_COMPARE(result.window.sample, 26200 + offset);
        MNE_COMPARE(result.window.end, 27400 + offset);
        MNE_COMPARE(result.window.modelBegin, offset);
        MNE_COMPARE(result.blockEnd, result.window.end);
        MNE_COMPARE(result.blockDelaySamples(), 0);
        MNE_COMPARE(result.predicted, 2);
        MNE_COMPARE(result.scores[0], 0.0);
        MNE_COMPARE(result.scores[1], (900.0 + 2.0 * static_cast<double>(offset)) / 128 - 4);
        MNE_COMPARE(windows.back().front(), offset == 0 ? -20.0f : 813.0f / 128);
        MNE_COMPARE(windows.back()[1599], static_cast<float>(delivered - 1) / 128);
        MNE_COMPARE(windows.back().back(), 2.0f);
    }
    const auto report = (*stream)->report();
    MNE_COMPARE(report.queueWait.count, 2u);
    MNE_COMPARE(report.compute.count, 2u);
    MNE_COMPARE(report.fromReady.count, 2u);
    MNE_VERIFY(report.queueWait.max <= report.fromReady.max);
    MNE_VERIFY(report.compute.p50 <= report.compute.p99 && report.compute.p99 <= report.fromReady.p99);
}

void TestScanUBMStream::excludesTrainingPrefix()
{
    auto info = input();
    info.replayFirstSample = 25563;
    SampleStreamOptions options;
    options.capacitySamples = 2048;
    options.lockMemory = false;
    auto writer = StreamWriter::create(info, options);
    MNE_VERIFY(writer);
    // Training ends 37 samples into read 2. Quartile ranks 59, 118, 177 give (0, 1, 2) and (-1.5, -1, -0.5) in units of 2^-20 V.
    const std::vector<Stream::ChannelFeatures> features{{"A", {-0.04f, 0, 0.07f}}, {"B", {0.04f, 0, 0.07f}}};
    std::vector<double> data(2 * 2000, unit);
    for (int i = 0; i < 237; ++i) {
        data[2 * i] = (i - 59) * unit / 59;
        data[2 * i + 1] = -i * unit / 118;
    }
    data[2 * (237 + 400)] = 9 * unit;
    const auto fitted = Stream::fitCalibration(info, features, data, 25800);
    MNE_VERIFY(fitted && fitted->size() == 2);
    MNE_COMPARE((*fitted)[0].median, unit);
    MNE_COMPARE((*fitted)[0].iqr, 2 * unit);
    MNE_COMPARE((*fitted)[1].median, -unit);
    MNE_COMPARE((*fitted)[1].iqr, unit);
    MNE_VERIFY(Stream::recipe(*fitted) == Stream::recipe(calibration()));

    auto poisoned = data;
    for (std::size_t i = 2 * 237; i < poisoned.size(); ++i) {
        poisoned[i] = i % 2 == 0 ? 1e20 : -1e20;
    }
    poisoned[2 * 237] = std::numeric_limits<double>::quiet_NaN();
    const auto refit = Stream::fitCalibration(info, features, poisoned, 25800);
    MNE_VERIFY(refit && Stream::recipe(*refit) == Stream::recipe(*fitted));
    MNE_VERIFY(!Stream::prepare(info, *fitted, 800, probe(Stream::recipe(*fitted), "eeg", 25799), encoder()));
    auto stream = Stream::attach(writer->stream(), *fitted, 800, probe(), encoder());
    MNE_VERIFY(stream);
    // The first held-out window ends 37 samples into read 10.
    auto view = writer->beginWrite(2000);
    MNE_VERIFY(view);
    MNE_VERIFY(encode(StridedMatrixRef<const double>::columnMajor(data.data(), 2, 2000), *view));
    writer->commit(2000);
    for (int i = 0; i < 10; ++i) {
        const auto read = (*stream)->poll();
        MNE_VERIFY(read && *read == 200u);
    }
    (*stream)->drain();
    const auto report = (*stream)->report();
    MNE_VERIFY(report.latest);
    MNE_COMPARE(report.discontinuities, 0u);
    MNE_COMPARE(report.latest->window.begin, 25800);
    MNE_COMPARE(report.latest->window.modelBegin, 237);
    MNE_COMPARE(report.latest->window.sample, 26200);
    MNE_COMPARE(report.latest->window.end, 27400);
    MNE_COMPARE(report.lookaheadSamples, 1200);
    MNE_COMPARE(report.latest->blockEnd, 27563); // 25563 + 10 * 200, not the required context end.
    MNE_COMPARE(report.latest->blockDelaySamples(), 163);
    MNE_COMPARE(report.queueWait.count, 1u);
    MNE_VERIFY(report.queueWait.max <= report.fromReady.max);
    MNE_COMPARE(report.latest->scores[1], 0.0); // 4 + 0 + 2 + 2 - 8

    const auto status = scan_ubm_status_json(report);
    MNE_VERIFY(status["replay"].to_bool());
    MNE_COMPARE(status["latest"]["begin_sample"].to_integer(), 25800);
    MNE_COMPARE(status["latest"]["anchor_sample"].to_integer(), 26200);
    MNE_COMPARE(status["latest"]["end_sample"].to_integer(), 27400);
    MNE_COMPARE(status["latest"]["block_end_sample"].to_integer(), 27563);
    MNE_COMPARE(status["latest"]["block_delay_samples"].to_integer(), 163);
    const auto& host = status["host"];
    MNE_COMPARE(host["queue_wait"]["max_us"].to_double(-1), static_cast<double>(report.queueWait.max.count()) / 1000.0);
    MNE_COMPARE(host["compute"]["p99_us"].to_double(-1), static_cast<double>(report.compute.p99.count()) / 1000.0);
    MNE_COMPARE(host["from_ready"]["mean_us"].to_double(-1), static_cast<double>(report.fromReady.mean.count()) / 1000.0);
}

void TestScanUBMStream::countsOnlyHeldOutLoss()
{
    auto info = input();
    info.replayFirstSample = 25563; // Training ends at 25800, after 237 samples.
    SampleStreamOptions options;
    options.capacitySamples = 2048;
    options.lockMemory = false;
    options.mirror = false;
    // The oldest retained sample falls before, at or three samples past the training boundary.
    for (const std::size_t overwritten : {200, 237, 240}) {
        auto writer = StreamWriter::create(info, options);
        MNE_VERIFY(writer);
        auto stream = Stream::attach(writer->stream(), calibration(), 800, probe(), encoder());
        MNE_VERIFY(stream);
        auto& sink = **stream;
        for (const auto count : {options.capacitySamples, overwritten}) {
            auto view = writer->beginWrite(count);
            MNE_VERIFY(view);
            const std::vector<double> data(2 * count, unit);
            MNE_VERIFY(encode(StridedMatrixRef<const double>::columnMajor(data.data(), 2, count), *view));
            writer->commit(count);
        }
        const bool gap = overwritten == 240;
        const auto first = sink.poll();
        MNE_VERIFY(first && *first == 200u);
        const auto status = scan_ubm_status_json(sink.report());
        MNE_VERIFY(status["state"].to_string() == (gap ? "stale" : "waiting"));
        MNE_COMPARE(status["reported_lost_samples"].to_integer(-1), gap ? 3 : 0);
        MNE_COMPARE(status["discontinuities"].to_integer(-1), gap ? 1 : 0);

        for (int i = 1; i < 9; ++i) {
            const auto count = sink.poll();
            MNE_VERIFY(count && *count == 200u);
        }
        sink.drain();
        const auto report = sink.report();
        MNE_VERIFY(report.latest && !report.stale);
        MNE_COMPARE(report.latest->window.begin, gap ? 25803 : 25800);
        MNE_COMPARE(report.latest->window.sample, gap ? 26203 : 26200);
        MNE_COMPARE(report.latest->blockDelaySamples(), overwritten == 200 ? 163 : 0);
        MNE_COMPARE(report.compute.count, 1u);
    }
}

void TestScanUBMStream::rejectsInvalidTraining()
{
    auto info = input();
    info.replayFirstSample.reset();
    std::vector<Stream::ChannelFeatures> features{{"A", {-0.04f, 0, 0.07f}}, {"B", {0.04f, 0, 0.07f}}};
    std::vector<double> samples{0, 0, unit, unit, 2 * unit, 2 * unit, 3 * unit, 3 * unit, 4 * unit, 4 * unit};
    const auto fit = [&](std::int64_t end = 5) {
        return Stream::fitCalibration(info, features, samples, end);
    };
    MNE_VERIFY(fit());
    MNE_VERIFY(!fit(0) && !fit(1) && !fit(6));
    info.replayFirstSample = std::numeric_limits<std::int32_t>::max();
    const std::int64_t first = *info.replayFirstSample;
    MNE_VERIFY(!fit(std::numeric_limits<std::int64_t>::min()));
    MNE_VERIFY(!fit(first + 1) && fit(first + 2));
    MNE_VERIFY(!fit(std::numeric_limits<std::int64_t>::max()));
    info.replayFirstSample.reset();
    samples.push_back(unit);
    MNE_VERIFY(!fit());
    samples.pop_back();
    samples.back() = std::numeric_limits<double>::infinity();
    MNE_VERIFY(!fit());
    samples.back() = std::numeric_limits<double>::quiet_NaN();
    MNE_VERIFY(!fit());
    samples.back() = 4 * unit;
    info.sfreq = 200.01;
    MNE_VERIFY(!fit());
    info.sfreq = 200;
    info.channels[1].unitExponent = -6;
    MNE_VERIFY(!fit());
    info.channels[1].unitExponent = 0;
    std::swap(features[0], features[1]);
    MNE_VERIFY(!fit());
    std::swap(features[0], features[1]);
    info.channels[1].name = features[1].name = "A";
    MNE_VERIFY(!fit());
    info.channels[1].name = features[1].name = "B";
    features[0].position[0] = std::numeric_limits<float>::quiet_NaN();
    MNE_VERIFY(!fit());
    features[0].position[0] = -0.04f;
    samples[3] = samples[7] = 2 * unit; // B varies, but its middle three values coincide: zero IQR.
    MNE_VERIFY(!fit());
}

void TestScanUBMStream::invalidatesBeforeReaderCatchesUp()
{
    SampleStreamOptions options;
    options.capacitySamples = 2048;
    options.lockMemory = false;
    auto writer = StreamWriter::create(input(), options);
    MNE_VERIFY(writer);
    auto stream = Stream::attach(writer->stream(), calibration(), 37, probe(), encoder());
    MNE_VERIFY(stream);
    auto& sink = **stream;
    auto changed = input();
    std::swap(changed.channels[0], changed.channels[1]);
    MNE_VERIFY(writer->updateInfo(changed, 1637).ok());
    const auto write = [&](std::size_t count) {
        auto view = writer->beginWrite(count);
        MNE_VERIFY(view);
        const std::vector<double> data(2 * count, unit);
        MNE_VERIFY(encode(StridedMatrixRef<const double>::columnMajor(data.data(), 2, count), *view));
        writer->commit(count);
    };
    write(1637);
    for (int i = 0; i < 8; ++i) {
        const auto read = sink.poll();
        MNE_VERIFY(read && *read == 200u);
    }
    sink.drain();
    // The scheduled change has not affected any committed sample yet.
    const auto before = sink.report();
    MNE_VERIFY(before.latest && !before.stale);
    MNE_COMPARE(before.latest->window.begin, 25800);
    MNE_COMPARE(before.latest->window.sample, 26200);
    MNE_COMPARE(before.latest->window.end, 27400);

    write(1); // Original sample 27437 is the first with reversed channel order.
    const auto status = scan_ubm_status_json(sink.report());
    MNE_VERIFY(status["state"].to_string() == "stale" && status["latest"].is_null());
    MNE_VERIFY(status["reason"].to_string() == "metadata_changed" && !status["recovery"].to_string().empty());
    // The unread old tail completes [25837, 27437). It must not revive the old calibration.
    const auto tail = sink.poll();
    MNE_VERIFY(tail && *tail == 37u);
    sink.drain();
    const auto late = sink.report();
    MNE_COMPARE(late.compute.count, 2u);
    MNE_VERIFY(late.stale && !late.latest);
    const auto rejected = sink.poll();
    MNE_VERIFY(!rejected && rejected.error().code() == StreamErrorCode::InvalidParameter);
    const auto after = sink.report();
    MNE_VERIFY(after.stale && !after.latest);
    MNE_COMPARE(after.discontinuities, 1u);
    MNE_VERIFY(scan_ubm_status_json(after)["reason"].to_string() == "metadata_changed");
}

void TestScanUBMStream::withdrawsOnUnreadOverrun()
{
    SampleStreamOptions options;
    options.capacitySamples = 2048;
    options.lockMemory = false;
    options.mirror = false;
    auto writer = StreamWriter::create(input(), options);
    MNE_VERIFY(writer);
    auto stream = Stream::attach(writer->stream(), calibration(), 800, probe(), encoder());
    MNE_VERIFY(stream);
    auto& sink = **stream;
    const auto write = [&](std::size_t count, double value) {
        auto view = writer->beginWrite(count);
        MNE_VERIFY(view);
        const std::vector<double> data(2 * count, value);
        MNE_VERIFY(encode(StridedMatrixRef<const double>::columnMajor(data.data(), 2, count), *view));
        writer->commit(count);
    };
    const auto read = [&] {
        const auto count = sink.poll();
        MNE_VERIFY(count && *count == 200u);
    };
    write(1600, 0);
    for (int i = 0; i < 8; ++i) {
        read();
    }
    sink.drain();
    write(2048, 5 * unit);
    const auto full = sink.report();
    MNE_VERIFY(full.latest && !full.stale);
    MNE_COMPARE(full.latest->predicted, 7);
    MNE_COMPARE(full.latest->window.end, 27400);

    // Sample 27400 has just been overwritten. Query status before poll() can observe the loss.
    write(1, 5 * unit);
    const auto status = scan_ubm_status_json(sink.report());
    MNE_VERIFY(status["state"].to_string() == "stale" && status["latest"].is_null());
    MNE_VERIFY(status["reason"].to_string() == "reader_overrun" && !status["recovery"].to_string().empty());
    MNE_COMPARE(status["reported_lost_samples"].to_integer(-1), 0);
    for (int i = 0; i < 7; ++i) {
        read();
    }
    sink.drain();
    const auto partial = sink.report();
    MNE_VERIFY(partial.stale && !partial.latest);
    MNE_COMPARE(partial.reportedLostSamples, 1u);
    MNE_COMPARE(partial.discontinuities, 1u);
    MNE_COMPARE(partial.compute.count, 1u);

    read();
    sink.drain();
    const auto resumed = sink.report();
    MNE_VERIFY(!resumed.stale && resumed.latest);
    MNE_COMPARE(resumed.latest->window.begin, 27401);
    MNE_COMPARE(resumed.latest->window.sample, 27801);
    MNE_COMPARE(resumed.latest->window.end, 29001);
    MNE_COMPARE(resumed.latest->scores[1], 8.0); // 4 * mean(2, 6) - 8.
    MNE_COMPARE(resumed.latest->predicted, 2);
}

void TestScanUBMStream::observesSyntheticSession()
{
    EngineSetup setup;
    setup.name = "UBM";
    setup.execution.block_size = 61;
    auto& source = setup.sources.emplace_back();
    source.id = "eeg";
    source.attributes["uri"] = "synthetic://?eeg=2&stim=0&sfreq=200&block=61&speed=8&noise=0&alpha=0&interval=0";
    auto channels = calibration();
    channels[0].name = "EEG 001";
    channels[1].name = "EEG 002";
    const auto frozen = probe(Stream::recipe(channels), "eeg", 137);
    ScanSession session({});
    const auto loaded = session.load_setup(setup);
    MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    MNE_VERIFY(!session.start_with_ubm("missing", channels, 813, frozen, encoder()));
    MNE_VERIFY(!session.start_with_ubm("eeg", channels, 813, probe("mne-cpp.ubm-event-mean/1:offline"), encoder()));
    MNE_VERIFY(session.state() == "ready" && !session.ubm_report());
    const JSONObject inactive{{"state", "inactive"}, {"latest", nullptr}};
    const auto status = [&] {
        const auto reply = session.registry().invoke("scan.status");
        return reply ? (*reply)["ubm"].to_object() : JSONObject{};
    };
    MNE_VERIFY(status() == inactive);

    const auto start = [&] {
        return session.start_with_ubm("eeg", channels, 813, frozen, encoder());
    };
    const auto started = start();
    MNE_VERIFY2(started, started ? "" : started.error().message.c_str());
    MNE_VERIFY(!start());
    const auto waiting = status();
    MNE_VERIFY(waiting["state"].to_string() == "waiting" && waiting["latest"].is_null());
    MNE_VERIFY((*started)["ubm"].to_object() == waiting);
    MNE_COMPARE(waiting["host"]["compute"]["count"].to_integer(-1), 0);
    const auto observed = [&] {
        session.poll();
        const auto report = session.ubm_report();
        return report && report->latest;
    };
    MNE_TRY_VERIFY_WITH_TIMEOUT(observed(), 10000);
    const auto report = session.ubm_report();
    MNE_VERIFY(report && !report->replay && report->latest);
    const auto& window = report->latest->window;
    MNE_VERIFY(window.begin >= 137 && (window.begin - 137) % 813 == 0);
    MNE_COMPARE(window.sample, window.begin + 400);
    MNE_COMPARE(window.end, window.sample + 1200);
    // Silence in volts maps to -0.5 and +1 after calibration: 4 * mean(-0.5, 1) - 8 = -7.
    MNE_COMPARE(report->latest->predicted, 7);
    MNE_COMPARE(report->latest->scores[1], -7.0);
    MNE_VERIFY(report->lookahead == 6s && report->compute.count > 0);
    MNE_COMPARE(report->compute.count, report->fromReady.count);
    MNE_VERIFY(report->compute.p99 <= report->fromReady.p99);
    const auto active = status();
    MNE_VERIFY(active["state"].to_string() == "available" && !active["replay"].to_bool(true));
    MNE_COMPARE(active["sfreq_hz"].to_integer(), 200);
    MNE_COMPARE(active["lookahead_samples"].to_integer(), 1200);
    MNE_COMPARE(active["lookahead_s"].to_integer(), 6);
    MNE_VERIFY((active["condition_ids"].to_array() == JSONArray{7, 2}));
    MNE_COMPARE(active["latest"]["predicted"].to_integer(), 7);
    MNE_VERIFY((active["latest"]["scores"].to_array() == JSONArray{0.0, -7.0}));
    MNE_VERIFY(active["host"]["from_ready"]["count"].to_integer() > 0);
    const auto observedStatus = session.registry().invoke("observe.status");
    MNE_VERIFY(observedStatus && (*observedStatus)["ubm"]["state"].to_string() == "available");
    MNE_VERIFY(session.stop());
    MNE_VERIFY(!session.ubm_report() && status() == inactive);

    MNE_VERIFY(start());
    const auto fresh = session.ubm_report();
    MNE_VERIFY(fresh && !fresh->latest && fresh->compute.count == 0);
    MNE_VERIFY(status() == waiting);
    MNE_TRY_VERIFY_WITH_TIMEOUT(observed(), 10000);
    MNE_VERIFY(session.stop());
    MNE_VERIFY(session.start());
    MNE_TRY_VERIFY(session.status()["run"].to_object()["blocks"].to_integer() > 0);
    MNE_VERIFY(!session.ubm_report() && status() == inactive);
    MNE_VERIFY(session.stop());

    setup.execution.max_blocks = 2;
    ScanSession finite({});
    MNE_VERIFY(finite.load_setup(setup));
    MNE_VERIFY(finite.start_with_ubm("eeg", channels, 813, frozen, encoder()));
    MNE_TRY_VERIFY(!finite.ubm_report()); // The executor ended, even before control-side housekeeping.
    MNE_VERIFY(finite.status()["ubm"].to_object() == inactive);
    finite.poll();
    MNE_VERIFY(finite.finished() && finite.run_error().empty() && !finite.ubm_report());
}

void TestScanUBMStream::rejectsIncompatibleCalibration()
{
    auto info = input();
    auto channels = calibration();
    auto small = encoder();
    small.capacity = 1;
    MNE_VERIFY(!Stream::prepare(info, channels, 800, probe(), std::move(small)));
    MNE_VERIFY(!Stream::prepare(info, channels, 800, probe("mne-cpp.ubm-event-mean/1:offline"), encoder()));
    MNE_VERIFY(!Stream::prepare(info, channels, 1600, probe(), encoder()));
    channels[0].median += unit;
    MNE_VERIFY(!Stream::prepare(info, channels, 800, probe(), encoder()));
    channels[0].iqr = 0;
    MNE_VERIFY(!Stream::prepare(info, channels, 800, probe(Stream::recipe(channels)), encoder()));
    std::swap(info.channels[0], info.channels[1]);
    MNE_VERIFY(!Stream::prepare(info, calibration(), 800, probe(), encoder()));
    info = input();
    info.channels[0].unitExponent = -6;
    MNE_VERIFY(!Stream::prepare(info, calibration(), 800, probe(), encoder()));
    info = input();
    info.sfreq = 600.614990234375;
    MNE_VERIFY(!Stream::prepare(info, calibration(), 800, probe(), encoder()));
}

void TestScanUBMStream::checksMegUnitsAndPositions()
{
    auto info = input();
    info.channels[0].kind = info.channels[1].kind = StreamChannelKind::Meg;
    info.channels[0].unit = StreamUnit::Tesla;
    info.channels[1].unit = StreamUnit::TeslaPerMeter;
    info.replayFirstSample = 25796;
    const std::vector<Stream::ChannelFeatures> features{{"A", {0, 0, 0.1f, 0, 0, 1, 1, 0}}, {"B", {0, 0, 0.1f, 1, 0, 0, 0, 1}}};
    // Linear quartiles interpolate at ranks 0.75 and 2.25. The magnetometer IQR is below double epsilon, not zero.
    constexpr double mag = 0x1p-54;
    constexpr double grad = 0x1p-34;
    const std::vector<double> training{mag, -grad, -3 * mag, 5 * grad, 3 * mag, grad, -mag, 3 * grad};
    const auto fitted = Stream::fitCalibration(info, features, training, 25800);
    MNE_VERIFY(fitted && fitted->size() == 2);
    const auto& channels = *fitted;
    MNE_VERIFY(channels[0].median == 0 && channels[0].iqr == 3 * mag);
    MNE_VERIFY(channels[1].median == 2 * grad && channels[1].iqr == 3 * grad);
    MNE_VERIFY(channels[0].position == features[0].position && channels[1].position == features[1].position);
    const auto frozen = probe(Stream::recipe(channels), "meg");
    const auto meg = [] {
        return Stream::Encoder{{"synthetic-meg", "meg", "synthetic", "none (synthetic)", {}, {}, {}, 1},
                               [](const InferenceTensor& x, const InferenceTensor& positions) {
                                   if (positions.shape(2) != 8 || positions.data()[6] != 1 || positions.data()[15] != 1) {
                                       return InferenceTensor{};
                                   }
                                   return InferenceTensor(std::vector<float>(32, x.data()[0] + x.data()[1600]), {1, 32, 1});
                               },
                               2};
    };
    auto stream = Stream::prepare(info, channels, 800, frozen, meg());
    MNE_VERIFY(stream);
    std::vector<double> data(3200, 3 * mag);
    data[1] = 11 * grad; // First held-out column scales to (1, 3).
    MNE_VERIFY((*stream)->push({4, 1600}, data));
    (*stream)->drain();
    const auto report = (*stream)->report();
    MNE_VERIFY(report.latest);
    MNE_COMPARE(report.latest->scores[1], 8.0);
    std::swap(info.channels[0].unit, info.channels[1].unit);
    MNE_VERIFY(!Stream::fitCalibration(info, features, training, 25800));
    MNE_VERIFY(!Stream::prepare(info, channels, 800, frozen, meg()));
}

void TestScanUBMStream::restartsAfterGaps()
{
    auto info = input();
    info.replayFirstSample.reset();
    auto stream = Stream::prepare(info, calibration(), 800, probe(), encoder());
    MNE_VERIFY(stream);
    auto& sink = **stream;
    std::vector<double> data(1600);
    MNE_VERIFY(!sink.push({25799, 800}, data));
    MNE_VERIFY(!sink.push({std::numeric_limits<std::uint64_t>::max(), 800}, data));
    MNE_VERIFY(!sink.push({25800, 800, 0, 1}, data));
    MNE_VERIFY(sink.push({25800, 800}, data));
    MNE_VERIFY(sink.push({26603, 800}, data));
    MNE_VERIFY(sink.push({27403, 800, 7}, data));
    sink.drain();
    MNE_COMPARE(sink.report().compute.count, 0u);
    MNE_VERIFY(sink.push({28203, 800}, data));
    sink.drain();
    const auto report = sink.report();
    MNE_VERIFY(!report.replay && report.latest);
    MNE_COMPARE(report.discontinuities, 5u);
    MNE_COMPARE(report.reportedLostSamples, 7u); // The earlier three-sample jump had no reader loss count.
    MNE_COMPARE(report.latest->window.begin, 27403);
    MNE_COMPARE(report.latest->blockEnd, 29003);
    MNE_COMPARE(report.queueWait.count, 1u);
    MNE_COMPARE(report.latest->predicted, 7);
    // A matching jump and loss report invalidate the decision once, without adding a latency observation.
    MNE_VERIFY(sink.push({29008, 800, 5}, data));
    sink.drain();
    const auto interrupted = sink.report();
    MNE_VERIFY(!interrupted.latest);
    MNE_COMPARE(interrupted.discontinuities, 6u);
    MNE_COMPARE(interrupted.reportedLostSamples, 12u);
    MNE_COMPARE(interrupted.queueWait.count, 1u);
    const auto stale = scan_ubm_status_json(interrupted);
    MNE_VERIFY(stale["state"].to_string() == "stale" && stale["latest"].is_null());
    MNE_COMPARE(stale["discontinuities"].to_integer(), 6);
    MNE_COMPARE(stale["reported_lost_samples"].to_integer(), 12);
    MNE_VERIFY(stale["reason"].to_string() == "discontinuity" && !stale["recovery"].to_string().empty());
    MNE_VERIFY(sink.push({29808, 800}, data));
    sink.drain();
    const auto resumed = sink.report();
    MNE_VERIFY(resumed.latest);
    MNE_COMPARE(resumed.latest->window.begin, 29008);
    MNE_COMPARE(resumed.latest->blockEnd, 30608);
    data.back() = std::numeric_limits<double>::quiet_NaN();
    MNE_VERIFY(!sink.push({30608, 800}, data));
    MNE_VERIFY(!sink.report().latest);
}

void TestScanUBMStream::dropsWithoutWaiting()
{
    std::binary_semaphore release(0);
    const auto producer = std::this_thread::get_id();
    auto backend = encoder();
    bool separateThread = false;
    backend.encode = [&](const InferenceTensor& x, const InferenceTensor& positions) {
        if (!separateThread && producer != std::this_thread::get_id()) {
            separateThread = true;
            release.acquire();
        }
        return tokens(x, positions);
    };
    auto stream = Stream::prepare(input(), calibration(), 800, probe(), std::move(backend));
    MNE_VERIFY(stream);
    auto& sink = **stream;
    const bool accepted = sink.push({0, 4000}, std::vector<double>(8000));
    release.release();
    sink.drain();
    MNE_VERIFY(accepted && separateThread);
    const auto report = sink.report();
    MNE_COMPARE(report.dropped, 2u);
    MNE_COMPARE(report.reportedLostSamples, 0u);
    MNE_COMPARE(report.discontinuities, 0u);
    MNE_COMPARE(report.queueWait.count, 2u);
    MNE_COMPARE(report.compute.count, 2u);
    MNE_VERIFY(!report.latest);
    const auto stale = scan_ubm_status_json(report);
    MNE_VERIFY(stale["state"].to_string() == "stale" && stale["latest"].is_null());
    MNE_COMPARE(stale["dropped"].to_integer(), 2);
    MNE_VERIFY(stale["reason"].to_string() == "queue_full" && !stale["recovery"].to_string().empty());
    MNE_COMPARE(stale["host"]["queue_wait"]["count"].to_integer(), 2);
    MNE_VERIFY(sink.push({4000, 813}, std::vector<double>(1626)));
    sink.drain();
    const auto resumed = sink.report();
    MNE_VERIFY(resumed.latest);
    MNE_COMPARE(resumed.latest->window.begin, 29000);
    MNE_COMPARE(resumed.latest->window.end, 30600);
    MNE_COMPARE(resumed.latest->blockEnd, 30613);
    MNE_COMPARE(resumed.latest->blockDelaySamples(), 13);
    MNE_COMPARE(resumed.queueWait.count, 3u);
}

void TestScanUBMStream::recoversAfterFailure()
{
    auto backend = encoder();
    backend.encode = [calls = 0](const InferenceTensor& x, const InferenceTensor& positions) mutable {
        if (++calls == 1) {
            throw std::runtime_error("synthetic failure");
        }
        if (calls == 2) {
            return InferenceTensor{};
        }
        if (calls == 4) {
            return InferenceTensor(std::vector<float>(64, 1.0f), {1, 32, 2}); // Probe expects one feature.
        }
        return tokens(x, positions);
    };
    auto stream = Stream::prepare(input(), calibration(), 800, probe(), std::move(backend));
    MNE_VERIFY(stream);
    auto& sink = **stream;
    MNE_VERIFY(sink.push({0, 1600}, std::vector<double>(3200)));
    sink.drain();
    const auto exception = scan_ubm_status_json(sink.report());
    MNE_VERIFY(exception["reason"].to_string() == "encoder_failed" && !exception["recovery"].to_string().empty());
    MNE_VERIFY(sink.push({1600, 800}, std::vector<double>(1600)));
    sink.drain();
    MNE_VERIFY(!sink.report().latest);
    MNE_COMPARE(sink.report().failed, 2u);
    MNE_COMPARE(sink.report().queueWait.count, 2u);
    const auto failed = scan_ubm_status_json(sink.report());
    MNE_VERIFY(failed["state"].to_string() == "failed" && failed["latest"].is_null());
    MNE_VERIFY(failed["reason"].to_string() == "invalid_tokens" && !failed["recovery"].to_string().empty());
    MNE_COMPARE(failed["failed"].to_integer(), 2);
    MNE_COMPARE(failed["host"]["compute"]["count"].to_integer(), 2);
    MNE_VERIFY(sink.push({2400, 800}, std::vector<double>(1600)));
    sink.drain();
    const auto recovered = scan_ubm_status_json(sink.report());
    MNE_VERIFY(recovered["state"].to_string() == "available" && recovered["latest"].is_object());
    MNE_VERIFY(!recovered.contains("reason") && !recovered.contains("recovery"));
    MNE_COMPARE(recovered["failed"].to_integer(), 2);
    MNE_VERIFY(sink.push({3200, 800}, std::vector<double>(1600)));
    sink.drain();
    const auto invalidated = scan_ubm_status_json(sink.report());
    MNE_VERIFY(invalidated["state"].to_string() == "failed" && invalidated["latest"].is_null());
    MNE_VERIFY(invalidated["reason"].to_string() == "probe_rejected" && !invalidated["recovery"].to_string().empty());
    sink.reset();
    MNE_VERIFY(scan_ubm_status_json(sink.report())["state"].to_string() == "stale");
}

MNE_TEST_MAIN(TestScanUBMStream, MNE_TEST(readsIrregularBlocks), MNE_TEST(excludesTrainingPrefix), MNE_TEST(countsOnlyHeldOutLoss), MNE_TEST(rejectsInvalidTraining), MNE_TEST(invalidatesBeforeReaderCatchesUp), MNE_TEST(withdrawsOnUnreadOverrun), MNE_TEST(observesSyntheticSession), MNE_TEST(rejectsIncompatibleCalibration), MNE_TEST(checksMegUnitsAndPositions), MNE_TEST(restartsAfterGaps), MNE_TEST(dropsWithoutWaiting), MNE_TEST(recoversAfterFailure))
