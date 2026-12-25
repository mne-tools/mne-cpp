//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_acq_fiff_replay.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests for the fiff:// source: native formats bit-exact to Raw, skips, events, looping,
 *           start offset, pacing, parameter errors and a recording of a replay.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/acq/acquisition_device.h>
#include <mne/acq/device_registry.h>
#include <mne/acq/stream_reader.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/fiff/stream_info_conversion.h>
#include <mne/acq/fiff/fiff_replay_backend.h>
#include <mne/acq/fiff/fiff_recorder.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/byte_stream.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <format>
#include <filesystem>
#include <cstdint>
#include <cstddef>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{

constexpr int kBuffer = 50;  // samples per data buffer of the fixtures
constexpr int kChannels = 3; // two EEG channels and STI 014
constexpr int kLength = 250; // four data buffers and one skipped buffer

/** Trigger value of the fixtures: held from sample 0 (no event), two adjacent codes, one in the last buffer. */
int trigger(int sample)
{
    if (sample < 5) {
        return 3;
    }
    if (sample >= 10 && sample < 15) {
        return 1;
    }
    if (sample >= 15 && sample < 20) {
        return 2;
    }
    if (sample >= 160 && sample < 170) {
        return 4;
    }
    return sample >= 245 ? 5 : 0;
}

constexpr std::array<StreamEvent, 4> kEvents = {{{10, 5, 1}, {15, 5, 2}, {160, 10, 4}, {245, 5, 5}}};

/** Stored value of channel @p c at file sample @p s (exact in every FIFF type). */
double storedValue(fiff_int_t type, int s, int c)
{
    if (c == kChannels - 1) {
        return trigger(s);
    }
    const double v = static_cast<double>((s * 37 + c * 101) % 2000 - 1000);
    return type == FIFFT_FLOAT || type == FIFFT_DOUBLE ? v * 0.25 : v;
}

/** Writes a raw file of @p type: buffers 0, 1, a one-buffer skip, buffers 3, 4 (zeros at 100-149). */
bool writeFixture(const std::string& path, fiff_int_t type, fiff_int_t lastType = -1, fiff_int_t leadingSkips = 0)
{
    StreamInfo stream;
    stream.sfreq = 1000.0;
    for (const char* name : {"EEG 001", "EEG 002"}) {
        StreamChannelInfo channel;
        channel.name = name;
        channel.kind = StreamChannelKind::Eeg;
        channel.unit = StreamUnit::Volt;
        stream.channels.push_back(channel);
    }
    StreamChannelInfo stim;
    stim.name = "STI 014";
    stim.kind = StreamChannelKind::Stim;
    stim.unit = StreamUnit::None;
    stream.channels.push_back(stim);
    auto info = to_info(stream);
    if (!info) {
        return false;
    }
    info->chs[0].cal = 0.3F; // range * cal is not exact in float: scale must be computed in double
    info->chs[0].range = 2.7F;
    info->chs[1].cal = 1e-6F;
    info->meas_date[0] = 1038900000;
    info->meas_date[1] = 654321;
    Eigen::RowVectorXd cals;
    auto out = FIFFStream::start_writing_raw(path, *info, cals, defaultMatrixXi, false, type);
    if (!out) {
        return false;
    }
    const fiff_int_t first = 25800;
    out->write_int(FIFF_FIRST_SAMPLE, &first);
    if (leadingSkips > 0) {
        out->write_int(FIFF_DATA_SKIP, &leadingSkips);
    }
    for (int b = 0; b < kLength / kBuffer; ++b) {
        if (b == 4 && lastType != -1) {
            type = lastType;
        }
        const std::size_t size = type == FIFFT_DAU_PACK16 || type == FIFFT_SHORT ? 2U : (type == FIFFT_DOUBLE ? 8U : 4U);
        if (b == 2) {
            const fiff_int_t one = 1;
            out->write_int(FIFF_DATA_SKIP, &one);
            continue;
        }
        FIFFTag tag;
        tag.kind = FIFF_DATA_BUFFER;
        tag.type = type;
        tag.next = FIFFV_NEXT_SEQ;
        tag.resize(std::size_t{kBuffer} * std::size_t{kChannels} * size);
        std::byte* at = tag.data();
        for (int s = b * kBuffer; s < (b + 1) * kBuffer; ++s) {
            for (int c = 0; c < kChannels; ++c, at += size) {
                const double v = storedValue(type, s, c);
                if (size == 2) {
                    const auto x = static_cast<std::int16_t>(v);
                    std::memcpy(at, &x, 2);
                } else if (type == FIFFT_INT) {
                    const auto x = static_cast<std::int32_t>(v);
                    std::memcpy(at, &x, 4);
                } else if (type == FIFFT_FLOAT) {
                    const auto x = static_cast<float>(v);
                    std::memcpy(at, &x, 4);
                } else {
                    std::memcpy(at, &v, 8);
                }
            }
        }
        out->write_tag(tag);
    }
    out->finish_writing_raw();
    return true;
}

