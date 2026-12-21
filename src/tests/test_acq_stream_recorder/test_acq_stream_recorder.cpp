//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_acq_stream_recorder.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests for StreamRecorder: a stream recorded into every raw-data writer of mne_io.
 *
 * Every recording is read back by MNE-CPP's reader and, through check_stream_recording.py, by MNE-Python
 * (mne.io.read_raw, mne-bids and the BIDS validator) with warnings as errors; the data must equal the physical
 * values a second Lossless reader of the same stream decodes, within the resolution of the format.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include <mne/acq/sample_convert.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_reader.h>
#include <mne/acq/fiff/stream_recorder.h>
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/log.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/raw.h>
#include <mne/io/bids/bids_path.h>
#include <mne/io/brainvision/brainvision_reader.h>
#include <mne/io/edf/edf_reader.h>
#include <mne/io/raw_reader.h>
#include <mne/io/snirf/snirf_reader.h>
#include <mne/io/snirf/snirf_writer.h>
#include <mne/io/xdf/xdf_reader.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{

constexpr double kSfreq = 1000.0;

/** Raw value of channel @p c at stream sample @p s for @p format. */
double sampleValue(SampleFormat format, std::uint64_t s, std::size_t c)
{
    switch (format) {
        case SampleFormat::Int16:
            return static_cast<double>(static_cast<std::int64_t>((s * 37 + c * 1009) % 4001) - 2000);
        case SampleFormat::Int24Packed:
            return static_cast<double>(static_cast<std::int64_t>((s * 7919 + c * 104729) % 16777216) - 8388608);
        case SampleFormat::Int32:
            return static_cast<double>(static_cast<std::int32_t>(static_cast<std::uint32_t>(s * 2654435761U + c * 40503U)));
        default:
            return 1e-6 * (50.0 * std::sin(0.01 * static_cast<double>(s) + static_cast<double>(c)) + static_cast<double>((s * 13 + c * 7) % 21) - 10.0);
    }
}

void storeSample(SampleFormat format, std::byte* at, double value)
{
    std::byte bytes[8] = {};
    switch (format) {
        case SampleFormat::Int16: {
            const auto v = static_cast<std::int16_t>(value);
            std::memcpy(bytes, &v, sizeof(v));
            break;
        }
        case SampleFormat::Int24Packed: {
            const auto v = static_cast<std::uint32_t>(static_cast<std::int32_t>(value));
            std::memcpy(bytes, &v, 3);
            break;
        }
        case SampleFormat::Int32: {
            const auto v = static_cast<std::int32_t>(value);
            std::memcpy(bytes, &v, sizeof(v));
            break;
        }
        case SampleFormat::Float32: {
            const auto v = static_cast<float>(value);
            std::memcpy(bytes, &v, sizeof(v));
            break;
        }
        default:
            std::memcpy(bytes, &value, sizeof(value));
            break;
    }
    for (std::size_t i = 0; i < bytes_per_sample(format); ++i) {
        std::atomic_ref<std::byte>(at[i]).store(bytes[i], std::memory_order_relaxed);
    }
}

/** EEG channels in volts (integers scaled by 0.1 uV, one channel in uV) and the oddball labels. */
StreamInfo makeInfo(SampleFormat format, std::size_t channels, double sfreq = kSfreq)
{
    StreamInfo info;
    info.name = "eeg";
    info.sourceId = "test:42";
    info.format = format;
    info.layout = SampleLayout::Interleaved;
    info.sfreq = sfreq;
    info.clockDomain = "test:42";
    info.eventLabels = {"", "standard", "target"};
    const bool integer = format == SampleFormat::Int16 || format == SampleFormat::Int24Packed || format == SampleFormat::Int32;
    for (std::size_t c = 0; c < channels; ++c) {
        StreamChannelInfo channel;
        channel.name = "EEG " + std::to_string(c + 1);
        channel.kind = StreamChannelKind::Eeg;
        channel.unit = StreamUnit::Volt;
        channel.scale = integer ? 1e-7 : 1.0;
        if (c == 1) {
            channel.scale = integer ? 0.5 : 1.0;
            channel.unitExponent = -6;
        }
        info.channels.push_back(channel);
    }
    return info;
}

