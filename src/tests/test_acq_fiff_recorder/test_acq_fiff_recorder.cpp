//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_acq_fiff_recorder.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests for the FIFF bridge of mne_acq: Info conversion and FIFFRecorder.
 *
 * Every recording is read back by MNE-CPP and, through check_recording.py, by mne.io.read_raw_fif with
 * warnings as errors; the data must equal what a second Lossless reader of the same stream returned, times
 * the stored calibration. The crash test runs this executable as a recording child and kills it.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/acq/sample_convert.h>
#include <mne/acq/stream_reader.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/fiff/stream_info_conversion.h>
#include <mne/acq/fiff/fiff_recorder.h>
#include <mne/core/annotations.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_annotations_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#if !defined(_WIN32)
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>
#endif
#include <mne/base/temporary_directory.h>
#include <mne/base/byte_stream.h>
#include <mne/base/process.h>
#include <mne/base/json.h>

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
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <format>
#include <utility>
#include <cstdint>
#include <cstddef>
#include <charconv>
#include <span>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{

constexpr double kSfreq = 1000.0;

/** @return Whether @p error has @p code and @p context and its text() starts with the catalogue message. */
bool isError(const StreamError& error, StreamErrorCode code, std::string_view context)
{
    const std::string text = error.text();
    return error.code() == code && error.context() == context && text.starts_with(stream_error_info(code).message) &&
        text.find(context) != std::string::npos;
}

/** Raw value of channel @p c at stream sample @p s for @p format; exact in double. */
double sampleValue(SampleFormat format, std::uint64_t s, std::size_t c)
{
    switch (format) {
        case SampleFormat::Int16:
            return static_cast<double>(static_cast<std::int64_t>((s * 37 + c * 1009) % 65536) - 32768);
        case SampleFormat::Int24Packed:
            return static_cast<double>(static_cast<std::int64_t>((s * 7919 + c * 104729) % 16777216) - 8388608);
        case SampleFormat::Int32:
            return static_cast<double>(static_cast<std::int32_t>(static_cast<std::uint32_t>(s * 2654435761U + c * 40503U)));
        case SampleFormat::Float32:
            return static_cast<double>(static_cast<float>(static_cast<int>((s * 13 + c * 7) % 2001) - 1000) * 0.001953125f +
                                       static_cast<float>(c));
        default:
            return static_cast<double>((s * 31 + c) % 100003) * 1e-7 - 0.005;
    }
}

/** Writes one sample with relaxed atomic byte stores: the recorder may read a view the producer is overwriting. */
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
            std::memcpy(bytes, &v, 3); // little-endian hosts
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

//=============================================================================================================

StreamInfo makeInfo(SampleFormat format, SampleLayout layout, std::size_t channels, bool stim)
{
    StreamInfo info;
    info.name = "eeg";
    info.sourceId = "test:42";
    info.format = format;
    info.layout = layout;
    info.sfreq = kSfreq;
    info.clockDomain = "test:42";
    info.eventLabels = {"", "standard", "target"};
    const bool integer = format == SampleFormat::Int16 || format == SampleFormat::Int24Packed ||
        format == SampleFormat::Int32;
    for (std::size_t c = 0; c < channels; ++c) {
        StreamChannelInfo channel;
        channel.name = "EEG " + std::to_string(c + 1);
        channel.kind = StreamChannelKind::Eeg;
        channel.unit = StreamUnit::Volt;
        channel.scale = integer ? 1e-7 : 1.0;
        if (c == 1) {
            channel.scale = 0.5;
            channel.unitExponent = -6;
        }
        info.channels.push_back(channel);
    }
    if (stim) {
        StreamChannelInfo trigger;
        trigger.name = "STI 014";
        trigger.kind = StreamChannelKind::Stim;
        trigger.unit = StreamUnit::None;
        info.channels.push_back(trigger);
    }
    return info;
}

/** Commits samples [first, first + count) of sampleValue() and the events that fall into them. */
[[nodiscard]] bool produce(StreamWriter& writer, SampleFormat format, std::uint64_t first, std::size_t count,
                           const std::vector<StreamEvent>& events = {})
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
                storeSample(format, part.at(c, s), sampleValue(format, first + done + s, c));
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

/** Everything a Lossless reader delivers until the end of the stream, as raw values (samples x channels). */
std::vector<double> drainRaw(StreamReader& reader)
{
    std::vector<double> values;
    for (;;) {
        auto lease = reader.lease(1, 1s);
        if (!lease) {
            break;
        }
        const SampleBlock& view = **lease;
        std::vector<double> block(view.channelCount() * view.sampleCount());
        SampleConvertOptions raw;
        raw.scaling = SampleScaling::Raw;
        // Column-major channels x samples: one frame after the other.
        const auto frames = StridedMatrixRef<double>::columnMajor(block.data(), view.channelCount(), view.sampleCount());
        if (!decode(view, frames, raw).ok()) {
            break;
        }
        values.insert(values.end(), block.begin(), block.end());
    }
    return values;
}

/** Stim column of the recorder's STI 101 for @p events over samples [first, first + count). */
std::vector<double> stimColumn(const std::vector<StreamEvent>& events, std::uint64_t first, std::size_t count)
{
    std::vector<double> stim(count, 0.0);
    std::int32_t code = 0;
    std::uint64_t end = 0;
    std::size_t next = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint64_t s = first + i;
        while (next < events.size() && events[next].sample == s) {
            code = events[next].code;
            end = s + std::max<std::uint32_t>(events[next].duration, 1U);
            ++next;
        }
        stim[i] = s < end ? static_cast<double>(code) : 0.0;
    }
    return stim;
}

std::filesystem::path python()
{
    const std::filesystem::path exe = mne::test::find_executable("python3");
    return exe.empty() ? mne::test::find_executable("python") : exe;
}

/** Runs check_recording.py on @p spec; returns "OK", "SKIP ..." or the failure. */
std::string checkWithMne(const mne::TemporaryDirectory& dir, const mne::JSONObject& spec)
{
    const std::filesystem::path exe = python();
    if (exe.empty()) {
        return std::string("SKIP no python");
    }
    const std::string specPath = mne::utf8_from_path(dir.file_path("spec.json"));
    if (!mne::write_text_file(mne::path_from_utf8(specPath), mne::JSONDocument(spec).to_json()).has_value()) {
        return std::string("FAIL cannot write spec");
    }
    mne::ProcessOptions options;
    // Import timings on stderr stand in for notices such as Matplotlib building its font cache.
    options.environment = {{"PYTHONPROFILEIMPORTTIME", "1"}};
    options.timeout = std::chrono::milliseconds(300000);
    const mne::ProcessResult process = mne::run_process(exe, std::vector<std::string>{ACQ_RECORDER_CHECK_SCRIPT, specPath}, options);
    if (!process.started || process.timed_out) {
        return std::string("FAIL check_recording.py did not finish");
    }
    // Python packages may print notices to stderr (Matplotlib's font cache on a first run).
    const std::string output(mne::trimmed(process.std_out));
    const std::string text(mne::trimmed(output + '\n' + process.std_err));
    if (process.exit_code == 2) {
        return std::string("SKIP ") + text;
    }
    return process.exit_code == 0 && output.ends_with(std::string("OK")) ? std::string("OK") : text;
}