/** Everything a gating reader delivered: physical values (scale * stored) per frame, and events. */
struct Replayed
{
    SampleFormat format = SampleFormat::Float32;
    std::vector<double> values; // frame-major
    std::vector<StreamEvent> events;
    std::uint64_t lost = 0;
    DeviceDescription description;
};

double readStored(SampleFormat format, const std::byte* at)
{
    switch (format) {
        case SampleFormat::Int16: {
            std::int16_t v = 0;
            std::memcpy(&v, at, sizeof(v));
            return v;
        }
        case SampleFormat::Int32: {
            std::int32_t v = 0;
            std::memcpy(&v, at, sizeof(v));
            return v;
        }
        case SampleFormat::Float32: {
            float v = 0.0F;
            std::memcpy(&v, at, sizeof(v));
            return v;
        }
        default: {
            double v = 0.0;
            std::memcpy(&v, at, sizeof(v));
            return v;
        }
    }
}

/** Replays @p uri through a gating Lossless reader until end of stream or @p limit frames. */
Replayed replay(const std::string& uri, std::uint64_t limit = 0)
{
    Replayed out;
    auto device = AcquisitionDevice::open(uri);
    if (!device) {
        Log::warning("open({}): {}", uri, device.error().text());
        return out;
    }
    out.description = device->description();
    StreamReaderOptions options;
    options.gating = true;
    auto reader = device->stream().reader(StreamReader::ReadMode::Lossless, options);
    if (!reader || !device->start().ok()) {
        return out;
    }
    const auto info = reader->stream().info();
    out.format = info->format;
    while (limit == 0 || out.values.size() < limit * info->channels.size()) {
        auto view = reader->acquire(1, 5s);
        if (!view) {
            break;
        }
        for (std::size_t p = 0; p < view->partCount(); ++p) {
            const SampleBlockReadPart& part = view->part(p);
            for (std::size_t i = 0; i < part.samples; ++i) {
                for (std::size_t c = 0; c < info->channels.size(); ++c) {
                    out.values.push_back(info->channels[c].scale * readStored(info->format, part.at(c, i)));
                }
            }
        }
        for (std::size_t e = 0; e < view->events().size(); ++e) {
            out.events.push_back(view->events()[e]);
        }
        static_cast<void>(reader->release(*view));
    }
    out.lost = reader->stats().lost;
    device->close();
    return out;
}

/** @return read_raw_segment of the whole file, frame-major. */
std::vector<double> reference(const std::string& path)
{
    Raw raw = read_raw_fif(path).value();
    Eigen::MatrixXd data, times;
    if (!raw.read_raw_segment(data, times)) {
        return {};
    }
    return {data.data(), data.data() + data.size()};
}

bool bitEqual(const std::vector<double>& a, const std::vector<double>& b)
{
    if (a.size() != b.size()) {
        Log::warning("sizes differ: {} vs {}", a.size(), b.size());
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::bit_cast<std::uint64_t>(a[i]) != std::bit_cast<std::uint64_t>(b[i])) {
            Log::warning("first difference at {}: {:.17g} vs {:.17g}", i, a[i], b[i]);
            return false;
        }
    }
    return true;
}