[[nodiscard]] bool produce(StreamWriter& writer, SampleFormat format, std::uint64_t first, std::size_t count, const std::vector<StreamEvent>& events = {})
{
    auto view = writer.beginWrite(count);
    if (!view) {
        return false;
    }
    std::size_t done = 0;
    for (std::size_t p = 0; p < view->partCount(); ++p) {
        const SampleBlockWritePart& part = view->part(p);
        for (std::size_t s = 0; s < part.samples; ++s) {
            for (std::size_t c = 0; c < view->channelCount(); ++c) {
                const double raw = sampleValue(format, first + done + s, c);
                // The float channel in uV carries its value in uV.
                storeSample(format, part.at(c, s), c == 1 && format == SampleFormat::Float32 ? raw * 1e6 : raw);
            }
        }
        done += part.samples;
    }
    for (const StreamEvent& e : events) {
        if (e.sample >= first && e.sample < first + count && !writer.pushEvent(e).ok()) {
            return false;
        }
    }
    writer.commit(count);
    return true;
}

/** Physical values in SI units (samples x channels) of everything a Lossless reader delivers. */
std::vector<double> drainPhysical(StreamReader& reader, const StreamInfo& info)
{
    std::vector<double> values;
    for (;;) {
        auto lease = reader.lease(1, 1s);
        if (!lease) {
            break;
        }
        const SampleBlock& view = **lease;
        std::vector<double> block(view.channelCount() * view.sampleCount());
        const auto frames = StridedMatrixRef<double>::columnMajor(block.data(), view.channelCount(), view.sampleCount());
        if (!decode(view, frames).ok()) {
            break;
        }
        for (std::size_t s = 0; s < view.sampleCount(); ++s) {
            for (std::size_t c = 0; c < view.channelCount(); ++c) {
                block[s * view.channelCount() + c] *= std::pow(10.0, info.channels[c].unitExponent);
            }
        }
        values.insert(values.end(), block.begin(), block.end());
    }
    return values;
}

/** MNE_CPP_TEST_PYTHON (an environment with MNE-Python, mne-bids and h5py), else python3 or python. */
std::filesystem::path python()
{
    if (const char* chosen = std::getenv("MNE_CPP_TEST_PYTHON"); chosen != nullptr && *chosen != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
        return std::filesystem::path(chosen);
    }
    const std::filesystem::path exe = mne::test::find_executable("python3");
    return exe.empty() ? mne::test::find_executable("python") : exe;
}

/** Runs check_stream_recording.py on @p spec; returns "OK", "SKIP ..." or the failure. */
std::string checkWithMne(const TemporaryDirectory& dir, const JSONObject& spec)
{
    const std::filesystem::path exe = python();
    if (exe.empty()) {
        return "SKIP no python";
    }
    const std::filesystem::path specPath = dir.file_path("spec.json");
    if (!write_text_file(specPath, JSONDocument(spec).to_json()).has_value()) {
        return "FAIL cannot write spec";
    }
    ProcessOptions options;
    options.environment = {{"PYTHONPROFILEIMPORTTIME", "1"}};
    options.timeout = std::chrono::milliseconds(300000);
    const ProcessResult process = run_process(exe, std::vector<std::string>{STREAM_RECORDER_CHECK_SCRIPT, utf8_from_path(specPath)}, options);
    if (!process.started || process.timed_out) {
        return "FAIL check_stream_recording.py did not finish";
    }
    const std::string output(trimmed(process.std_out));
    // stderr without the import timings that stand in for notices (a traceback, a warning)
    std::string errors;
    for (const std::string& line : split(process.std_err, '\n')) {
        if (!line.starts_with("import time:")) {
            errors += line + '\n';
        }
    }
    const std::string text(trimmed(output + '\n' + errors));
    if (process.exit_code == 2) {
        return "SKIP " + text;
    }
    return process.exit_code == 0 && output.ends_with("OK") ? std::string("OK") : text;
}