bool writeDoubles(const std::string& path, const std::vector<double>& values)
{
    return mne::write_file_bytes(mne::path_from_utf8(path), std::as_bytes(std::span(values))).has_value();
}

/** @p path with forward slashes, as slashes() (Windows joins with '\\'). */
std::string slashes(std::string path)
{
    std::ranges::replace(path, '\\', '/');
    return path;
}

/** Sets the permissions of @p path, replacing all of them, as QFile::setPermissions(). */
bool setPermissions(const std::string& path, std::filesystem::perms permissions)
{
    std::error_code error;
    std::filesystem::permissions(mne::path_from_utf8(path), permissions, std::filesystem::perm_options::replace, error);
    return !error;
}

std::string formatName(SampleFormat format, bool physical)
{
    if (physical) {
        return std::string("double");
    }
    switch (format) {
        case SampleFormat::Int16:
            return std::string("short");
        case SampleFormat::Int24Packed:
        case SampleFormat::Int32:
            return std::string("int");
        case SampleFormat::Float32:
            return std::string("single");
        default:
            return std::string("double");
    }
}

/** The recording child of the crash test: records int16 samples until it is killed. */
int recordChild(const char* path)
{
    auto writer = StreamWriter::create(makeInfo(SampleFormat::Int16, SampleLayout::Interleaved, 4, false));
    if (!writer) {
        return 3;
    }
    FIFFRecorderOptions options;
    options.bufferSamples = 100;
    auto recorder = FIFFRecorder::start(writer->stream(), path, options);
    if (!recorder) {
        std::printf("ERROR %s\n", recorder.error().text().c_str());
        return 4;
    }
    std::uint64_t next = 0;
    std::uint64_t reported = 0;
    for (;;) {
        if (!produce(*writer, SampleFormat::Int16, next, 50, {{next + 10, 0, 1}})) {
            return 5;
        }
        next += 50;
        const std::uint64_t flushed = recorder->stats().samples;
        if (flushed != reported) {
            reported = flushed;
            std::printf("flushed %llu\n", static_cast<unsigned long long>(flushed));
            std::fflush(stdout);
        }
        std::this_thread::sleep_for(2ms);
    }
}

} // namespace

//=============================================================================================================
/**
 * Tests the FIFF bridge of mne_acq.
 */
class TestFIFFRecorder
{
public:
    void initTestCase();
    void convertsInfo();
    void refusesInfoWithoutFiff();
    void recordsNativeFormats_data();
    void recordsNativeFormats();
    void recordsLostSamplesAsSkips();
    void splitsFiles();
    void recordsBids();
    void survivesSigkill();
    void reportsErrors();
    void reportsDiskFailure();
    void reportsSidecarFailure();
    void lifeCycle();

private:
    struct Recorded
    {
        std::vector<double> stored; // samples x channels as stored, stim included
        std::vector<StreamEvent> events;
        FIFFRecorderStats stats;
        StringList files;
        mne::StringList chNames;
        SampleFormat format = SampleFormat::Float32;
        bool physical = false;
    };

    Recorded record(const StreamInfo& info, const std::string& path, std::size_t samples,
                    const FIFFRecorderOptions& options, std::uint64_t skipFirst = 0);
    mne::JSONObject spec(const Recorded& r, const std::string& fif, std::size_t channels) const;

    mne::TemporaryDirectory m_dir;
};

//=============================================================================================================

void TestFIFFRecorder::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
}

//=============================================================================================================