std::string uriOf(const std::string& path, const char* query = "realtime=0")
{
    return "fiff://" + path + "?" + query;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestAcqFiffReplay
 */
class TestAcqFiffReplay
{
public:
    void initTestCase();
    void replaysNativeFormats_data();
    void replaysNativeFormats();
    void leadingSkipsShiftOrigin();
    void loopsFromStartOffset();
    void pacesInRealTime();
    void rejectsBadUris();
    void recordsReplayBitExact();
    void replaysSampleData();

private:
    mne::TemporaryDirectory m_dir;
    std::string m_float;
};

//=============================================================================================================

void TestAcqFiffReplay::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
    MNE_VERIFY(register_fiff_scheme().ok());
    MNE_VERIFY(register_fiff_scheme().ok()); // repeated calls are harmless
    m_float = mne::utf8_from_path(m_dir.file_path("float_raw.fif"));
    MNE_VERIFY(writeFixture(m_float, FIFFT_FLOAT));
}

//=============================================================================================================

void TestAcqFiffReplay::replaysNativeFormats_data()
{
    mne::test::add_column<int>("type");
    mne::test::add_column<int>("format");
    mne::test::new_row("dau_pack16") << int(FIFFT_DAU_PACK16) << int(SampleFormat::Int16);
    mne::test::new_row("short") << int(FIFFT_SHORT) << int(SampleFormat::Int16);
    mne::test::new_row("int") << int(FIFFT_INT) << int(SampleFormat::Int32);
    mne::test::new_row("float") << int(FIFFT_FLOAT) << int(SampleFormat::Float32);
    mne::test::new_row("double") << int(FIFFT_DOUBLE) << int(SampleFormat::Float64);
}

void TestAcqFiffReplay::replaysNativeFormats()
{
    MNE_FETCH(int, type);
    MNE_FETCH(int, format);
    const std::string path = mne::utf8_from_path(m_dir.file_path(std::format("{}_raw.fif", mne::test::current_data_tag())));
    MNE_VERIFY(writeFixture(path, type));
    const std::vector<double> expected = reference(path);
    MNE_COMPARE(expected.size(), std::size_t(kLength * kChannels));

    const Replayed r = replay(uriOf(path));
    MNE_COMPARE(int(r.format), format);
    MNE_COMPARE(r.lost, std::uint64_t(0));
    MNE_VERIFY(bitEqual(r.values, expected)); // scale * stored == read_raw_segment, skip included
    MNE_COMPARE(r.values[120 * kChannels], 0.0);
    MNE_COMPARE(r.events.size(), kEvents.size());
    for (std::size_t i = 0; i < kEvents.size(); ++i) {
        MNE_COMPARE(r.events[i].sample, kEvents[i].sample);
        MNE_COMPARE(r.events[i].duration, kEvents[i].duration);
        MNE_COMPARE(r.events[i].code, kEvents[i].code);
    }
    MNE_COMPARE(r.description.backend, std::string("fiff"));
    MNE_COMPARE(r.description.device, path);
}

//=============================================================================================================

void TestAcqFiffReplay::leadingSkipsShiftOrigin()
{
    const std::string path = mne::utf8_from_path(m_dir.file_path("leading_raw.fif"));
    MNE_VERIFY(writeFixture(path, FIFFT_FLOAT, -1, 2));
    const auto raw = read_raw_fif(path);
    MNE_VERIFY(raw);
    // Two leading buffers advance the original sample number; only the interior skip inserts zeros.
    constexpr int first = 25800 + 2 * kBuffer;
    MNE_COMPARE(raw->first_samp, first);
    MNE_COMPARE(raw->last_samp, first + kLength - 1);
    auto seek = AcquisitionDevice::open(uriOf(path, "start=0.015"));
    MNE_VERIFY(seek);
    MNE_COMPARE(seek->stream().info()->replayFirstSample.value_or(-1), first + 15);
    const auto replayed = replay(uriOf(path));
    MNE_VERIFY(bitEqual(replayed.values, reference(m_float)));
    MNE_COMPARE(replayed.events.size(), kEvents.size());
    for (std::size_t i = 0; i < kEvents.size(); ++i) {
        MNE_COMPARE(replayed.events[i].sample, kEvents[i].sample);
    }
}