/** A recording, what the stream carried, and what MNE-Python must read. */
struct Recorded
{
    std::vector<double> physical; // samples x channels, SI units
    std::vector<StreamEvent> events;
    StreamRecorderStats stats;
    std::vector<std::filesystem::path> files;
    Info info;
    std::size_t channels = 0;
};

Recorded record(const StreamInfo& info, const std::filesystem::path& path, std::size_t samples, const StreamRecorderOptions& options,
                std::uint64_t skipFirst = 0)
{
    Recorded r;
    r.channels = info.channelCount();
    auto writer = StreamWriter::create(info);
    if (!writer) {
        return r;
    }
    if (skipFirst > 0 && !produce(*writer, info.format, 0, static_cast<std::size_t>(skipFirst))) {
        return r;
    }
    auto reference = writer->stream().reader(StreamReader::ReadMode::Lossless);
    auto recorder = StreamRecorder::start(writer->stream(), path, options);
    if (!recorder) {
        Log::warning("{}", recorder.error().text());
        return r;
    }
    for (std::uint64_t s = skipFirst + 100; s < skipFirst + samples; s += 400) {
        r.events.push_back({s, (s / 400) % 2 == 0 ? 0U : 50U, (s / 400) % 2 == 0 ? 1 : 2});
    }
    std::uint64_t next = skipFirst;
    std::size_t step = 1;
    while (next < skipFirst + samples) {
        const std::size_t n = std::min<std::size_t>(step, skipFirst + samples - next);
        if (!produce(*writer, info.format, next, n, r.events)) {
            return r;
        }
        next += n;
        step = step * 3 % 401 + 1;
    }
    writer->finish();
    r.physical = drainPhysical(*reference, info);
    if (StreamError stopped = recorder->stop(); !stopped.ok()) {
        Log::warning("{}", stopped.text());
        return r;
    }
    r.stats = recorder->stats();
    r.files = recorder->files();
    r.info = recorder->info();
    return r;
}

/** The spec of check_stream_recording.py for a recording read by mne.io.read_raw. */
JSONObject spec(const TemporaryDirectory& dir, const Recorded& r, const std::filesystem::path& file, const std::vector<double>& tolerance,
                const std::vector<std::string>& descriptions)
{
    const std::filesystem::path expected = dir.file_path(utf8_from_path(file.filename()) + ".expected");
    static_cast<void>(write_file_bytes(expected, std::as_bytes(std::span(r.physical))));
    JSONObject spec;
    spec["file"] = utf8_from_path(file);
    spec["expected"] = utf8_from_path(expected);
    spec["n_times"] = static_cast<std::int64_t>(r.physical.size() / r.channels);
    JSONArray names;
    for (std::size_t c = 0; c < r.channels; ++c) {
        names.append(r.info.ch_names[c]);
    }
    spec["ch_names"] = names;
    spec["sfreq"] = kSfreq;
    JSONArray allowed;
    for (double t : tolerance) {
        const JSONValue limit(t);
        allowed.append(limit);
    }
    spec["tolerance"] = allowed;
    // Formats that start at their first sample date it.
    const std::int64_t start = static_cast<std::int64_t>(r.info.meas_date[0]) * 1000000 + r.info.meas_date[1] +
        std::llround(static_cast<double>(r.stats.firstSample) * 1e6 / kSfreq);
    spec["meas_date"] = JSONArray{start / 1000000, start % 1000000};
    JSONArray annotations;
    for (std::size_t i = 0; i < r.events.size(); ++i) {
        const StreamEvent& e = r.events[i];
        annotations.append(JSONArray{static_cast<double>(e.sample - r.stats.firstSample) / kSfreq, static_cast<double>(e.duration) / kSfreq, descriptions[i]});
    }
    spec["annotations"] = annotations;
    return spec;
}