TestFIFFRecorder::Recorded TestFIFFRecorder::record(const StreamInfo& info, const std::string& path,
                                                    std::size_t samples, const FIFFRecorderOptions& options,
                                                    std::uint64_t skipFirst)
{
    Recorded r;
    r.format = info.format;
    auto writer = StreamWriter::create(info);
    if (!writer) {
        Log::warning("{}", writer.error().text());
        return r;
    }
    // Samples before the recording starts: the file then starts at FIFF first_samp = skipFirst.
    if (skipFirst > 0) {
        if (!produce(*writer, info.format, 0, static_cast<std::size_t>(skipFirst))) {
            return r;
        }
    }
    auto reference = writer->stream().reader(StreamReader::ReadMode::Lossless);
    auto recorder = FIFFRecorder::start(writer->stream(), path, options);
    if (!recorder) {
        Log::warning("{}", recorder.error().text());
        return r;
    }
    for (std::uint64_t s = skipFirst; s < skipFirst + samples; s += 97) {
        const auto k = static_cast<std::int32_t>((s / 97) % 3);
        r.events.push_back({s + 3, k == 0 ? 0U : 5U, k == 2 ? 7 : k + 1});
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
    const std::vector<double> raw = drainRaw(*reference);
    const StreamError stopped = recorder->stop();
    if (!stopped.ok()) {
        Log::warning("{}", stopped.text());
        return r;
    }
    r.stats = recorder->stats();
    r.files = recorder->files();
    r.physical = std::any_of(info.channels.begin(), info.channels.end(),
                             [](const StreamChannelInfo& c) { return c.offset != 0.0 || c.digitalBits != 0; });
    const bool addStim = std::none_of(info.channels.begin(), info.channels.end(),
                                      [](const StreamChannelInfo& c) { return c.kind == StreamChannelKind::Stim; });
    const std::size_t channels = info.channelCount();
    const std::size_t out = channels + (addStim ? 1 : 0);
    const std::vector<double> stim = stimColumn(r.events, skipFirst, samples);
    r.stored.resize(samples * out);
    for (std::size_t s = 0; s < samples; ++s) {
        for (std::size_t c = 0; c < channels; ++c) {
            double value = raw[s * channels + c];
            if (r.physical) {
                // Stored as raw * scale + offset in channel units, with the power of ten as calibration.
                value *= info.channels[c].scale;
                value += info.channels[c].offset;
            }
            r.stored[s * out + c] = value;
        }
        if (addStim) {
            r.stored[s * out + channels] = stim[s];
        }
    }
    for (const StreamChannelInfo& c : info.channels) {
        r.chNames.push_back(c.name);
    }
    if (addStim) {
        r.chNames.push_back(std::string("STI 101"));
    }
    return r;
}

//=============================================================================================================

mne::JSONObject TestFIFFRecorder::spec(const Recorded& r, const std::string& fif, std::size_t channels) const
{
    // Next to the test's files, never inside a BIDS dataset, where the validator would reject it.
    const std::string expected = mne::utf8_from_path(m_dir.file_path(mne::utf8_from_path(mne::path_from_utf8(fif).filename()) + ".expected"));
    writeDoubles(expected, r.stored);
    mne::JSONObject spec;
    spec[std::string("fif")] = fif;
    spec[std::string("expected")] = expected;
    spec[std::string("first_samp")] = static_cast<std::int64_t>(r.stats.firstSample);
    spec[std::string("n_times")] = static_cast<std::int64_t>(r.stored.size() / channels);
    spec[std::string("orig_format")] = formatName(r.format, r.physical);
    spec[std::string("files")] = static_cast<int>(r.files.size());
    spec[std::string("ch_names")] = mne::JSONArray::from_string_list(r.chNames);
    Raw raw = read_raw_fif(r.files.front()).value();
    spec[std::string("meas_date")] = mne::JSONArray{raw.info.meas_date[0], raw.info.meas_date[1]};
    spec[std::string("device_info")] = mne::JSONObject{{std::string("type"), std::string("test")},
                                                       {std::string("serial"), std::string("test:42")}};
    spec[std::string("description_contains")] = std::string("clock_domain=test:42");
    mne::JSONArray annotations;
    const char* labels[] = {"", "standard", "target"};
    for (const StreamEvent& e : r.events) {
        annotations.append(mne::JSONArray{static_cast<std::int64_t>(e.sample), static_cast<std::int64_t>(e.duration),
                                          e.code < 3 ? std::string(labels[e.code]) : std::to_string(e.code)});
    }
    spec[std::string("annotations")] = annotations;
    return spec;
}

//=============================================================================================================

void TestFIFFRecorder::convertsInfo()
{
    // From FIFF and back: every channel field and the measurement info survive.
    Info fiff;
    fiff.sfreq = 600.0f;
    fiff.linefreq = 50.0f;
    fiff.highpass = 0.1f;
    fiff.lowpass = 172.0f;
    fiff.experimenter = "cd";
    fiff.meas_date[0] = 1793700000;
    fiff.meas_date[1] = 5;
    fiff.bads.push_back("MEG 0113");
    const int kinds[] = {FIFFV_MEG_CH, FIFFV_EEG_CH, FIFFV_STIM_CH, FIFFV_RESP_CH, FIFFV_BIO_CH};
    for (int k = 0; k < 5; ++k) {
        ChannelInfo ch;
        ch.ch_name = k == 0 ? std::string("MEG 0113") : "CH " + std::to_string(k);
        ch.kind = kinds[k];
        ch.scanNo = k + 1;
        ch.logNo = 100 + k;
        ch.unit = k == 0 ? FIFF_UNIT_T : FIFF_UNIT_V;
        ch.unit_mul = k == 1 ? -6 : 0;
        ch.cal = 3e-13f * static_cast<float>(k + 1);
        ch.range = k == 2 ? 2.0f : 1.0f;
        ch.chpos.coil_type = k == 0 ? 3012 : 1;
        ch.chpos.r0 = Eigen::Vector3f(0.01f * static_cast<float>(k), 0.02f, 0.03f);
        ch.coord_frame = FIFFV_COORD_DEVICE;
        fiff.chs.push_back(ch);
        fiff.ch_names.push_back(ch.ch_name);
    }
    fiff.nchan = 5;
    const StreamInfo info = from_info(fiff, SampleFormat::Int32);
    MNE_COMPARE(info.format, SampleFormat::Int32);
    MNE_COMPARE(info.channelCount(), std::size_t(5));
    MNE_COMPARE(info.channels[0].kind, StreamChannelKind::Meg);
    MNE_COMPARE(info.channels[2].kind, StreamChannelKind::Stim);
    MNE_COMPARE(info.channels[3].kind, StreamChannelKind::Respiration);
    MNE_COMPARE(info.channels[4].kind, StreamChannelKind::Unknown);
    MNE_COMPARE(info.channels[1].unitExponent, -6);
    MNE_COMPARE(info.channels[2].scale, static_cast<double>(fiff.chs[2].cal) * 2.0);
    MNE_COMPARE(info.extensions.size(), std::size_t(1));

    auto back = to_info(info);
    MNE_VERIFY(back);
    MNE_COMPARE(back->nchan, 5);
    MNE_COMPARE(back->sfreq, 600.0f);
    MNE_COMPARE(back->linefreq, 50.0f);
    MNE_COMPARE(back->experimenter, fiff.experimenter);
    MNE_COMPARE(back->meas_date[0], fiff.meas_date[0]);
    MNE_COMPARE(back->bads, fiff.bads);
    for (std::size_t k = 0; k < 5; ++k) {
        MNE_COMPARE(back->chs[k].ch_name, fiff.chs[k].ch_name);
        MNE_COMPARE(back->chs[k].kind, fiff.chs[k].kind);
        MNE_COMPARE(back->chs[k].logNo, fiff.chs[k].logNo);
        MNE_COMPARE(back->chs[k].unit, fiff.chs[k].unit);
        MNE_COMPARE(back->chs[k].unit_mul, fiff.chs[k].unit_mul);
        MNE_COMPARE(back->chs[k].cal, fiff.chs[k].cal);
        MNE_COMPARE(back->chs[k].range, fiff.chs[k].range);
        MNE_COMPARE(back->chs[k].chpos.coil_type, fiff.chs[k].chpos.coil_type);
        MNE_COMPARE(back->chs[k].chpos.r0, fiff.chs[k].chpos.r0);
        MNE_COMPARE(back->chs[k].coord_frame, fiff.chs[k].coord_frame);
    }

    // An edited channel wins over its FIFF fields: the new scale with its power of ten goes into cal.
    StreamInfo edited = info;
    edited.channels[1].scale = 0.25;
    edited.channels[1].unitExponent = -3;
    auto changed = to_info(edited);
    MNE_VERIFY(changed);
    MNE_COMPARE(changed->chs[1].cal, 0.25e-3f);
    MNE_COMPARE(changed->chs[1].range, 1.0f);
    MNE_COMPARE(changed->chs[1].unit_mul, 0);

    // A damaged payload is reported rather than half applied.
    StreamInfo corrupt = info;
    corrupt.extensions[0].data.resize(10);
    MNE_COMPARE(to_info(corrupt).error().code(), StreamErrorCode::InvalidParameter);
}

//=============================================================================================================

void TestFIFFRecorder::refusesInfoWithoutFiff()
{
    // Channels described only by kind and unit get FIFF fields from them; Unknown units become misc.
    StreamInfo info = makeInfo(SampleFormat::Float32, SampleLayout::Interleaved, 2, true);
    StreamChannelInfo hbo;
    hbo.name = "S1_D1 hbo";
    hbo.kind = StreamChannelKind::Fnirs;
    hbo.unit = StreamUnit::Molar;
    info.channels.push_back(hbo);
    hbo.name = "S1_D1 hbr";
    info.channels.push_back(hbo);
    StreamChannelInfo unknown;
    unknown.name = "AUX";
    unknown.kind = StreamChannelKind::Ecg;
    info.channels.push_back(unknown);
    StreamChannelInfo marker;
    marker.name = "MARKER";
    marker.kind = StreamChannelKind::Marker;
    marker.unit = StreamUnit::None;
    info.channels.push_back(marker);
    StreamChannelInfo od;
    od.name = "S2_D3 760";
    od.kind = StreamChannelKind::Fnirs;
    od.unit = StreamUnit::None;
    od.wavelength = 760.0;
    od.location = StreamChannelLocation{.position = {0.01, 0.02, 0.08}, .source = {0.0, 0.02, 0.085}, .detector = {0.02, 0.02, 0.075}};
    info.channels.push_back(od);
    auto fiff = to_info(info);
    MNE_VERIFY(fiff);
    MNE_COMPARE(fiff->chs[0].kind, FIFFV_EEG_CH);
    MNE_COMPARE(fiff->chs[0].chpos.coil_type, FIFFV_COIL_EEG);
    MNE_COMPARE(fiff->chs[0].unit, FIFF_UNIT_V);
    MNE_VERIFY(mne::test::fuzzy_compare(fiff->chs[1].cal, 0.5e-6f));
    MNE_COMPARE(fiff->chs[2].kind, FIFFV_STIM_CH);
    MNE_COMPARE(fiff->chs[2].unit, FIFF_UNIT_NONE);
    MNE_COMPARE(fiff->chs[3].chpos.coil_type, FIFFV_COIL_FNIRS_HBO);
    MNE_COMPARE(fiff->chs[4].chpos.coil_type, FIFFV_COIL_FNIRS_HBR);
    MNE_COMPARE(fiff->chs[4].unit, FIFF_UNIT_MOL);
    MNE_COMPARE(fiff->chs[5].kind, FIFFV_MISC_CH);
    MNE_COMPARE(fiff->chs[5].unit, FIFF_UNIT_NONE);
    MNE_COMPARE(fiff->chs[6].kind, FIFFV_STIM_CH); // a device marker row is a trigger channel
    MNE_COMPARE(fiff->lowpass, 500.0f);

    // An optical density channel: MNE-Python's loc of midpoint, source, detector and wavelength, in the head frame
    MNE_COMPARE(fiff->chs[7].chpos.coil_type, FIFFV_COIL_FNIRS_OD);
    MNE_COMPARE(fiff->chs[7].coord_frame, FIFFV_COORD_HEAD);
    MNE_VERIFY(mne::test::fuzzy_compare(fiff->chs[7].chpos.r0[2], 0.08f));
    MNE_VERIFY(mne::test::fuzzy_compare(fiff->chs[7].chpos.ex[2], 0.085f));
    MNE_VERIFY(mne::test::fuzzy_compare(fiff->chs[7].chpos.ey[0], 0.02f));
    MNE_VERIFY(mne::test::fuzzy_compare(fiff->chs[7].chpos.ez[0], 760.0f));
    MNE_VERIFY(fiff->chs[3].coord_frame != FIFFV_COORD_HEAD); // no location given
    const StreamInfo back = from_info(*fiff, SampleFormat::Float32);
    MNE_VERIFY(back.channels[7].location.has_value());
    MNE_VERIFY(!back.channels[3].location.has_value()); // nor did it come back with one
    MNE_VERIFY(std::abs(back.channels[7].location->detector[2] - 0.075) < 1e-7);
    MNE_VERIFY(std::abs(back.channels[7].wavelength - 760.0) < 1e-4);
    MNE_COMPARE(back.channels[3].wavelength, 0.0); // HbO has no wavelength

    // FIFF has no complex or segmented raw data.
    StreamInfo complex = info;
    complex.format = SampleFormat::ComplexInt16;
    MNE_COMPARE(to_info(complex).error().code(), StreamErrorCode::UnsupportedFormat);
    StreamInfo segmented = info;
    segmented.segmentation.mode = StreamSegmentation::Mode::Triggered;
    MNE_COMPARE(to_info(segmented).error().code(), StreamErrorCode::UnsupportedFormat);
}

//=============================================================================================================

void TestFIFFRecorder::recordsNativeFormats_data()
{
    mne::test::add_column<int>("format");
    mne::test::add_column<int>("layout");
    mne::test::add_column<bool>("stim");
    mne::test::add_column<double>("offset");
    mne::test::add_column<bool>("direct");
    mne::test::add_column<std::uint64_t>("first");
    mne::test::add_column<int>("digital");

    const int il = static_cast<int>(SampleLayout::Interleaved);
    mne::test::new_row("int16") << static_cast<int>(SampleFormat::Int16) << il << false << 0.0 << true << std::uint64_t(0) << 0;
    mne::test::new_row("int16 own stim") << static_cast<int>(SampleFormat::Int16) << il << true << 0.0 << true << std::uint64_t(0) << 0;
    mne::test::new_row("int24") << static_cast<int>(SampleFormat::Int24Packed) << il << false << 0.0 << true << std::uint64_t(0) << 0;
    mne::test::new_row("int32") << static_cast<int>(SampleFormat::Int32) << il << false << 0.0 << false << std::uint64_t(0) << 0;
    mne::test::new_row("float32") << static_cast<int>(SampleFormat::Float32) << il << false << 0.0 << true << std::uint64_t(0) << 0;
    mne::test::new_row("float32 planar") << static_cast<int>(SampleFormat::Float32) << static_cast<int>(SampleLayout::Planar)
                                         << false << 0.0 << true << std::uint64_t(0) << 0;
    mne::test::new_row("float64 late start") << static_cast<int>(SampleFormat::Float64) << il << false << 0.0 << true
                                             << std::uint64_t(1234) << 0;
    mne::test::new_row("int32 digital bits (physical)") << static_cast<int>(SampleFormat::Int32) << il << false << 0.0
                                                        << true << std::uint64_t(0) << 3;
    mne::test::new_row("int16 offset (physical)") << static_cast<int>(SampleFormat::Int16) << il << false << 0.5 << true
                                                  << std::uint64_t(0) << 0;
}

void TestFIFFRecorder::recordsNativeFormats()
{
    MNE_FETCH(int, format);
    MNE_FETCH(int, layout);
    MNE_FETCH(bool, stim);
    MNE_FETCH(double, offset);
    MNE_FETCH(bool, direct);
    MNE_FETCH(std::uint64_t, first);
    MNE_FETCH(int, digital);
    const auto fmt = static_cast<SampleFormat>(format);
    StreamInfo info = makeInfo(fmt, static_cast<SampleLayout>(layout), 3, stim);
    info.channels[2].offset = offset;
    info.channels[0].digitalBits = static_cast<std::uint8_t>(digital);

    std::string name = std::format("{}_raw.fif", mne::test::current_data_tag());
    std::ranges::replace(name, ' ', '_');
    const std::string path = mne::utf8_from_path(m_dir.file_path(name));
    FIFFRecorderOptions options;
    options.bufferSamples = 1000;
    options.directIo = direct;
    options.device = {"test", "", "Test amplifier", "test://42"};
    const std::size_t samples = 2500;
    const auto before = std::chrono::floor<std::chrono::microseconds>(std::chrono::system_clock::now());
    const Recorded r = record(info, path, samples, options, first);
    const auto after = std::chrono::system_clock::now();
    MNE_COMPARE(r.files.size(), std::size_t(1));
    MNE_COMPARE(r.stats.firstSample, first);
    MNE_COMPARE(r.stats.samples, std::uint64_t(samples));
    MNE_COMPARE(r.stats.lost, std::uint64_t(0));
    MNE_COMPARE(r.stats.events, std::uint64_t(r.events.size()));
    MNE_COMPARE(r.stats.buffers, std::uint64_t(3));
    MNE_COMPARE(r.stats.files, std::size_t(1));
#if defined(__APPLE__)
    MNE_COMPARE(r.stats.directIo, direct);
#endif

    // MNE-CPP reads raw * cal * range of every stored sample.
    Raw raw = read_raw_fif(path).value();
    MNE_COMPARE(raw.first_samp, static_cast<fiff_int_t>(first));
    MNE_COMPARE(raw.last_samp, static_cast<fiff_int_t>(first + samples - 1));
    MNE_COMPARE(raw.info.device_info.type, std::string("test"));
    MNE_COMPARE(raw.info.device_info.model, std::string("Test amplifier"));
    MNE_COMPARE(raw.info.device_info.serial, std::string("test:42"));
    MNE_VERIFY((raw.info.description.find("lock=Free") != std::string::npos));
    const std::chrono::sys_time<std::chrono::microseconds> zero{std::chrono::seconds(raw.info.meas_date[0]) + std::chrono::microseconds(raw.info.meas_date[1])};
    const auto start = zero + std::chrono::microseconds(std::llround(static_cast<double>(first) * 1e6 / kSfreq));
    MNE_VERIFY(before <= start && start <= after);
    Eigen::MatrixXd data, times;
    MNE_VERIFY(raw.read_raw_segment(data, times));
    const std::size_t out = static_cast<std::size_t>(raw.info.nchan);
    MNE_COMPARE(out, static_cast<std::size_t>(r.chNames.size()));
    for (std::size_t s = 0; s < samples; ++s) {
        for (std::size_t c = 0; c < out; ++c) {
            const double expected = r.stored[s * out + c] * raw.cals(static_cast<Eigen::Index>(c));
            if (data(static_cast<Eigen::Index>(c), static_cast<Eigen::Index>(s)) != expected) {
                MNE_FAIL(std::format("sample {} channel {}: {} != {}", s, c, data(static_cast<Eigen::Index>(c), static_cast<Eigen::Index>(s)), expected));
            }
        }
    }
    FIFFStream stream(path);
    MNE_VERIFY(stream.open());
    Annotations annotations;
    fiff_int_t origTime[2] = {0, 0};
    MNE_VERIFY(stream.read_annotations(stream.dirtree(), annotations, origTime));
    MNE_COMPARE(origTime[0], raw.info.meas_date[0]);
    MNE_COMPARE(annotations.size(), static_cast<int>(r.events.size()));
    MNE_COMPARE(annotations[1].description, std::string("target"));

    const std::string result = checkWithMne(m_dir, spec(r, path, out));
    MNE_VERIFY2(result == std::string("OK") || result.starts_with(std::string("SKIP")), result);
    if (result != std::string("OK")) {
        Log::warning("{}", result);
    }
}

//=============================================================================================================

void TestFIFFRecorder::recordsLostSamplesAsSkips()
{
    // A tiny ring and a producer that never waits: the recorder's reader falls behind and loses samples.
    StreamInfo info = makeInfo(SampleFormat::Int32, SampleLayout::Interleaved, 8, false);
    SampleStreamOptions ring;
    ring.capacitySamples = 64;
    ring.mirror = false;
    auto writer = StreamWriter::create(info, ring);
    MNE_VERIFY(writer);
    const std::string path = mne::utf8_from_path(m_dir.file_path("lossy_raw.fif"));
    FIFFRecorderOptions options;
    options.bufferSamples = 512;
    auto recorder = FIFFRecorder::start(writer->stream(), path, options);
    MNE_VERIFY(recorder);
    const std::size_t samples = 400000;
    for (std::uint64_t s = 0; s < samples; s += 32) {
        MNE_VERIFY(produce(*writer, info.format, s, 32));
    }
    writer->finish();
    MNE_VERIFY(recorder->stop().ok());
    const FIFFRecorderStats stats = recorder->stats();
    MNE_VERIFY2(stats.lost > 0, "the reader was expected to fall behind a 64-sample ring");
    MNE_COMPARE(stats.samples, std::uint64_t(samples));

    // Every sample is either the produced value or a zero inside a BAD_ACQ_SKIP annotation.
    Raw raw = read_raw_fif(path).value();
    Eigen::MatrixXd data, times;
    MNE_VERIFY(raw.read_raw_segment(data, times));
    MNE_COMPARE(data.cols(), static_cast<Eigen::Index>(samples));
    FIFFStream stream(path);
    MNE_VERIFY(stream.open());
    Annotations annotations;
    fiff_int_t origTime[2] = {0, 0};
    MNE_VERIFY(stream.read_annotations(stream.dirtree(), annotations, origTime));
    std::vector<bool> skipped(samples, false);
    std::uint64_t total = 0;
    mne::JSONArray expectedAnnotations;
    for (std::size_t i = 0; i < annotations.size(); ++i) {
        MNE_COMPARE(annotations[i].description, std::string("BAD_ACQ_SKIP"));
        const auto first = static_cast<std::uint64_t>(std::llround(annotations[i].onset * kSfreq));
        const auto count = static_cast<std::uint64_t>(std::llround(annotations[i].duration * kSfreq));
        total += count;
        for (std::uint64_t s = first; s < first + count; ++s) {
            skipped[s] = true;
        }
        expectedAnnotations.append(mne::JSONArray{static_cast<std::int64_t>(first), static_cast<std::int64_t>(count), "BAD_ACQ_SKIP"});
    }
    MNE_COMPARE(total, stats.lost);
    std::vector<double> stored(samples * 9, 0.0);
    for (std::size_t s = 0; s < samples; ++s) {
        for (std::size_t c = 0; c < 8; ++c) {
            const double value = skipped[s] ? 0.0 : sampleValue(info.format, s, c);
            stored[s * 9 + c] = value;
            if (data(static_cast<Eigen::Index>(c), static_cast<Eigen::Index>(s)) !=
                value * raw.cals(static_cast<Eigen::Index>(c))) {
                MNE_FAIL(std::format("sample {} channel {}", s, c));
            }
        }
    }

    Recorded r;
    r.stored = stored;
    r.stats = stats;
    r.files = recorder->files();
    r.format = info.format;
    for (std::size_t c = 0; c < 8; ++c) {
        r.chNames.push_back(info.channels[c].name);
    }
    r.chNames.push_back(std::string("STI 101"));
    mne::JSONObject check = spec(r, path, 9);
    check[std::string("annotations")] = expectedAnnotations;
    check[std::string("device_info")] = mne::JSONObject{{std::string("serial"), std::string("test:42")}};
    const std::string result = checkWithMne(m_dir, check);
    MNE_VERIFY2(result == std::string("OK") || result.starts_with(std::string("SKIP")), result);
    if (result != std::string("OK")) {
        Log::warning("{}", result);
    }
}

//=============================================================================================================

void TestFIFFRecorder::splitsFiles()
{
    // 2 MiB parts of 16 float64 channels: the first keeps 1 MiB free for its annotations, as MNE-Python.
    StreamInfo info = makeInfo(SampleFormat::Float64, SampleLayout::Interleaved, 16, true);
    // The doubled separator checks that later parts keep the directory exactly as given.
    const std::string path = mne::utf8_from_path(m_dir.path()) + std::string("//split_raw.fif");
    FIFFRecorderOptions options;
    options.bufferSamples = 500;
    options.splitBytes = 2 * 1048576;
    options.device = {"test", "", "", ""};
    const std::size_t samples = 40000;
    const Recorded r = record(info, path, samples, options);
    MNE_VERIFY(r.files.size() >= 3);
    MNE_COMPARE(r.stats.files, r.files.size());
    MNE_COMPARE(r.files[0], path);
    MNE_COMPARE(r.files[1], mne::utf8_from_path(m_dir.path()) + std::string("//split_raw-1.fif"));
    std::uint64_t next = 0;
    for (const std::string& part : r.files) {
        MNE_VERIFY(std::filesystem::file_size(mne::path_from_utf8(part)) <= options.splitBytes);
        Raw raw = read_raw_fif(part).value();
        MNE_COMPARE(raw.first_samp, static_cast<fiff_int_t>(next));
        next = static_cast<std::uint64_t>(raw.last_samp) + 1;
    }
    MNE_COMPARE(next, std::uint64_t(samples));

    const std::string result = checkWithMne(m_dir, spec(r, path, 17));
    MNE_VERIFY2(result == std::string("OK") || result.starts_with(std::string("SKIP")), result);
    if (result != std::string("OK")) {
        Log::warning("{}", result);
    }
}

//=============================================================================================================

void TestFIFFRecorder::recordsBids()
{
    const std::string root = mne::utf8_from_path(m_dir.file_path("bids"));
    const BIDSPath bids(path_from_utf8(root), "01", "1", "oddball");
    StreamInfo info = makeInfo(SampleFormat::Int16, SampleLayout::Interleaved, 4, false);
    FIFFRecorderOptions options;
    options.datasetName = "Recorder test";
    options.bufferSamples = 1000;
    options.device = {"test", "", "Test amplifier", "test://42"};

    auto writer = StreamWriter::create(info);
    MNE_VERIFY(writer);
    auto reference = writer->stream().reader(StreamReader::ReadMode::Lossless);
    auto recorder = FIFFRecorder::start(writer->stream(), bids, options);
    MNE_VERIFY(recorder);
    std::vector<StreamEvent> events = {{100, 0, 1}, {1100, 0, 2}, {2100, 0, 1}};
    MNE_VERIFY(produce(*writer, info.format, 0, 3000, events));
    writer->finish();
    const std::vector<double> rawValues = drainRaw(*reference);
    MNE_VERIFY(recorder->stop().ok());

    const std::string fif = root + std::string("/sub-01/ses-1/meg/sub-01_ses-1_task-oddball_meg.fif");
    MNE_COMPARE(slashes(recorder->files().front()), slashes(fif)); // Windows joins with '\\'
    for (const char* sidecar : {"/dataset_description.json", "/sub-01/ses-1/meg/sub-01_ses-1_task-oddball_meg.json",
                                "/sub-01/ses-1/meg/sub-01_ses-1_task-oddball_channels.tsv",
                                "/sub-01/ses-1/meg/sub-01_ses-1_task-oddball_events.tsv"}) {
        MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(root + std::string(sidecar))), sidecar);
    }

    Recorded r;
    r.format = info.format;
    r.stats = recorder->stats();
    r.files = recorder->files();
    r.events = events;
    const std::vector<double> stim = stimColumn(events, 0, 3000);
    r.stored.resize(3000 * 5);
    for (std::size_t s = 0; s < 3000; ++s) {
        for (std::size_t c = 0; c < 4; ++c) {
            r.stored[s * 5 + c] = rawValues[s * 4 + c];
        }
        r.stored[s * 5 + 4] = stim[s];
        if (s < 4) {
            r.chNames.push_back(info.channels[s].name);
        }
    }
    r.chNames.push_back(std::string("STI 101"));
    mne::JSONObject check = spec(r, fif, 5);
    check[std::string("bids")] =
        mne::JSONObject{{std::string("root"), root}, {std::string("subject"), std::string("01")}, {std::string("session"), std::string("1")}, {std::string("task"), std::string("oddball")}};
    const std::string result = checkWithMne(m_dir, check);
    MNE_VERIFY2(result == std::string("OK") || result.starts_with(std::string("SKIP")), result);
    if (result != std::string("OK")) {
        Log::warning("{}", result);
    }

    // A split BIDS recording names every part split-NN, the first renamed once the second exists.
    const std::string splitRoot = mne::utf8_from_path(m_dir.file_path("bids_split"));
    BIDSPath split(path_from_utf8(splitRoot), "02", "", "rest");
    split.set_run("1");
    StreamInfo wide = makeInfo(SampleFormat::Float64, SampleLayout::Interleaved, 32, false);
    options.datasetName.clear();
    options.splitBytes = 2 * 1048576;
    options.bufferSamples = 200;
    auto splitWriter = StreamWriter::create(wide);
    MNE_VERIFY(splitWriter);
    auto splitRecorder = FIFFRecorder::start(splitWriter->stream(), split, options);
    MNE_VERIFY(splitRecorder);
    for (std::uint64_t s = 0; s < 12000; s += 1000) {
        MNE_VERIFY(produce(*splitWriter, wide.format, s, 1000));
    }
    splitWriter->finish();
    MNE_VERIFY(splitRecorder->stop().ok());
    const auto files = splitRecorder->files();
    MNE_VERIFY(files.size() >= 2);
    MNE_COMPARE(slashes(files[0]),
                slashes(splitRoot + std::string("/sub-02/meg/sub-02_task-rest_run-01_split-01_meg.fif")));
    MNE_COMPARE(slashes(files[1]),
                slashes(splitRoot + std::string("/sub-02/meg/sub-02_task-rest_run-01_split-02_meg.fif")));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(splitRoot + std::string("/sub-02/meg/sub-02_task-rest_run-01_meg.fif"))));
}