//=============================================================================================================

void TestAcqFiffReplay::loopsFromStartOffset()
{
    // Stream sample 0 is file sample 150; at the end the replay continues at file sample 0.
    const std::vector<double> file = reference(m_float);
    const std::uint64_t frames = 700;
    const Replayed r = replay(uriOf(m_float, "realtime=0&loop=1&start=0.15&block=7"), frames);
    MNE_VERIFY(r.values.size() >= frames * kChannels);
    std::vector<double> expectedValues;
    for (std::uint64_t s = 0; s < frames; ++s) {
        const std::uint64_t f = (150 + s) % kLength;
        expectedValues.insert(expectedValues.end(), file.begin() + static_cast<std::ptrdiff_t>(f * kChannels),
                              file.begin() + static_cast<std::ptrdiff_t>((f + 1) * kChannels));
    }
    MNE_VERIFY(bitEqual(std::vector<double>(r.values.begin(), r.values.begin() + static_cast<std::ptrdiff_t>(frames * kChannels)),
                        expectedValues));
    std::vector<std::uint64_t> onsets;
    for (const StreamEvent& event : r.events) {
        if (event.sample < frames) {
            onsets.push_back(event.sample);
        }
    }
    // 160 and 245 of the first pass, then every event of each further pass (pass length 250).
    const std::vector<std::uint64_t> expected = {10, 95, 110, 115, 260, 345, 360, 365, 510, 595, 610, 615};
    MNE_COMPARE(onsets, expected);

    const Replayed silent = replay(uriOf(m_float, "realtime=0&events=0"));
    MNE_VERIFY(silent.events.empty());
    MNE_COMPARE(silent.values.size(), std::size_t(kLength * kChannels));
}

//=============================================================================================================

void TestAcqFiffReplay::pacesInRealTime()
{
    // 250 samples at 1000 Hz and speed 5 last 50 ms.
    const auto begin = std::chrono::steady_clock::now();
    const Replayed r = replay(uriOf(m_float, "realtime=1&speed=5"));
    const auto elapsed = std::chrono::steady_clock::now() - begin;
    MNE_COMPARE(r.values.size(), std::size_t(kLength * kChannels));
    MNE_VERIFY(elapsed >= 45ms);

    // stop() wakes a paced producer at once.
    auto device = AcquisitionDevice::open(uriOf(m_float, "realtime=1&speed=0.01&loop=1"));
    MNE_VERIFY(device);
    MNE_VERIFY(device->start().ok());
    const auto stopping = std::chrono::steady_clock::now();
    device->close();
    MNE_VERIFY(std::chrono::steady_clock::now() - stopping < 2s);
}

//=============================================================================================================