/** The largest error of each channel the format allows, from the largest absolute value. */
std::vector<double> tolerances(const Recorded& r, double relative, double absolute)
{
    std::vector<double> t(r.channels, 0.0);
    for (std::size_t i = 0; i < r.physical.size(); ++i) {
        t[i % r.channels] = std::max(t[i % r.channels], std::abs(r.physical[i]));
    }
    for (double& v : t) {
        v = v * relative + absolute;
    }
    return t;
}

/** Fails the running test function unless MNE-Python's check passed or could not run (SKIP, logged). */
#define EXPECT_MNE_OK(check)                                                        \
    do {                                                                            \
        const std::string mneResult = (check);                                      \
        MNE_VERIFY2(mneResult == "OK" || mneResult.starts_with("SKIP"), mneResult); \
        if (mneResult != "OK") {                                                    \
            Log::warning("{}", mneResult);                                          \
        }                                                                           \
    } while (false)

} // namespace

//=============================================================================================================
/**
 * Tests StreamRecorder with the writers of mne_io.
 */
class TestStreamRecorder
{
public:
    void initTestCase();
    void recordsBrainVision_data();
    void recordsBrainVision();
    void recordsEdf_data();
    void recordsEdf();
    void recordsXdf();
    void recordsSnirf();
    void recordsLostSamples();
    void recordsBidsEeg();
    void refusesFormats();

private:
    TemporaryDirectory m_dir{"test_acq_stream_recorder"};
};

//=============================================================================================================

void TestStreamRecorder::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
}

//=============================================================================================================

void TestStreamRecorder::recordsBrainVision_data()
{
    mne::test::add_column<int>("format");
    mne::test::add_column<int>("stored");
    mne::test::add_column<std::uint64_t>("first");
    mne::test::new_row("float32 stream") << static_cast<int>(SampleFormat::Float32) << -1 << std::uint64_t(0);
    mne::test::new_row("int16 stream, late start") << static_cast<int>(SampleFormat::Int16) << -1 << std::uint64_t(777);
    mne::test::new_row("int16 stream as int16") << static_cast<int>(SampleFormat::Int16) << static_cast<int>(RawSampleType::Int16) << std::uint64_t(0);
}

void TestStreamRecorder::recordsBrainVision()
{
    MNE_FETCH(int, format);
    MNE_FETCH(int, stored);
    MNE_FETCH(std::uint64_t, first);
    const auto fmt = static_cast<SampleFormat>(format);
    const StreamInfo info = makeInfo(fmt, 4);
    StreamRecorderOptions options;
    options.bufferSamples = 500;
    if (stored >= 0) {
        options.sampleType = static_cast<RawSampleType>(stored);
        options.resolution = 1e-7;
    }
    std::string name = std::format("{}.vhdr", mne::test::current_data_tag());
    std::ranges::replace(name, ' ', '_');
    std::ranges::replace(name, ',', '_');
    const std::filesystem::path path = m_dir.file_path(name);
    const Recorded r = record(info, path, 3000, options, first);
    MNE_COMPARE(r.stats.samples, std::uint64_t(3000));
    MNE_COMPARE(r.stats.blocks, std::uint64_t(6));
    MNE_COMPARE(r.stats.firstSample, first);
    MNE_COMPARE(r.files.size(), std::size_t(1));
    MNE_COMPARE(r.info.nchan, 4); // no stim channel unless asked for

    // MNE-CPP reads the physical values within the resolution: float32 keeps 24 bits of each value in steps of
    // 0.1 uV; int16 rounds to a step.
    const bool int16 = stored == static_cast<int>(RawSampleType::Int16);
    const Raw back = read_raw_brainvision(path).value();
    Eigen::MatrixXd data, times;
    MNE_VERIFY(back.read_raw_segment(data, times));
    MNE_COMPARE(data.cols(), Eigen::Index(3000));
    const std::vector<double> tolerance = tolerances(r, 0x1p-23, int16 ? 0.5e-7 + 1e-12 : 1e-12);
    for (Eigen::Index s = 0; s < data.cols(); ++s) {
        for (Eigen::Index c = 0; c < 4; ++c) {
            const double want = r.physical[static_cast<std::size_t>(s) * 4 + static_cast<std::size_t>(c)];
            if (!(std::abs(data(c, s) - want) <= tolerance[static_cast<std::size_t>(c)] * 1.01)) {
                MNE_FAIL(std::format("sample {} channel {}: {} != {}", s, c, data(c, s), want));
            }
        }
    }
    BrainVisionReader reader;
    MNE_VERIFY(reader.open(path));
    MNE_COMPARE(reader.markers().size(), r.events.size() + 1);
    for (std::size_t i = 0; i < r.events.size(); ++i) {
        MNE_COMPARE(reader.markers()[i + 1].position, static_cast<long>(r.events[i].sample - first));
        MNE_COMPARE(reader.markers()[i + 1].description, std::string(r.events[i].code == 1 ? "standard" : "target"));
    }
    std::vector<std::string> descriptions;
    for (const StreamEvent& e : r.events) {
        descriptions.push_back(e.code == 1 ? "Comment/standard" : "Comment/target");
    }
    EXPECT_MNE_OK(checkWithMne(m_dir, spec(m_dir, r, path, tolerance, descriptions)));
}

