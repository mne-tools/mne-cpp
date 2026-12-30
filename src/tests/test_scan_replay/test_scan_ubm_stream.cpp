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
    auto stream = Stream::attach(writer->stream(), calibration(), 800, probe(), encoder());
    MNE_VERIFY(stream);
    // Training ends 37 samples into read 2. The window ends 37 samples into read 10.
    std::vector<double> data(2 * 2000, unit);
    data[2 * (237 + 400)] = 9 * unit;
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

    const auto start = [&] {
        return session.start_with_ubm("eeg", channels, 813, frozen, encoder());
    };
    const auto started = start();
    MNE_VERIFY2(started, started ? "" : started.error().message.c_str());
    MNE_VERIFY(!start());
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
    MNE_VERIFY(session.stop());
    MNE_VERIFY(!session.ubm_report());

    MNE_VERIFY(start());
    const auto fresh = session.ubm_report();
    MNE_VERIFY(fresh && !fresh->latest && fresh->compute.count == 0);
    MNE_TRY_VERIFY_WITH_TIMEOUT(observed(), 10000);
    MNE_VERIFY(session.stop());
    MNE_VERIFY(session.start());
    MNE_TRY_VERIFY(session.status()["run"].to_object()["blocks"].to_integer() > 0);
    MNE_VERIFY(!session.ubm_report());
    MNE_VERIFY(session.stop());

    setup.execution.max_blocks = 2;
    ScanSession finite({});
    MNE_VERIFY(finite.load_setup(setup));
    MNE_VERIFY(finite.start_with_ubm("eeg", channels, 813, frozen, encoder()));
    MNE_TRY_VERIFY(!finite.ubm_report()); // The executor ended, even before control-side housekeeping.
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
    auto channels = calibration();
    channels[0] = {"A", 0, 1e-12, {0, 0, 0.1f, 0, 0, 1, 1, 0}};
    channels[1] = {"B", 0, 1e-10, {0, 0, 0.1f, 1, 0, 0, 0, 1}};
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
    std::vector<double> data(3200, 1e-12);
    data[1] = 3e-10;
    MNE_VERIFY((*stream)->push({0, 1600}, data));
    (*stream)->drain();
    const auto report = (*stream)->report();
    MNE_VERIFY(report.latest);
    MNE_COMPARE(report.latest->scores[1], 8.0);
    std::swap(info.channels[0].unit, info.channels[1].unit);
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
        return tokens(x, positions);
    };
    auto stream = Stream::prepare(input(), calibration(), 800, probe(), std::move(backend));
    MNE_VERIFY(stream);
    auto& sink = **stream;
    MNE_VERIFY(sink.push({0, 2400}, std::vector<double>(4800)));
    sink.drain();
    MNE_VERIFY(!sink.report().latest);
    MNE_COMPARE(sink.report().failed, 2u);
    MNE_COMPARE(sink.report().queueWait.count, 2u);
    MNE_VERIFY(sink.push({2400, 800}, std::vector<double>(1600)));
    sink.drain();
    MNE_VERIFY(sink.report().latest);
}

MNE_TEST_MAIN(TestScanUBMStream, MNE_TEST(readsIrregularBlocks), MNE_TEST(excludesTrainingPrefix), MNE_TEST(observesSyntheticSession), MNE_TEST(rejectsIncompatibleCalibration), MNE_TEST(checksMegUnitsAndPositions), MNE_TEST(restartsAfterGaps), MNE_TEST(dropsWithoutWaiting), MNE_TEST(recoversAfterFailure))