//=============================================================================================================

void TestFIFFRecorder::survivesSigkill()
{
    const std::string path = mne::utf8_from_path(m_dir.file_path("killed_raw.fif"));
    mne::test::ChildProcess child(mne::test::sibling_executable("test_acq_fiff_recorder"), {"--record-child", path});
    MNE_VERIFY(child.wait_for_started());
    std::uint64_t flushed = 0;
    std::size_t read = 0;
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    while (flushed < 2000 && std::chrono::steady_clock::now() < deadline) {
        if (child.wait_for_more_output(read, 1000ms)) {
            const std::string out = child.std_out();
            for (std::size_t end = out.find('\n', read); end != std::string::npos; end = out.find('\n', read)) {
                const std::string_view line = mne::trimmed(std::string_view(out).substr(read, end - read));
                if (line.starts_with("flushed ")) {
                    static_cast<void>(std::from_chars(line.data() + 8, line.data() + line.size(), flushed));
                }
                read = end + 1;
            }
        }
        MNE_VERIFY2(child.running(), child.std_err());
    }
    MNE_VERIFY(flushed >= 2000);
    child.kill(); // SIGKILL on POSIX, TerminateProcess on Windows
    MNE_VERIFY(child.wait_for_finished(10000ms));

    // Everything reported as flushed is there, in whole buffers, and identical to what was produced.
    Raw raw = read_raw_fif(path).value();
    MNE_COMPARE(raw.first_samp, 0);
    const auto samples = static_cast<std::uint64_t>(raw.last_samp) + 1;
    MNE_VERIFY2(samples >= flushed, std::format("{} < {}", samples, flushed));
    MNE_COMPARE(samples % 100, std::uint64_t(0));
    Eigen::MatrixXd data, times;
    MNE_VERIFY(raw.read_raw_segment(data, times));
    Recorded r;
    r.format = SampleFormat::Int16;
    r.files = {path};
    const std::size_t n = static_cast<std::size_t>(samples);
    std::vector<StreamEvent> events;
    for (std::uint64_t s = 0; s < samples; s += 50) {
        events.push_back({s + 10, 0, 1});
    }
    const std::vector<double> stim = stimColumn(events, 0, n);
    r.stored.resize(n * 5);
    for (std::size_t s = 0; s < n; ++s) {
        for (std::size_t c = 0; c < 4; ++c) {
            r.stored[s * 5 + c] = sampleValue(SampleFormat::Int16, s, c);
            if (data(static_cast<Eigen::Index>(c), static_cast<Eigen::Index>(s)) !=
                r.stored[s * 5 + c] * raw.cals(static_cast<Eigen::Index>(c))) {
                MNE_FAIL(std::format("sample {} channel {}", s, c));
            }
        }
        r.stored[s * 5 + 4] = stim[s];
        MNE_COMPARE(data(4, static_cast<Eigen::Index>(s)), stim[s]);
    }
    for (int c = 0; c < 4; ++c) {
        r.chNames.push_back(std::format("EEG {}", c + 1));
    }
    r.chNames.push_back(std::string("STI 101"));
    // The annotations are written on stop(), which the killed writer never reached.
    mne::JSONObject check = spec(r, path, 5);
    check[std::string("annotations")] = mne::JSONArray();
    check[std::string("device_info")] = mne::JSONObject{{std::string("serial"), std::string("test:42")}};
    const std::string result = checkWithMne(m_dir, check);
    MNE_VERIFY2(result == std::string("OK") || result.starts_with(std::string("SKIP")), result);
    if (result != std::string("OK")) {
        Log::warning("{}", result);
    }
}