//=============================================================================================================

void TestStreamRecorder::recordsEdf_data()
{
    mne::test::add_column<int>("format");
    mne::test::add_column<bool>("bdf");
    mne::test::new_row("float32 stream to EDF") << static_cast<int>(SampleFormat::Float32) << false;
    mne::test::new_row("int16 stream to BDF") << static_cast<int>(SampleFormat::Int16) << true;
}

void TestStreamRecorder::recordsEdf()
{
    MNE_FETCH(int, format);
    MNE_FETCH(bool, bdf);
    const auto fmt = static_cast<SampleFormat>(format);
    const StreamInfo info = makeInfo(fmt, 4);
    StreamRecorderOptions options;
    options.bufferSamples = 250;
    const std::filesystem::path path = m_dir.file_path(bdf ? "recorded.bdf" : "recorded.edf");
    const Recorded r = record(info, path, 3000, options);
    MNE_COMPARE(r.stats.samples, std::uint64_t(3000));
    MNE_COMPARE(r.stats.blocks, std::uint64_t(12));
    const Raw back = (bdf ? read_raw_bdf(path) : read_raw_edf(path)).value();
    MNE_COMPARE(back.last_samp + 1, 3000);
    Eigen::MatrixXd data, times;
    MNE_VERIFY(back.read_raw_segment(data, times));
    // The int16 stream over its full scale in 24 bits (steps of 65535 / 16777214 raw units), the float32 stream in
    // 0.1 uV steps over +-3.2767 mV (no range declared): half a step each.
    std::vector<double> tolerance(4);
    for (std::size_t c = 0; c < 4; ++c) {
        const double cal = info.channels[c].scale * std::pow(10.0, info.channels[c].unitExponent);
        tolerance[c] = (bdf ? 0.5 * 65535.0 * cal / 16777214.0 : 0.5e-7) * 1.0001 + 1e-15;
    }
    for (Eigen::Index s = 0; s < data.cols(); ++s) {
        for (Eigen::Index c = 0; c < 4; ++c) {
            const double want = r.physical[static_cast<std::size_t>(s) * 4 + static_cast<std::size_t>(c)];
            // and the single precision of MNE-CPP's reader
            if (!(std::abs(data(c, s) - want) <= tolerance[static_cast<std::size_t>(c)] + std::abs(want) * 0x1p-22)) {
                MNE_FAIL(std::format("sample {} channel {}: {} != {}", s, c, data(c, s), want));
            }
        }
    }
    MNE_COMPARE(back.annotations.size(), r.events.size());
    std::vector<std::string> descriptions;
    for (std::size_t i = 0; i < r.events.size(); ++i) {
        descriptions.push_back(r.events[i].code == 1 ? "standard" : "target");
        MNE_COMPARE(back.annotations[i].description, descriptions.back());
        MNE_VERIFY(std::abs(back.annotations[i].onset - static_cast<double>(r.events[i].sample) / kSfreq) < 1e-9);
    }
    JSONObject check = spec(m_dir, r, path, tolerance, descriptions);
    check["meas_date_tolerance_us"] = 999999; // MNE-Python reads the start time without its fraction of a second
    check["ch_types"] = JSONArray{"eeg", "eeg", "eeg", "eeg"};
    EXPECT_MNE_OK(checkWithMne(m_dir, check));
}

