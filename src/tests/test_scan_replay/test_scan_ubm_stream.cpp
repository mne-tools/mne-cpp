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
#include "scan_ubm_stream.h"
#include <mne/acq/sample_stream.h>
#include <mne/base/json.h>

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

std::string probe(const std::string& recipe = Stream::recipe(calibration()), const std::string& modality = "eeg")
{
    const JSONObject features{{"model_id", "synthetic-" + modality}, {"mne_cpp.device", modality}, {"mne_cpp.weights", "synthetic"}, {"mne_cpp.weights_licence", "none (synthetic)"}, {"mne_cpp.weights_sha256", ""}, {"mne_cpp.attribution", ""}, {"feature_id", recipe}, {"dimensions", 1}};
    return JSONDocument(JSONObject{{"schema", "mne-cpp.ubm-linear-probe/1"}, {"features", features}, {"condition_ids", JSONArray{7, 2}}, {"training_end", 25800}, {"shrinkage", 0.1}, {"origin", JSONArray{0}}, {"weights", JSONArray{4}}, {"bias", JSONArray{0, -8}}}).to_json();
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
            continue;
        }
        MNE_VERIFY(report.latest);
        const auto& result = *report.latest;
        const auto offset = static_cast<std::int64_t>(delivered) - 1600;
        MNE_COMPARE(result.window.begin, 25800 + offset);
        MNE_COMPARE(result.window.sample, 26200 + offset);
        MNE_COMPARE(result.window.end, 27400 + offset);
        MNE_COMPARE(result.window.modelBegin, offset);
        MNE_COMPARE(result.predicted, 2);
        MNE_COMPARE(result.scores[0], 0.0);
        MNE_COMPARE(result.scores[1], (900.0 + 2.0 * static_cast<double>(offset)) / 128 - 4);
        MNE_COMPARE(windows.back().front(), offset == 0 ? -20.0f : 813.0f / 128);
        MNE_COMPARE(windows.back()[1599], static_cast<float>(delivered - 1) / 128);
        MNE_COMPARE(windows.back().back(), 2.0f);
    }
    const auto report = (*stream)->report();
    MNE_COMPARE(report.compute.count, 2u);
    MNE_COMPARE(report.fromReady.count, 2u);
    MNE_VERIFY(report.compute.p50 <= report.compute.p99 && report.compute.p99 <= report.fromReady.p99);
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
    MNE_VERIFY(sink.push({27403, 800, 1}, data));
    sink.drain();
    MNE_COMPARE(sink.report().compute.count, 0u);
    MNE_VERIFY(sink.push({28203, 800}, data));
    sink.drain();
    const auto report = sink.report();
    MNE_VERIFY(!report.replay && report.latest);
    MNE_COMPARE(report.discontinuities, 5u);
    MNE_COMPARE(report.latest->window.begin, 27403);
    MNE_COMPARE(report.latest->predicted, 7);
    data.back() = std::numeric_limits<double>::quiet_NaN();
    MNE_VERIFY(!sink.push({29003, 800}, data));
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
    MNE_COMPARE(report.compute.count, 2u);
    MNE_VERIFY(!report.latest);
    MNE_VERIFY(sink.push({4000, 800}, std::vector<double>(1600)));
    sink.drain();
    const auto resumed = sink.report();
    MNE_VERIFY(resumed.latest);
    MNE_COMPARE(resumed.latest->window.begin, 29000);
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
    MNE_VERIFY(sink.push({2400, 800}, std::vector<double>(1600)));
    sink.drain();
    MNE_VERIFY(sink.report().latest);
}

MNE_TEST_MAIN(TestScanUBMStream, MNE_TEST(readsIrregularBlocks), MNE_TEST(rejectsIncompatibleCalibration), MNE_TEST(checksMegUnitsAndPositions), MNE_TEST(restartsAfterGaps), MNE_TEST(dropsWithoutWaiting), MNE_TEST(recoversAfterFailure))