//=============================================================================================================

void TestFIFFRecorder::reportsErrors()
{
    auto writer = StreamWriter::create(makeInfo(SampleFormat::Float32, SampleLayout::Interleaved, 2, false));
    MNE_VERIFY(writer);
    const std::string path = mne::utf8_from_path(m_dir.file_path("errors_raw.fif"));

    FIFFRecorderOptions options;
    options.splitBytes = 2147483649ULL;
    MNE_VERIFY(isError(FIFFRecorder::start(writer->stream(), path, options).error(), StreamErrorCode::InvalidParameter,
                       "splitBytes above 2 GiB"));
    options.splitBytes = 65536;
    MNE_VERIFY(isError(FIFFRecorder::start(writer->stream(), path, options).error(), StreamErrorCode::InvalidParameter,
                       "splitBytes smaller than the header and one buffer"));
    options = {};
    options.bufferSamples = std::size_t(1) << 30U;
    MNE_VERIFY(isError(FIFFRecorder::start(writer->stream(), path, options).error(), StreamErrorCode::InvalidParameter,
                       "bufferSamples too large for a FIFF tag"));

    // A directory where the file should be.
    MNE_COMPARE(FIFFRecorder::start(writer->stream(), mne::utf8_from_path(m_dir.path())).error().code(), StreamErrorCode::DeviceIo);
    MNE_VERIFY(isError(FIFFRecorder::start(SampleStream(), path).error(), StreamErrorCode::InvalidState,
                       "the stream has no description"));

    // Samples in GPU memory are not for the CPU to write to disk.
    const StreamInfo plain = makeInfo(SampleFormat::Float32, SampleLayout::Interleaved, 2, false);
    constexpr std::size_t kGpuSamples = 64;
    std::vector<std::byte> gpu(kGpuSamples * plain.frameBytes() + 4096);
    SampleStreamOptions onGpu;
    onGpu.lockMemory = false;
    const auto misalignment = reinterpret_cast<std::uintptr_t>(gpu.data()) % 4096;
    onGpu.external.data = gpu.data() + (misalignment == 0 ? 0 : 4096 - misalignment);
    onGpu.external.bytes = kGpuSamples * plain.frameBytes();
    onGpu.external.memory = {RingMemoryKind::Device, 0};
    auto gpuWriter = StreamWriter::create(plain, onGpu);
    MNE_VERIFY(gpuWriter);
    MNE_COMPARE(FIFFRecorder::start(gpuWriter->stream(), path).error().code(), StreamErrorCode::DeviceMemory);

    StreamInfo complex = makeInfo(SampleFormat::ComplexFloat32, SampleLayout::Interleaved, 2, false);
    auto complexWriter = StreamWriter::create(complex);
    MNE_VERIFY(complexWriter);
    MNE_COMPARE(FIFFRecorder::start(complexWriter->stream(), path).error().code(), StreamErrorCode::UnsupportedFormat);
    StreamInfo irregular = makeInfo(SampleFormat::Float32, SampleLayout::Interleaved, 2, false);
    irregular.sfreq = 0.0;
    auto irregularWriter = StreamWriter::create(irregular);
    MNE_VERIFY(irregularWriter);
    MNE_VERIFY(isError(FIFFRecorder::start(irregularWriter->stream(), path).error(), StreamErrorCode::UnsupportedFormat,
                       "FIFF raw data needs a sampling rate"));

    SampleStreamOptions oneReader;
    oneReader.maxReaders = 1;
    auto full = StreamWriter::create(makeInfo(SampleFormat::Float32, SampleLayout::Interleaved, 2, false), oneReader);
    MNE_VERIFY(full);
    auto taken = full->stream().reader(StreamReader::ReadMode::Lossless);
    MNE_VERIFY(taken);
    MNE_COMPARE(FIFFRecorder::start(full->stream(), path).error().code(), StreamErrorCode::TooManyReaders);

    // BIDS labels are alphanumeric, and root, subject and task are required.
    const std::filesystem::path root = m_dir.file_path("bad_bids");
    BIDSPath badRun(root, "01", "", "x");
    badRun.set_run("1-2");
    BIDSPath badAcquisition(root, "01", "", "x");
    badAcquisition.set_acquisition("a-b");
    for (const BIDSPath& bad : {BIDSPath({}, "01", "", "x"), BIDSPath(root, "", "", "x"), BIDSPath(root, "0_1", "", "x"),
                                BIDSPath(root, "01", "", ""), BIDSPath(root, "01", "a b", "x"), badRun, badAcquisition}) {
        MNE_VERIFY(isError(FIFFRecorder::start(writer->stream(), bad).error(), StreamErrorCode::InvalidParameter,
                           "BIDS needs a root, and alphanumeric subject and task labels"));
    }
    // The recorder numbers split parts itself.
    BIDSPath withSplit(root, "01", "", "x");
    withSplit.set_split("1");
    MNE_VERIFY(isError(FIFFRecorder::start(writer->stream(), withSplit).error(), StreamErrorCode::InvalidParameter,
                       "BIDS split parts are numbered by the recorder"));

    // A thread policy the system refuses fails start().
    options = {};
    options.thread.cpus = {100000};
    const StreamError refused = FIFFRecorder::start(writer->stream(), path, options).error();
    MNE_VERIFY(refused.code() == StreamErrorCode::InvalidParameter || refused.code() == StreamErrorCode::PlatformUnsupported);
}