//=============================================================================================================

void TestStreamRecorder::recordsXdf()
{
    // XDF keeps the time stamps of the stream's clock: one per block, the others from the nominal rate.
    const StreamInfo info = makeInfo(SampleFormat::Int16, 4);
    StreamRecorderOptions options;
    options.bufferSamples = 500;
    const std::filesystem::path path = m_dir.file_path("recorded.xdf");
    const Recorded r = record(info, path, 3000, options, 250);
    MNE_COMPARE(r.stats.samples, std::uint64_t(3000));
    XDFReader reader;
    MNE_VERIFY(reader.open(path));
    MNE_COMPARE(reader.streams().size(), std::size_t(2)); // the EEG and its events as markers
    MNE_COMPARE(reader.sample_count(), 3000L);
    const std::vector<double> stamps = reader.time_stamps(0);
    for (std::size_t s = 1; s < stamps.size(); ++s) {
        MNE_VERIFY(std::abs(stamps[s] - stamps[s - 1] - 1e-3) < 1e-6);
    }
    const Eigen::MatrixXd data = reader.read_raw_segment_double(0, 3000);
    // float32 in microvolts
    const std::vector<double> tolerance = tolerances(r, 0x1p-24, 1e-15);
    for (Eigen::Index s = 0; s < data.cols(); ++s) {
        for (Eigen::Index c = 0; c < 4; ++c) {
            const double want = r.physical[static_cast<std::size_t>(s) * 4 + static_cast<std::size_t>(c)];
            if (!(std::abs(data(c, s) - want) <= tolerance[static_cast<std::size_t>(c)])) {
                MNE_FAIL(std::format("sample {} channel {}: {} != {}", s, c, data(c, s), want));
            }
        }
    }
    const Annotations annotations = reader.annotations();
    MNE_COMPARE(annotations.size(), r.events.size());
    for (std::size_t i = 0; i < annotations.size(); ++i) {
        MNE_COMPARE(annotations[i].description, std::string(r.events[i].code == 1 ? "standard" : "target"));
        MNE_VERIFY(std::abs(annotations[i].onset - static_cast<double>(r.events[i].sample - 250) / kSfreq) < 1e-6);
        MNE_VERIFY(std::abs(annotations[i].duration - static_cast<double>(r.events[i].duration) / kSfreq) < 1e-12);
    }
}

//=============================================================================================================