void TestAcqFiffReplay::rejectsBadUris()
{
    const auto code = [](const std::string& uri) {
        auto device = AcquisitionDevice::open(uri);
        return device ? StreamErrorCode::None : device.error().code();
    };
    MNE_COMPARE(code("fiff://"), StreamErrorCode::InvalidParameter);
    MNE_COMPARE(code(uriOf(mne::utf8_from_path(m_dir.file_path("missing_raw.fif")))), StreamErrorCode::DeviceNotFound);
    const std::string missing = mne::utf8_from_path(m_dir.file_path("missing_raw.fif"));
    const StreamError notFound = AcquisitionDevice::open(uriOf(missing)).error();
    const std::string expected = "fiff://" + missing + ": no such file";
    MNE_VERIFY(notFound.context() == expected);
    MNE_VERIFY(notFound.text().starts_with(stream_error_info(StreamErrorCode::DeviceNotFound).message));
    MNE_COMPARE(code(uriOf(m_float, "start=0.25")), StreamErrorCode::InvalidParameter);
    MNE_COMPARE(code(uriOf(m_float, "stim=STI%20999")), StreamErrorCode::InvalidParameter);
    MNE_COMPARE(code(uriOf(m_float, "speed=0")), StreamErrorCode::InvalidParameter);
    MNE_COMPARE(code(uriOf(m_float, "colour=red")), StreamErrorCode::InvalidParameter);
    MNE_COMPARE(code(uriOf(m_float, "stim=EEG%20001&realtime=0")), StreamErrorCode::None);
    MNE_COMPARE(code(uriOf(m_float, "stim=sti014&realtime=0")), StreamErrorCode::None); // names match as in MNE-C

    const std::string text = mne::utf8_from_path(m_dir.file_path("not_raw.fif"));
    MNE_VERIFY(mne::write_text_file(mne::path_from_utf8(text), "not a FIFF file").has_value());
    MNE_COMPARE(code(uriOf(text)), StreamErrorCode::UnsupportedFormat);
    const std::string mixed = mne::utf8_from_path(m_dir.file_path("mixed_raw.fif"));
    MNE_VERIFY(writeFixture(mixed, FIFFT_FLOAT, FIFFT_INT));
    MNE_COMPARE(code(uriOf(mixed)), StreamErrorCode::UnsupportedFormat);

    bool listed = false;
    for (const DeviceSchemeInfo& scheme : DeviceRegistry::instance().schemes()) {
        listed = listed || scheme.scheme == "fiff";
    }
    MNE_VERIFY(listed);
}

//=============================================================================================================

void TestAcqFiffReplay::recordsReplayBitExact()
{
    // record(replay(file)) keeps native samples and the file's cal and range, so both read back identically.
    const std::string path = mne::utf8_from_path(m_dir.file_path("dau_raw.fif"));
    MNE_VERIFY(writeFixture(path, FIFFT_DAU_PACK16));
    auto device = AcquisitionDevice::open(uriOf(path));
    MNE_VERIFY(device);
    FIFFRecorderOptions options;
    options.device = device->description();
    const std::string copy = mne::utf8_from_path(m_dir.file_path("copy_raw.fif"));
    auto recorder = FIFFRecorder::start(device->stream(), copy, options);
    MNE_VERIFY(recorder);
    MNE_VERIFY(device->start().ok());
    MNE_TRY_VERIFY_WITH_TIMEOUT(!recorder->isRecording(), 10000);
    device->close();
    MNE_VERIFY(recorder->stop().ok());
    MNE_COMPARE(recorder->stats().lost, std::uint64_t(0));
    MNE_VERIFY(bitEqual(reference(copy), reference(path)));
    const auto replayed = read_raw_fif(copy);
    MNE_VERIFY(replayed);
    MNE_COMPARE(replayed->first_samp, 25800);
    MNE_COMPARE(replayed->last_samp, 25800 + kLength - 1);
    MNE_COMPARE(replayed->info.meas_date[0], 1038900000);
    MNE_COMPARE(replayed->info.meas_date[1], 654321);
    auto seek = AcquisitionDevice::open(uriOf(path, "start=0.015"));
    MNE_VERIFY(seek);
    MNE_COMPARE(seek->stream().info()->replayFirstSample.value_or(-1), 25815);
}

//=============================================================================================================

void TestAcqFiffReplay::replaysSampleData()
{
    const std::string path = mne::utf8_from_path(mne::executable_dir()) +
        "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(path))) {
        MNE_SKIP("MNE-CPP test data not found");
    }
    const Replayed r = replay(uriOf(path, "realtime=0&block=1000"));
    MNE_VERIFY(bitEqual(r.values, reference(path)));
    MNE_VERIFY(!r.events.empty());
}

MNE_TEST_MAIN(TestAcqFiffReplay, MNE_TEST_DATA(replaysNativeFormats), MNE_TEST(leadingSkipsShiftOrigin), MNE_TEST(loopsFromStartOffset), MNE_TEST(pacesInRealTime), MNE_TEST(rejectsBadUris), MNE_TEST(recordsReplayBitExact), MNE_TEST(replaysSampleData))