//=============================================================================================================

void TestFIFFRecorder::reportsDiskFailure()
{
#if defined(_WIN32)
    MNE_SKIP("RLIMIT_FSIZE is POSIX");
#else
    // A file size limit makes the writes fail with EFBIG; stop() reports it.
    auto writer = StreamWriter::create(makeInfo(SampleFormat::Float64, SampleLayout::Interleaved, 8, false));
    MNE_VERIFY(writer);
    const std::string path = mne::utf8_from_path(m_dir.file_path("full_raw.fif"));
    FIFFRecorderOptions options;
    options.bufferSamples = 100;
    auto recorder = FIFFRecorder::start(writer->stream(), path, options);
    MNE_VERIFY(recorder);
    rlimit original{};
    MNE_COMPARE(getrlimit(RLIMIT_FSIZE, &original), 0);
    const auto previous = std::signal(SIGXFSZ, SIG_IGN);
    rlimit limited = original;
    limited.rlim_cur = 64 * 1024;
    MNE_COMPARE(setrlimit(RLIMIT_FSIZE, &limited), 0);
    for (std::uint64_t s = 0; s < 4000; s += 100) {
        MNE_VERIFY(produce(*writer, SampleFormat::Float64, s, 100));
    }
    writer->finish();
    const StreamError error = recorder->stop();
    MNE_COMPARE(setrlimit(RLIMIT_FSIZE, &original), 0);
    std::signal(SIGXFSZ, previous);
    MNE_COMPARE(error.code(), StreamErrorCode::DeviceIo);
    MNE_VERIFY(!recorder->isRecording());
    MNE_COMPARE(recorder->stop().code(), StreamErrorCode::DeviceIo);

    // What reached the disk is still readable.
    Raw raw = read_raw_fif(path).value();
    MNE_VERIFY(raw.last_samp >= 0);
#endif
}