void TestStreamRecorder::recordsSnirf()
{
    // fNIRS into SNIRF through the FIFF spool: HbO and HbR in mol/l, exact.
    StreamInfo info = makeInfo(SampleFormat::Float32, 0, 10.0);
    for (std::size_t c = 0; c < 4; ++c) {
        StreamChannelInfo channel;
        channel.name = std::format("S{}_D1 {}", c / 2 + 1, c % 2 == 0 ? "hbo" : "hbr");
        channel.kind = StreamChannelKind::Fnirs;
        channel.unit = StreamUnit::Molar;
        channel.unitExponent = -6;
        info.channels.push_back(channel);
    }
    StreamRecorderOptions options;
    options.bufferSamples = 10;
    const std::filesystem::path path = m_dir.file_path("recorded.snirf");
    auto writer = StreamWriter::create(info);
    MNE_VERIFY(writer);
    auto reference = writer->stream().reader(StreamReader::ReadMode::Lossless);
    auto recorder = StreamRecorder::start(writer->stream(), path, options);
    MNE_VERIFY(recorder);
    MNE_VERIFY(std::filesystem::exists(SNIRFWriter::spool_path(path)));
    MNE_VERIFY(produce(*writer, info.format, 0, 95, {{30, 20, 1}}));
    writer->finish();
    const std::vector<double> physical = drainPhysical(*reference, info);
    MNE_VERIFY(recorder->stop().ok());
    MNE_VERIFY(!std::filesystem::exists(SNIRFWriter::spool_path(path)));
    MNE_VERIFY(recorder->capabilities().lossless && recorder->capabilities().crashSafe);
    auto read = read_raw_snirf(path);
    MNE_VERIFY2(read.has_value(), read ? std::string() : std::string(read.error().what()));
    const Raw back = std::move(*read);
    Eigen::MatrixXd data, times;
    MNE_VERIFY(back.read_raw_segment(data, times));
    MNE_COMPARE(data.cols(), Eigen::Index(95));
    for (Eigen::Index s = 0; s < data.cols(); ++s) {
        for (Eigen::Index c = 0; c < 4; ++c) {
            MNE_COMPARE(data(c, s), physical[static_cast<std::size_t>(s) * 4 + static_cast<std::size_t>(c)]);
        }
    }
    MNE_COMPARE(back.annotations.size(), std::size_t(1));
    MNE_COMPARE(back.annotations[0].description, std::string("standard"));
    MNE_VERIFY(std::abs(back.annotations[0].onset - 3.0) < 1e-12 && std::abs(back.annotations[0].duration - 2.0) < 1e-12);
}

//=============================================================================================================

void TestStreamRecorder::recordsLostSamples()
{
    // A tiny ring and a producer that never waits: the recorder loses samples, which it writes as zeros under
    // BAD_ACQ_SKIP markers; the file keeps the stream's sample axis.
    const StreamInfo info = makeInfo(SampleFormat::Float32, 8);
    SampleStreamOptions ring;
    ring.capacitySamples = 64;
    ring.mirror = false;
    auto writer = StreamWriter::create(info, ring);
    MNE_VERIFY(writer);
    const std::filesystem::path path = m_dir.file_path("lossy.vhdr");
    StreamRecorderOptions options;
    options.bufferSamples = 512;
    auto recorder = StreamRecorder::start(writer->stream(), path, options);
    MNE_VERIFY(recorder);
    const std::size_t samples = 400000;
    for (std::uint64_t s = 0; s < samples; s += 32) {
        MNE_VERIFY(produce(*writer, info.format, s, 32));
    }
    writer->finish();
    MNE_VERIFY(recorder->stop().ok());
    const StreamRecorderStats stats = recorder->stats();
    MNE_VERIFY2(stats.lost > 0, "the reader was expected to fall behind a 64-sample ring");
    MNE_COMPARE(stats.samples, std::uint64_t(samples));
    BrainVisionReader reader;
    MNE_VERIFY(reader.open(path));
    std::uint64_t skipped = 0;
    std::uint64_t end = 0;
    for (std::size_t i = 1; i < reader.markers().size(); ++i) {
        const BrainVisionMarker& m = reader.markers()[i];
        MNE_COMPARE(m.description, std::string("BAD_ACQ_SKIP"));
        // merged ranges: one marker per run of lost samples
        MNE_VERIFY(static_cast<std::uint64_t>(m.position) > end || i == 1);
        end = static_cast<std::uint64_t>(m.position + m.duration);
        skipped += static_cast<std::uint64_t>(m.duration);
    }
    MNE_COMPARE(skipped, stats.lost);
    const Raw back = read_raw_brainvision(path).value();
    MNE_COMPARE(back.last_samp + 1, static_cast<int>(samples));
}

//=============================================================================================================