//=============================================================================================================

void TestFIFFRecorder::reportsSidecarFailure()
{
#if defined(_WIN32)
    MNE_SKIP("directory permissions are POSIX");
#else
    if (geteuid() == 0) {
        MNE_SKIP("root ignores directory permissions");
    }
    // The data reach the open file; the BIDS sidecars that stop() writes next to it cannot be created.
    const std::string root = mne::utf8_from_path(m_dir.file_path("bids_readonly"));
    auto writer = StreamWriter::create(makeInfo(SampleFormat::Float32, SampleLayout::Interleaved, 2, false));
    MNE_VERIFY(writer);
    auto recorder = FIFFRecorder::start(writer->stream(), BIDSPath(path_from_utf8(root), "01", "", "rest"));
    MNE_VERIFY(recorder);
    MNE_VERIFY(produce(*writer, SampleFormat::Float32, 0, 100));
    writer->finish();
    const std::string megDir = root + std::string("/sub-01/meg");
    MNE_VERIFY(setPermissions(megDir, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec));
    const StreamError error = recorder->stop();
    MNE_VERIFY(setPermissions(megDir, std::filesystem::perms::owner_all));
    MNE_VERIFY(isError(error, StreamErrorCode::DeviceIo,
                       "cannot write the BIDS sidecars of " + recorder->files().front()));
#endif
}