void TestStreamRecorder::recordsBidsEeg()
{
    // BrainVision is BIDS's recommendation for EEG: the eeg datatype, with channels.tsv, events.tsv, eeg.json.
    const std::filesystem::path root = m_dir.file_path("bids");
    BIDSPath bids(root, "01", "1", "oddball");
    bids.set_extension(".vhdr");
    const StreamInfo info = makeInfo(SampleFormat::Float32, 4);
    auto writer = StreamWriter::create(info);
    MNE_VERIFY(writer);
    MNE_VERIFY(produce(*writer, info.format, 0, 250)); // Scan starts recording an already running source.
    auto reference = writer->stream().reader(StreamReader::ReadMode::Lossless);
    StreamRecorderOptions options;
    options.datasetName = "Stream recorder test";
    options.device = {"test", "", "Test amplifier", "test://42"};
    auto recorder = StreamRecorder::start(writer->stream(), bids, options);
    MNE_VERIFY(recorder);
    std::vector<StreamEvent> events = {{350, 0, 1}, {1350, 0, 2}, {2350, 0, 1}};
    MNE_VERIFY(produce(*writer, info.format, 250, 3000, events));
    writer->finish();
    Recorded r;
    r.channels = 4;
    r.events = events;
    r.physical = drainPhysical(*reference, info);
    MNE_VERIFY(recorder->stop().ok());
    MNE_VERIFY(recorder->annotate(0, 0, "late").code() == StreamErrorCode::InvalidState);
    r.stats = recorder->stats();
    r.files = recorder->files();
    r.info = recorder->info();
    const std::filesystem::path vhdr = root / "sub-01" / "ses-1" / "eeg" / "sub-01_ses-1_task-oddball_eeg.vhdr";
    MNE_COMPARE(r.files.front(), vhdr);
    for (const char* sidecar : {"dataset_description.json", "sub-01/ses-1/eeg/sub-01_ses-1_task-oddball_eeg.json",
                                "sub-01/ses-1/eeg/sub-01_ses-1_task-oddball_channels.tsv", "sub-01/ses-1/eeg/sub-01_ses-1_task-oddball_events.tsv",
                                "sub-01/ses-1/sub-01_ses-1_scans.tsv"}) {
        MNE_VERIFY2(std::filesystem::exists(root / sidecar), sidecar);
    }
    JSONObject check = spec(m_dir, r, vhdr, tolerances(r, 0x1p-23, 1e-12), {"Comment/standard", "Comment/target", "Comment/standard"});
    check["bids"] = JSONObject{{"root", utf8_from_path(root)}, {"subject", "01"}, {"session", "1"}, {"task", "oddball"}, {"datatype", "eeg"}, {"extension", ".vhdr"}};
    EXPECT_MNE_OK(checkWithMne(m_dir, check));
}

//=============================================================================================================

void TestStreamRecorder::refusesFormats()
{
    auto writer = StreamWriter::create(makeInfo(SampleFormat::Float32, 2));
    MNE_VERIFY(writer);
    MNE_COMPARE(StreamRecorder::start(writer->stream(), m_dir.file_path("x.xyz")).error().code(), StreamErrorCode::UnsupportedFormat);
    BIDSPath bids(m_dir.file_path("bids_bad"), "01", "", "x");
    bids.set_extension(".xyz");
    MNE_COMPARE(StreamRecorder::start(writer->stream(), bids).error().code(), StreamErrorCode::InvalidParameter);
    StreamRecorderOptions options;
    options.sampleType = RawSampleType::Int32;
    MNE_COMPARE(StreamRecorder::start(writer->stream(), m_dir.file_path("int32.vhdr"), options).error().code(), StreamErrorCode::UnsupportedFormat);
    StreamRecorder empty;
    MNE_VERIFY(!empty.isRecording());
    MNE_VERIFY(empty.stop().ok());
    MNE_COMPARE(empty.addEvent({0, 0, 1}).code(), StreamErrorCode::InvalidState);
}

//=============================================================================================================

MNE_TEST_MAIN(TestStreamRecorder, MNE_TEST_DATA(recordsBrainVision), MNE_TEST_DATA(recordsEdf), MNE_TEST(recordsXdf), MNE_TEST(recordsSnirf), MNE_TEST(recordsLostSamples), MNE_TEST(recordsBidsEeg), MNE_TEST(refusesFormats))