//=============================================================================================================

void TestFIFFRecorder::lifeCycle()
{
    FIFFRecorder empty;
    MNE_VERIFY(!empty.isRecording());
    MNE_VERIFY(empty.stop().ok());
    MNE_VERIFY(empty.files().empty());
    MNE_COMPARE(empty.stats().samples, std::uint64_t(0));

    auto writer = StreamWriter::create(makeInfo(SampleFormat::Float32, SampleLayout::Interleaved, 2, false));
    MNE_VERIFY(writer);
    const std::string path = mne::utf8_from_path(m_dir.file_path("nested/dir/life_raw.fif"));
    auto started = FIFFRecorder::start(writer->stream(), path);
    MNE_VERIFY(started);
    FIFFRecorder recorder = std::move(*started);
    MNE_VERIFY(recorder.isRecording());
    MNE_COMPARE(recorder.files().size(), std::size_t(1));
    MNE_VERIFY(produce(*writer, SampleFormat::Float32, 0, 1500));

    // Moving onto a recording stops the old one; stop() records everything committed so far.
    FIFFRecorder other = std::move(recorder);
    MNE_VERIFY(!recorder.isRecording()); // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move): a moved-from recorder is empty
    MNE_VERIFY(other.stop().ok());
    MNE_VERIFY(other.stop().ok());
    MNE_VERIFY(!other.isRecording());
    MNE_COMPARE(other.stats().samples, std::uint64_t(1500));
    MNE_COMPARE(other.stats().buffers, std::uint64_t(2)); // 1 s default buffer
    auto second = FIFFRecorder::start(writer->stream(), mne::utf8_from_path(m_dir.file_path("second_raw.fif")));
    MNE_VERIFY(second);
    other = std::move(*second);
    MNE_VERIFY(other.isRecording());
    other = FIFFRecorder();
    Raw raw = read_raw_fif(path).value();
    MNE_COMPARE(raw.last_samp, 1499);
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    if (argc == 3 && std::strcmp(argv[1], "--record-child") == 0) {
        return recordChild(argv[2]);
    }
    using MneTestSuite = TestFIFFRecorder;
    return mne::test::run<TestFIFFRecorder>("TestFIFFRecorder", {MNE_TEST(convertsInfo), MNE_TEST(refusesInfoWithoutFiff), MNE_TEST_DATA(recordsNativeFormats), MNE_TEST(recordsLostSamplesAsSkips), MNE_TEST(splitsFiles), MNE_TEST(recordsBids), MNE_TEST(survivesSigkill), MNE_TEST(reportsErrors), MNE_TEST(reportsDiskFailure), MNE_TEST(reportsSidecarFailure), MNE_TEST(lifeCycle)}, argc, argv);
}
