//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stream_recorder.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    StreamRecorder: a reader thread that copies the ring, a writer thread that encodes and writes.
 *
 * The reader thread copies each view of the ring with relaxed atomic loads (the producer may overwrite it
 * meanwhile; release() then reports Overrun and the samples count as lost) into a chunk of native samples, and
 * hands full chunks to the writer thread; two chunks circulate. The writer thread decodes a chunk with
 * decode_part() into a channels x samples matrix, adds the stim channel, appends the matrix to the RawWriter
 * and passes the chunk's events, lost ranges and pending text annotations to it as annotations.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "stream_recorder.h"

#include "stream_info_conversion.h"
#include <mne/acq/sample_convert.h>
#include <mne/acq/stream_reader.h>
#include <mne/acq/stream_timebase.h>
#include <mne/base/string_utils.h>
#include <mne/core/annotations.h>
#include <mne/core/constants.h>
#include <mne/io/bids/bids_event.h>
#include <mne/io/bids/bids_path.h>
#include <mne/io/bids/bids_raw_data.h>
#include <mne/io/raw_writer.h>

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
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <mutex>
#include <sstream>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL
//=============================================================================================================

namespace
{

constexpr std::size_t kChunks = 2; // double buffering: one filled while the other is written
constexpr const char* kStimName = "STI 101";
constexpr const char* kSkipDescription = "BAD_ACQ_SKIP";

/** memcpy for memory another thread may be writing: byte-wise relaxed atomic loads, word-wise where aligned. */
void racy_copy(std::byte* dst, const std::byte* src, std::size_t bytes)
{
    auto* from = const_cast<std::byte*>(src); // atomic_ref<const T> is C++26; the loads never write
    std::size_t i = 0;
    for (; i < bytes && reinterpret_cast<std::uintptr_t>(from + i) % alignof(std::uint64_t) != 0; ++i) {
        dst[i] = std::atomic_ref<std::byte>(from[i]).load(std::memory_order_relaxed);
    }
    for (; i + sizeof(std::uint64_t) <= bytes; i += sizeof(std::uint64_t)) {
        const std::uint64_t word =
            std::atomic_ref<std::uint64_t>(*reinterpret_cast<std::uint64_t*>(from + i)).load(std::memory_order_relaxed);
        std::memcpy(dst + i, &word, sizeof(word));
    }
    for (; i < bytes; ++i) {
        dst[i] = std::atomic_ref<std::byte>(from[i]).load(std::memory_order_relaxed);
    }
}

std::string lock_name(ClockLockState lock)
{
    switch (lock) {
        case ClockLockState::Free:
            return "Free";
        case ClockLockState::Declared:
            return "Declared";
        case ClockLockState::FrequencyLocked:
            return "FrequencyLocked";
        case ClockLockState::PhaseLocked:
            return "PhaseLocked";
    }
    return "Free";
}

std::string clock_source_name(ClockSource source)
{
    switch (source) {
        case ClockSource::Nominal:
            return "Nominal";
        case ClockSource::Host:
            return "Host";
        case ClockSource::Device:
            return "Device";
        case ClockSource::Lsl:
            return "Lsl";
        case ClockSource::External:
            return "External";
    }
    return "Nominal";
}

bool is_label(const std::string& value)
{
    return !value.empty() && BIDSPath::is_valid_entity_value(value);
}

/** The StreamError of a writer's Error: Io as DeviceIo, InvalidArgument as InvalidParameter, else UnsupportedFormat. */
StreamError stream_error(const Error& error)
{
    switch (error.code) {
        case ErrorCode::Io:
            return StreamError(StreamErrorCode::DeviceIo, error.what());
        case ErrorCode::InvalidArgument:
            return StreamError(StreamErrorCode::InvalidParameter, error.what());
        default:
            return StreamError(StreamErrorCode::UnsupportedFormat, error.what());
    }
}

/** Stored type that keeps every sample of @p format. */
RawSampleType native_type(SampleFormat format)
{
    switch (format) {
        case SampleFormat::Int16:
            return RawSampleType::Int16;
        case SampleFormat::Int24Packed:
        case SampleFormat::Int32:
            return RawSampleType::Int32;
        case SampleFormat::Float32:
            return RawSampleType::Float32;
        default:
            return RawSampleType::Float64;
    }
}

/** A run of a chunk: native samples copied from the ring (interleaved or planar), or zeros for lost samples. */
struct Run
{
    std::size_t samples = 0;
    std::size_t offset = 0; // bytes into Chunk::bytes
    bool zeros = false;
    bool planar = false;
};

struct ChunkEvent
{
    StreamEvent event;
    std::size_t at = 0; // chunk frame from which the stim channel carries the code
};

struct Skip
{
    std::uint64_t first = 0;
    std::uint64_t count = 0;
};

/** Samples copied by the reader thread for the writer thread. */
struct Chunk
{
    std::vector<std::byte> bytes;
    std::size_t used = 0;
    std::uint64_t first = 0;
    std::size_t samples = 0;
    std::vector<Run> runs;
    std::vector<ChunkEvent> events;
    std::vector<Skip> skips;

    void clear()
    {
        used = 0;
        samples = 0;
        runs.clear();
        events.clear();
        skips.clear();
    }
};

} // namespace

//=============================================================================================================
// DEFINE PRIVATE IMPLEMENTATION
//=============================================================================================================

struct StreamRecorder::Impl
{
    // Fixed at start.
    SampleStream stream;
    StreamReader reader;
    StreamRecorderOptions options;
    std::unique_ptr<RawWriter> writer;
    // Only the BIDS overload references the sidecar writer, so static file-only clients can drop it.
    std::function<StreamError(Impl&)> writeSidecars;
    Info fileInfo;
    std::shared_ptr<const StreamInfo> info;
    ClockModel clock;
    std::filesystem::path firstPath;
    bool physical = false;
    bool doublePrecision = false;
    bool siBlocks = false; // blocks in SI units (formats that store physical values), else raw values with the Info's calibrations
    bool addStim = false;
    std::size_t channels = 0;
    std::size_t outChannels = 0;
    std::size_t sampleBytes = 0;
    std::size_t bufferSamples = 0;
    std::uint64_t firstSample = 0;
    std::uint64_t origin = 0;       // stream samples removed when rebasing a late start
    std::uint64_t replayOffset = 0; // original samples preceding stream zero, only on the file axis
    double sfreq = 0.0;
    std::vector<double> scales;
    std::vector<double> offsets;
    std::vector<std::uint8_t> digital;

    // Writer thread.
    std::thread writerThread;
    Eigen::MatrixXf carrierFloat;
    Eigen::MatrixXd carrierDouble;
    std::int32_t stimCode = 0;
    std::uint64_t stimEnd = 0;
    std::optional<Skip> pendingSkip;

    // Reader thread.
    std::thread readerThread;

    // Shared.
    std::mutex mutex;
    std::condition_variable queued;   // a chunk for the writer, or the end
    std::condition_variable returned; // a chunk is free again
    std::deque<std::unique_ptr<Chunk>> queue;
    std::vector<std::unique_ptr<Chunk>> pool;
    std::size_t allocated = 0;
    bool readerDone = false;
    std::vector<std::filesystem::path> paths;
    StreamError error;
    std::atomic<bool> stopRequested{false};
    std::atomic<std::uint64_t> stopAt{0};
    std::atomic<bool> failed{false};
    std::atomic<bool> recording{false};
    bool stopped = false;

    mutable std::mutex notesMutex; // annotate() and addEvent() on any thread, events on the writer thread
    struct Pause
    {
        std::uint64_t first;
        std::uint64_t end = UINT64_MAX;
    };
    std::deque<Pause> pauses;            // protected by notesMutex; discarded as the writer catches up
    std::vector<RecorderEvent> recorded; // events and text annotations, in recording order
    std::vector<RecorderEvent> pending;  // annotate() and addEvent() not yet passed to the writer
    bool annotationsWritten = false;     // the writer has finished: later notes would not reach the file

    std::atomic<std::uint64_t> statSamples{0};
    std::atomic<std::uint64_t> statLost{0};
    std::atomic<std::uint64_t> statEvents{0};
    std::atomic<std::uint64_t> statBlocks{0};
    std::atomic<std::uint64_t> statBytes{0};
    std::atomic<std::size_t> statFiles{0};
    std::atomic<bool> statDirect{false};

    //=========================================================================================================

    void fail(const StreamError& e)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (error.ok()) {
            error = e;
        }
        failed.store(true, std::memory_order_release);
        returned.notify_all();
    }

    std::string label(std::int32_t code) const
    {
        const auto index = static_cast<std::size_t>(code);
        return code >= 0 && index < info->eventLabels.size() && !info->eventLabels[index].empty() ? info->eventLabels[index]
                                                                                                  : std::to_string(code);
    }

    std::uint64_t fileSample(std::uint64_t sample) const
    {
        return std::max(sample, origin) - origin + replayOffset;
    }

    Annotation annotation(std::uint64_t sample, std::uint64_t duration, std::string description) const
    {
        Annotation a;
        a.onset = static_cast<double>(fileSample(sample)) / sfreq;
        a.duration = static_cast<double>(duration) / sfreq;
        a.description = std::move(description);
        return a;
    }

    //=========================================================================================================
    // Reader thread.

    std::unique_ptr<Chunk> takeChunk()
    {
        std::unique_lock<std::mutex> lock(mutex);
        returned.wait(lock, [&] { return !pool.empty() || allocated < kChunks || failed.load(); });
        if (failed.load()) {
            return nullptr;
        }
        std::unique_ptr<Chunk> chunk;
        if (!pool.empty()) {
            chunk = std::move(pool.back());
            pool.pop_back();
        } else {
            ++allocated;
            lock.unlock();
            chunk = std::make_unique<Chunk>();
            chunk->bytes.resize(bufferSamples * channels * sampleBytes); // no allocation while recording
            chunk->runs.reserve(64);
            chunk->events.reserve(64);
        }
        chunk->clear();
        return chunk;
    }

    void submit(std::unique_ptr<Chunk> chunk)
    {
        std::lock_guard<std::mutex> lock(mutex);
        queue.push_back(std::move(chunk));
        queued.notify_one();
    }

    /** Copies @p part of the ring into @p chunk as a run, interleaved frames or planar rows as in the ring. */
    void copyPart(Chunk& chunk, const SampleBlockReadPart& part) const
    {
        Run run;
        run.samples = part.samples;
        run.offset = chunk.used;
        const std::size_t bytes = part.samples * channels * sampleBytes;
        std::byte* out = chunk.bytes.data() + chunk.used;
        if (part.sampleStride == static_cast<std::ptrdiff_t>(channels * sampleBytes)) {
            racy_copy(out, part.data, bytes); // interleaved: one block of frames
        } else {
            run.planar = true;
            const std::size_t rowBytes = part.samples * sampleBytes;
            for (std::size_t c = 0; c < channels; ++c) {
                racy_copy(out + c * rowBytes, part.at(c, 0), rowBytes);
            }
        }
        chunk.used += bytes;
        chunk.runs.push_back(run);
    }

    void readerLoop()
    {
        std::uint64_t position = firstSample; // next stream sample to record
        std::unique_ptr<Chunk> chunk;

        const auto ensure = [&]() -> bool {
            if (!chunk) {
                chunk = takeChunk();
                if (!chunk) {
                    return false;
                }
                chunk->first = position;
            }
            return true;
        };
        const auto full = [&] {
            if (chunk->samples == bufferSamples) {
                submit(std::move(chunk));
            }
        };
        const auto zeros = [&](std::size_t count) -> bool {
            while (count > 0) {
                if (!ensure()) {
                    return false;
                }
                const std::size_t n = std::min(count, bufferSamples - chunk->samples);
                if (!chunk->runs.empty() && chunk->runs.back().zeros) {
                    chunk->runs.back().samples += n;
                } else {
                    chunk->runs.push_back({n, chunk->used, true, false});
                }
                chunk->samples += n;
                position += n;
                count -= n;
                full();
            }
            return true;
        };
        const auto skip = [&](std::uint64_t first, std::uint64_t count) {
            chunk->skips.push_back({first, count});
            statLost.fetch_add(count, std::memory_order_relaxed);
        };

        while (!failed.load(std::memory_order_acquire)) {
            if (stopRequested.load(std::memory_order_acquire) && position >= stopAt.load(std::memory_order_acquire)) {
                break;
            }
            // A view never spans two chunks, so an overrun can be zeroed in place.
            const std::size_t room = chunk ? bufferSamples - chunk->samples : bufferSamples;
            auto lease = reader.lease(1, std::chrono::milliseconds(20), room);
            if (!lease) {
                const StreamErrorCode code = lease.error().code();
                if (code == StreamErrorCode::Timeout || code == StreamErrorCode::DeviceStopped) {
                    continue;
                }
                if (code != StreamErrorCode::EndOfStream) {
                    fail(lease.error());
                }
                break;
            }
            const SampleBlock& view = **lease;
            if (view.lost() > 0) {
                if (!ensure()) {
                    break;
                }
                skip(position, view.lost());
                if (!zeros(static_cast<std::size_t>(view.lost()))) {
                    break;
                }
            }
            const std::size_t frames = view.sampleCount();
            if (chunk && bufferSamples - chunk->samples < frames) {
                // The zeros of a loss took the room the view was acquired for.
                submit(std::move(chunk));
            }
            if (!ensure()) {
                break;
            }
            const std::uint64_t viewFirst = view.firstSample();
            const std::size_t viewAt = chunk->samples;
            const std::size_t firstRun = chunk->runs.size();
            for (std::size_t p = 0; p < view.partCount(); ++p) {
                copyPart(*chunk, view.part(p));
            }
            if (options.streamEvents) {
                for (std::size_t i = 0; i < view.events().size(); ++i) {
                    const StreamEvent& e = view.events()[i];
                    const std::size_t onset = static_cast<std::size_t>(std::clamp(e.sample, viewFirst, viewFirst + frames) - viewFirst);
                    chunk->events.push_back({e, viewAt + onset});
                    statEvents.fetch_add(1, std::memory_order_relaxed);
                }
            }
            if (lease->release() == StreamErrorCode::Overrun) {
                // The producer overwrote the view while it was copied: store it as lost.
                for (std::size_t r = firstRun; r < chunk->runs.size(); ++r) {
                    chunk->runs[r].zeros = true;
                }
                skip(viewFirst, frames);
            }
            chunk->samples += frames;
            position += frames;
            full();
        }
        if (chunk && chunk->samples > 0 && !failed.load()) {
            submit(std::move(chunk));
        } else if (chunk && (!chunk->events.empty() || !chunk->skips.empty()) && !failed.load()) {
            submit(std::move(chunk)); // events after the last sample
        } else if (chunk) {
            std::lock_guard<std::mutex> lock(mutex);
            pool.push_back(std::move(chunk));
        }
        std::lock_guard<std::mutex> lock(mutex);
        readerDone = true;
        queued.notify_one();
    }

    //=========================================================================================================
    // Writer thread.

    /** Decodes the runs of @p chunk into the columns of @p carrier (rows: the stream's channels, then the stim channel). */
    template<typename T>
    void decodeChunk(Chunk& chunk, Eigen::Matrix<T, Eigen::Dynamic, Eigen::Dynamic>& carrier)
    {
        const SampleScaling scaling = physical || siBlocks ? SampleScaling::Physical : SampleScaling::Raw;
        std::size_t column = 0;
        for (const Run& run : chunk.runs) {
            if (run.zeros) {
                carrier.middleCols(static_cast<Eigen::Index>(column), static_cast<Eigen::Index>(run.samples)).setZero();
            } else {
                SampleBlockReadPart part;
                part.data = chunk.bytes.data() + run.offset;
                part.samples = run.samples;
                if (run.planar) {
                    part.sampleStride = static_cast<std::ptrdiff_t>(sampleBytes);
                    part.channelStride = static_cast<std::ptrdiff_t>(run.samples * sampleBytes);
                } else {
                    part.sampleStride = static_cast<std::ptrdiff_t>(channels * sampleBytes);
                    part.channelStride = static_cast<std::ptrdiff_t>(sampleBytes);
                }
                StridedMatrixRef<T> out;
                out.data = carrier.data() + column * outChannels;
                out.rows = channels;
                out.cols = run.samples;
                out.rowStride = 1;
                out.colStride = static_cast<std::ptrdiff_t>(outChannels);
                if constexpr (std::is_same_v<T, double>) {
                    static_cast<void>(decode_part(part, info->format, scales, offsets, physical || siBlocks ? std::span<const std::uint8_t>(digital) : std::span<const std::uint8_t>(), out, scaling));
                } else {
                    static_cast<void>(decode_part(part, info->format, scales, offsets, out, scaling)); // raw int16, int24 and float32
                }
            }
            column += run.samples;
        }
        if (addStim) {
            auto stim = carrier.row(static_cast<Eigen::Index>(channels));
            std::size_t next = 0;
            for (const ChunkEvent& e : chunk.events) {
                for (; next < std::min(e.at, chunk.samples); ++next) {
                    stim(static_cast<Eigen::Index>(next)) = chunk.first + next < stimEnd ? static_cast<T>(stimCode) : T(0);
                }
                stimCode = e.event.code;
                stimEnd = e.event.sample + std::max<std::uint32_t>(e.event.duration, 1U);
            }
            for (; next < chunk.samples; ++next) {
                stim(static_cast<Eigen::Index>(next)) = chunk.first + next < stimEnd ? static_cast<T>(stimCode) : T(0);
            }
            column = 0;
            for (const Run& run : chunk.runs) {
                if (run.zeros) {
                    stim.segment(static_cast<Eigen::Index>(column), static_cast<Eigen::Index>(run.samples)).setZero();
                }
                column += run.samples;
            }
        }
        // The control path takes the same lock before reading the committed position. A pause therefore
        // cannot begin inside an already encoded chunk, even when the producer runs ahead of the writer.
        const std::lock_guard lock(notesMutex);
        const auto end = chunk.first + chunk.samples;
        while (!pauses.empty() && pauses.front().first < end) {
            const Pause& pause = pauses.front();
            const auto first = std::max(chunk.first, pause.first);
            const auto last = std::min(end, pause.end);
            if (first < last) {
                carrier.middleCols(static_cast<Eigen::Index>(first - chunk.first), static_cast<Eigen::Index>(last - first)).setZero();
                chunk.skips.push_back({first, last - first});
            }
            if (pause.end > end) {
                break;
            }
            pauses.pop_front();
        }
        std::ranges::sort(chunk.skips, {}, &Skip::first);
    }

    /** The annotations of @p chunk: its events, its lost ranges once they end, and the pending notes. */
    std::vector<Annotation> annotations(const Chunk* chunk, bool last)
    {
        std::vector<Annotation> list;
        std::vector<RecorderEvent> notes;
        {
            std::lock_guard<std::mutex> lock(notesMutex);
            if (chunk) {
                for (const ChunkEvent& e : chunk->events) {
                    recorded.push_back({e.event.sample, e.event.duration, e.event.code, label(e.event.code), false});
                    list.push_back(annotation(e.event.sample, e.event.duration, recorded.back().description));
                }
            }
            notes.swap(pending);
            recorded.insert(recorded.end(), notes.begin(), notes.end());
            if (last) {
                annotationsWritten = true;
            }
        }
        for (const RecorderEvent& n : notes) {
            list.push_back(annotation(n.sample, n.duration, n.description));
        }
        if (chunk) {
            for (const Skip& s : chunk->skips) {
                if (pendingSkip && pendingSkip->first + pendingSkip->count >= s.first) {
                    pendingSkip->count = std::max(pendingSkip->count, s.first + s.count - pendingSkip->first);
                    continue;
                }
                if (pendingSkip) {
                    list.push_back(annotation(pendingSkip->first, pendingSkip->count, kSkipDescription));
                }
                pendingSkip = s;
            }
        }
        // A lost range ends where a recorded sample follows it.
        const std::uint64_t end = chunk ? chunk->first + chunk->samples : 0;
        if (pendingSkip && (last || pendingSkip->first + pendingSkip->count < end)) {
            list.push_back(annotation(pendingSkip->first, pendingSkip->count, kSkipDescription));
            pendingSkip.reset();
        }
        return list;
    }

    StreamError process(Chunk& chunk)
    {
        if (chunk.samples > 0) {
            RawBlockView block;
            if (doublePrecision) {
                decodeChunk(chunk, carrierDouble);
                block = RawBlockView(carrierDouble.data(), static_cast<Eigen::Index>(outChannels), static_cast<Eigen::Index>(chunk.samples), 1,
                                     static_cast<Eigen::Index>(outChannels), siBlocks ? RawBlockUnits::Physical : RawBlockUnits::Stored);
            } else {
                decodeChunk(chunk, carrierFloat);
                block = RawBlockView(carrierFloat.data(), static_cast<Eigen::Index>(outChannels), static_cast<Eigen::Index>(chunk.samples), 1,
                                     static_cast<Eigen::Index>(outChannels));
            }
            if (clock.sfreq > 0.0) {
                block = block.with_time(static_cast<double>(clock.physicalNs(chunk.first)) * 1e-9);
            }
            if (auto e = writer->append(0, block); !e) {
                return stream_error(e.error());
            }
            statSamples.fetch_add(chunk.samples, std::memory_order_relaxed);
            statBlocks.fetch_add(1, std::memory_order_relaxed);
        }
        const std::vector<Annotation> list = annotations(&chunk, false);
        if (auto e = writer->annotate(list); !e) {
            return stream_error(e.error());
        }
        updateFiles();
        return {};
    }

    void updateFiles()
    {
        const RawWriterStatus status = writer->status();
        statBytes.store(status.bytes, std::memory_order_relaxed);
        statDirect.store(status.directIo, std::memory_order_relaxed);
        std::vector<std::filesystem::path> files = writer->files();
        std::lock_guard<std::mutex> lock(mutex);
        paths = std::move(files);
        statFiles.store(paths.size(), std::memory_order_relaxed);
    }

    StreamError finishFile()
    {
        if (auto e = writer->annotate(annotations(nullptr, true)); !e) {
            return stream_error(e.error());
        }
        auto finished = writer->finish();
        updateFiles();
        if (!finished) {
            return stream_error(finished.error());
        }
        return {};
    }

    void writerLoop()
    {
        for (;;) {
            std::unique_ptr<Chunk> chunk;
            {
                std::unique_lock<std::mutex> lock(mutex);
                queued.wait(lock, [&] { return !queue.empty() || readerDone; });
                if (queue.empty()) {
                    break;
                }
                chunk = std::move(queue.front());
                queue.pop_front();
            }
            if (!failed.load(std::memory_order_acquire)) {
                if (StreamError e = process(*chunk); !e.ok()) {
                    fail(e);
                }
            }
            std::lock_guard<std::mutex> lock(mutex);
            pool.push_back(std::move(chunk));
            returned.notify_one();
        }
        if (!options.closeAtEndOfStream) {
            // The stream has ended; the file stays open for annotations until stop().
            std::unique_lock<std::mutex> lock(mutex);
            queued.wait(lock, [&] { return stopRequested.load(std::memory_order_acquire) || failed.load(std::memory_order_acquire); });
        }
        if (!failed.load(std::memory_order_acquire)) {
            if (StreamError e = finishFile(); !e.ok()) {
                fail(e);
            }
        } else {
            std::lock_guard<std::mutex> lock(notesMutex);
            annotationsWritten = true;
        }
        recording.store(false, std::memory_order_release);
    }

    //=========================================================================================================
    // BIDS sidecars (stop()).

    StreamError writeBidsSidecars(const BIDSPath& bids)
    {
        BIDSRawData data;
        data.raw.info = fileInfo;
        data.raw.first_samp = static_cast<std::int32_t>(fileSample(firstSample));
        data.raw.last_samp = static_cast<std::int32_t>(fileSample(firstSample) + statSamples.load() - 1);
        if (bids.extension() != ".fif" && data.raw.first_samp != 0) {
            // These files start at sample zero. scans.tsv must date them as their headers do, not at device start.
            const std::chrono::sys_time<std::chrono::microseconds> zero{std::chrono::seconds(fileInfo.meas_date[0]) + std::chrono::microseconds(fileInfo.meas_date[1])};
            data.raw.info.set_meas_date(zero + std::chrono::microseconds(std::llround(data.raw.first_samp * 1e6 / fileInfo.sfreq)));
            data.raw.last_samp -= data.raw.first_samp;
            data.raw.first_samp = 0;
        }
        data.recordingType = "continuous";
        data.manufacturerModelName = options.device.device;
        std::lock_guard<std::mutex> lock(notesMutex);
        for (const RecorderEvent& e : recorded) {
            BIDSEvent event;
            event.sample = static_cast<int>(std::max(e.sample, firstSample) - firstSample);
            event.onset = static_cast<float>(static_cast<double>(event.sample) / sfreq);
            event.duration = static_cast<float>(static_cast<double>(e.duration) / sfreq);
            if (e.text) {
                event.trialType = e.description;
            } else {
                event.value = e.code;
                const auto code = static_cast<std::size_t>(e.code);
                event.trialType = e.code >= 0 && code < info->eventLabels.size() && !info->eventLabels[code].empty() ? info->eventLabels[code] : std::string("n/a");
            }
            data.events.push_back(std::move(event));
        }
        BIDSRawData::WriteOptions write;
        write.overwrite = true;
        write.copyData = false;
        write.datasetName = options.datasetName;
        if (data.write(bids, {}, write).root().empty()) {
            return StreamError(StreamErrorCode::DeviceIo, "cannot write the BIDS sidecars of " + utf8_from_path(firstPath));
        }
        return {};
    }

    //=========================================================================================================

    StreamError begin(const SampleStream& source, const std::filesystem::path& path)
    {
        stream = source;
        info = source.info();
        if (!info) {
            return StreamError(StreamErrorCode::InvalidState, "the stream has no description");
        }
        if (source.memory().kind == RingMemoryKind::Device) {
            return StreamErrorCode::DeviceMemory;
        }
        auto converted = to_info(*info);
        if (!converted) {
            return converted.error();
        }
        fileInfo = *converted;
        if (options.dig) {
            fileInfo.dig = *options.dig;
        }
        if (options.devHeadT) {
            fileInfo.dev_head_t = *options.devHeadT;
        }
        sfreq = info->sfreq;
        channels = info->channelCount();
        sampleBytes = bytes_per_sample(info->format);
        physical = std::any_of(info->channels.begin(), info->channels.end(),
                               [](const StreamChannelInfo& c) { return c.offset != 0.0 || c.digitalBits != 0; });
        // Formats that keep the stream's own type get its raw values (bit-exact) with the calibrations of the Info.
        // The others get physical values in SI units, raw * scale + offset times the power of ten in double precision.
        siBlocks = !writer->capabilities().anySampleType;
        doublePrecision = physical || siBlocks || info->format == SampleFormat::Int32 || info->format == SampleFormat::Float64;
        for (const StreamChannelInfo& c : info->channels) {
            const double unit = siBlocks ? std::pow(10.0, c.unitExponent) : 1.0;
            scales.push_back(c.scale * unit);
            offsets.push_back(c.offset * unit);
            digital.push_back(c.digitalBits);
        }
        if (physical) {
            for (std::size_t c = 0; c < fileInfo.chs.size(); ++c) {
                fileInfo.chs[c].cal = static_cast<float>(std::pow(10.0, info->channels[c].unitExponent));
                fileInfo.chs[c].range = 1.0f;
                fileInfo.chs[c].unit_mul = FIFF_UNITM_NONE;
            }
        }
        addStim = options.stimChannel && std::none_of(info->channels.begin(), info->channels.end(), [](const StreamChannelInfo& c) {
                      return c.kind == StreamChannelKind::Stim;
                  });
        if (addStim) {
            ChannelInfo stim;
            stim.ch_name = kStimName;
            stim.kind = FIFFV_STIM_CH;
            stim.unit = FIFF_UNIT_NONE;
            stim.unit_mul = FIFF_UNITM_NONE;
            stim.cal = 1.0f;
            stim.range = 1.0f;
            stim.scanNo = static_cast<std::int32_t>(channels + 1);
            stim.logNo = stim.scanNo;
            stim.chpos.coil_type = FIFFV_COIL_NONE;
            stim.coord_frame = FIFFV_COORD_UNKNOWN;
            fileInfo.chs.push_back(stim);
            fileInfo.ch_names.push_back(stim.ch_name);
        }
        fileInfo.nchan = static_cast<std::int32_t>(fileInfo.chs.size());
        outChannels = channels + (addStim ? 1U : 0U);
        bufferSamples = options.bufferSamples > 0 ? options.bufferSamples
                                                  : std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(sfreq)));

        auto attached = source.reader(StreamReader::ReadMode::Lossless);
        if (!attached) {
            return attached.error();
        }
        reader = std::move(*attached);
        firstSample = reader.stats().position;

        // Measurement date: UTC of stream sample 0; FIFF positions are int32, so a later start is rebased.
        clock = source.clock();
        const auto systemNow = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const auto steadyNow = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const std::int64_t utcOffset = clock.utcOffsetNs != 0 ? clock.utcOffsetNs : systemNow - steadyNow;
        // A fresh ring only declares its rate. Its zero anchor is not a reading of steady_clock at boot.
        const bool anchored = clock.sfreq > 0.0 && (clock.anchorHostNs != 0 || clock.utcOffsetNs != 0);
        std::int64_t utcSample0 = anchored ? clock.physicalNs(0) + utcOffset
                                           : systemNow - std::llround(static_cast<double>(firstSample) * 1e9 / (sfreq > 0.0 ? sfreq : 1.0));
        // Replay clocks pace delivery, not measurement. Keep event mapping on the live clock and translate
        // only when writing samples and annotations, using the measurement date carried by the FIFF extension.
        if (info->replayFirstSample) {
            if (*info->replayFirstSample < 0) {
                return StreamError(StreamErrorCode::InvalidParameter, "negative replay first sample");
            }
            replayOffset = static_cast<std::uint64_t>(*info->replayFirstSample);
            if (fileInfo.meas_date[0] != -1) {
                utcSample0 = static_cast<std::int64_t>(fileInfo.meas_date[0]) * 1000000000 + static_cast<std::int64_t>(fileInfo.meas_date[1]) * 1000;
            } else if (sfreq > 0.0) {
                utcSample0 -= std::llround(static_cast<double>(replayOffset) * 1e9 / sfreq);
            }
        }
        if (firstSample > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()) - replayOffset) {
            utcSample0 += std::llround(static_cast<double>(fileSample(firstSample)) * 1e9 / sfreq);
            origin = firstSample;
            replayOffset = 0;
        }
        const std::int64_t seconds = utcSample0 >= 0 ? utcSample0 / 1000000000 : (utcSample0 - 999999999) / 1000000000;
        fileInfo.meas_date[0] = static_cast<std::int32_t>(seconds);
        fileInfo.meas_date[1] = static_cast<std::int32_t>((utcSample0 - seconds * 1000000000) / 1000);

        fileInfo.device_info.type = options.device.backend;
        fileInfo.device_info.model = options.device.device;
        fileInfo.device_info.serial = info->sourceId;
        const StreamTimebase timebase = source.timebase();
        std::ostringstream provenance;
        provenance << "mne_acq stream=" << info->name << " uri=" << options.device.uri << " first_sample=" << firstSample
                   << " clock_domain=" << info->clockDomain << " domain=" << timebase.domain << " lock=" << lock_name(timebase.lock)
                   << " ticks_per_second=" << timebase.ticksPerSecond << " ticks_per_sample=" << timebase.ticksPerSample
                   << " sample_alignment=" << timebase.sampleAlignment << " origin_tick=" << timebase.originTick
                   << " origin_uncertainty_ticks=" << timebase.originUncertaintyTicks << " clock_source=" << clock_source_name(clock.source)
                   << " rate_correction=" << clock.rateCorrection << " clock_uncertainty_ns=" << clock.uncertaintyNs
                   << " pipeline_delay_ns=" << clock.pipelineDelayNs;
        const std::string text = provenance.str();
        fileInfo.description = fileInfo.description.empty() ? text : fileInfo.description + "; " + text;

        RawWriterOptions write;
        write.firstSample = static_cast<std::int64_t>(fileSample(firstSample));
        // The stream's own type where the format stores it as is, else the format's default.
        const RawSampleType own = physical ? RawSampleType::Float64 : native_type(info->format);
        write.sampleType = options.sampleType.value_or(writer->capabilities().anySampleType ? own : RawWriterOptions().sampleType);
        write.resolution = options.resolution;
        write.bufferSamples = bufferSamples;
        write.splitBytes = options.splitBytes;
        write.bidsSplitNames = static_cast<bool>(writeSidecars);
        write.directIo = options.directIo;
        write.durable = options.durable;
        write.physicalRange.reserve(outChannels);
        for (std::size_t c = 0; c < channels; ++c) {
            const StreamChannelInfo& ch = info->channels[c];
            const double cal = static_cast<double>(fileInfo.chs[c].cal) * static_cast<double>(fileInfo.chs[c].range);
            double low = ch.rangeMin;
            double high = ch.rangeMax;
            if (std::isnan(low) || std::isnan(high)) {
                // The full scale of an integer stream; unknown (NaN) for a float stream, which the format then
                // gives its default range.
                double fullScale = 0.0;
                switch (physical ? SampleFormat::Float64 : info->format) {
                    case SampleFormat::Int16:
                        fullScale = 32768.0;
                        break;
                    case SampleFormat::Int24Packed:
                        fullScale = 8388608.0;
                        break;
                    case SampleFormat::Int32:
                        fullScale = 2147483648.0;
                        break;
                    default:
                        break;
                }
                if (fullScale > 0.0) {
                    low = -fullScale * cal;
                    high = (fullScale - 1.0) * cal;
                }
            } else {
                // StreamChannelInfo ranges are in the channel's units with its power of ten.
                const double unit = std::pow(10.0, ch.unitExponent);
                low *= unit;
                high *= unit;
            }
            write.physicalRange.emplace_back(low, high);
        }
        if (addStim) {
            write.physicalRange.emplace_back(std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN());
        }
        if (doublePrecision) {
            carrierDouble.resize(static_cast<Eigen::Index>(outChannels), static_cast<Eigen::Index>(bufferSamples));
        } else {
            carrierFloat.resize(static_cast<Eigen::Index>(outChannels), static_cast<Eigen::Index>(bufferSamples));
        }

        firstPath = path;
        // The header is on disk before start() returns, so a bad path fails here.
        if (auto e = writer->begin(path, fileInfo, write); !e) {
            return stream_error(e.error());
        }
        updateFiles();
        recording.store(true, std::memory_order_release);
        writerThread = std::thread([this] { writerLoop(); });
        auto started = start_thread(options.thread, [this] { readerLoop(); });
        if (!started) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                readerDone = true;
                stopRequested.store(true, std::memory_order_release);
                queued.notify_one();
            }
            writerThread.join();
            stopped = true;
            return started.error();
        }
        readerThread = std::move(*started);
        return {};
    }

    StreamError finish()
    {
        if (stopped) {
            std::lock_guard<std::mutex> lock(mutex);
            return error;
        }
        stopped = true;
        stopAt.store(stream.stats().committed, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopRequested.store(true, std::memory_order_release);
            queued.notify_all();
        }
        readerThread.join();
        writerThread.join();
        recording.store(false, std::memory_order_release);
        if (writeSidecars && !failed.load()) {
            if (StreamError e = writeSidecars(*this); !e.ok()) {
                fail(e);
            }
        }
        std::lock_guard<std::mutex> lock(mutex);
        return error;
    }
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

StreamExpected<StreamRecorder> StreamRecorder::start(const SampleStream& stream, const std::filesystem::path& path,
                                                     const StreamRecorderOptions& options)
{
    auto writer = make_raw_writer(path);
    if (!writer) {
        return StreamError(StreamErrorCode::UnsupportedFormat, writer.error().what());
    }
    return start(stream, std::move(*writer), path, options);
}

//=============================================================================================================

StreamExpected<StreamRecorder> StreamRecorder::start(const SampleStream& stream, std::unique_ptr<RawWriter> writer,
                                                     const std::filesystem::path& path, const StreamRecorderOptions& options)
{
    if (!writer) {
        return StreamError(StreamErrorCode::InvalidParameter, "no writer");
    }
    auto impl = std::make_unique<Impl>();
    impl->options = options;
    impl->writer = std::move(writer);
    if (StreamError e = impl->begin(stream, path); !e.ok()) {
        return e;
    }
    return StreamRecorder(std::move(impl));
}

//=============================================================================================================

StreamExpected<StreamRecorder> StreamRecorder::start(const SampleStream& stream, const BIDSPath& bids, const StreamRecorderOptions& options)
{
    const auto optionalLabel = [](const std::string& value) {
        return value.empty() || is_label(value);
    };
    if (bids.root().empty() || !is_label(bids.subject()) || !is_label(bids.task()) || !optionalLabel(bids.session()) ||
        !optionalLabel(bids.run()) || !optionalLabel(bids.acquisition()) || !optionalLabel(bids.processing()) ||
        !optionalLabel(bids.space()) || !optionalLabel(bids.recording()) || !optionalLabel(bids.description())) {
        return StreamError(StreamErrorCode::InvalidParameter, "BIDS needs a root, and alphanumeric subject and task labels");
    }
    if (!bids.split().empty()) {
        return StreamError(StreamErrorCode::InvalidParameter, "BIDS split parts are numbered by the recorder");
    }
    BIDSPath path = bids;
    const std::string extension = to_lower(bids.extension().empty() ? std::string(".fif") : bids.extension());
    std::string datatype;
    if (extension == ".fif") {
        datatype = "meg";
    } else if (extension == ".vhdr" || extension == ".edf" || extension == ".bdf") {
        datatype = "eeg";
    } else if (extension == ".snirf") {
        datatype = "nirs";
    } else {
        return StreamError(StreamErrorCode::InvalidParameter, "BIDS does not store " + extension + " files");
    }
    path.set_datatype(datatype);
    path.set_suffix(datatype);
    path.set_extension(extension);
    const auto file = path.file_path();
    auto writer = make_raw_writer(file);
    if (!writer) {
        return StreamError(StreamErrorCode::UnsupportedFormat, writer.error().what());
    }
    auto impl = std::make_unique<Impl>();
    impl->options = options;
    impl->writeSidecars = [destination = std::move(path)](Impl& recorder) {
        return recorder.writeBidsSidecars(destination);
    };
    impl->writer = std::move(*writer);
    if (StreamError e = impl->begin(stream, file); !e.ok()) {
        return e;
    }
    return StreamRecorder(std::move(impl));
}

//=============================================================================================================

StreamRecorder::StreamRecorder() noexcept = default;

//=============================================================================================================

StreamRecorder::StreamRecorder(std::unique_ptr<Impl> impl) noexcept
: m_pImpl(std::move(impl))
{
}

//=============================================================================================================

StreamRecorder::~StreamRecorder()
{
    stop();
}

//=============================================================================================================

StreamRecorder::StreamRecorder(StreamRecorder&& other) noexcept = default;

//=============================================================================================================

StreamRecorder& StreamRecorder::operator=(StreamRecorder&& other) noexcept
{
    if (this != &other) {
        stop();
        m_pImpl = std::move(other.m_pImpl);
    }
    return *this;
}

//=============================================================================================================

bool StreamRecorder::isRecording() const noexcept
{
    return m_pImpl && m_pImpl->recording.load(std::memory_order_acquire);
}

//=============================================================================================================

bool StreamRecorder::inputEnded() const
{
    if (!m_pImpl) {
        return true;
    }
    const std::lock_guard lock(m_pImpl->mutex);
    return m_pImpl->readerDone;
}

//=============================================================================================================

StreamError StreamRecorder::stop()
{
    return m_pImpl ? m_pImpl->finish() : StreamError();
}

//=============================================================================================================

StreamExpected<std::uint64_t> StreamRecorder::setPaused(bool paused)
{
    if (!isRecording()) {
        return StreamError(StreamErrorCode::InvalidState, "the recorder does not record");
    }
    const std::lock_guard lock(m_pImpl->notesMutex);
    auto& pauses = m_pImpl->pauses;
    const bool open = !pauses.empty() && pauses.back().end == UINT64_MAX;
    if (m_pImpl->annotationsWritten || paused == open) {
        return StreamError(StreamErrorCode::InvalidState, "the recorder cannot change pause state");
    }
    const auto at = m_pImpl->stream.stats().committed;
    if (paused) {
        pauses.push_back({at, UINT64_MAX});
    } else {
        pauses.back().end = at;
    }
    return at;
}

//=============================================================================================================

StreamError StreamRecorder::annotate(std::uint64_t sample, std::uint64_t duration, std::string description)
{
    if (!m_pImpl || !m_pImpl->recording.load(std::memory_order_acquire)) {
        return StreamError(StreamErrorCode::InvalidState, "the recorder does not record");
    }
    std::lock_guard<std::mutex> lock(m_pImpl->notesMutex);
    if (m_pImpl->annotationsWritten) {
        return StreamError(StreamErrorCode::InvalidState, "the annotations of the recording are written already");
    }
    m_pImpl->pending.push_back({sample, duration, 0, std::move(description), true});
    return {};
}

//=============================================================================================================

StreamError StreamRecorder::addEvent(const StreamEvent& event)
{
    if (!m_pImpl || !m_pImpl->recording.load(std::memory_order_acquire)) {
        return StreamError(StreamErrorCode::InvalidState, "the recorder does not record");
    }
    std::lock_guard<std::mutex> lock(m_pImpl->notesMutex);
    if (m_pImpl->annotationsWritten) {
        return StreamError(StreamErrorCode::InvalidState, "the annotations of the recording are written already");
    }
    m_pImpl->pending.push_back({event.sample, event.duration, event.code, m_pImpl->label(event.code), false});
    m_pImpl->statEvents.fetch_add(1, std::memory_order_relaxed);
    return {};
}

//=============================================================================================================

StreamRecorderStats StreamRecorder::stats() const noexcept
{
    StreamRecorderStats s;
    if (m_pImpl) {
        s.firstSample = m_pImpl->firstSample;
        s.samples = m_pImpl->statSamples.load(std::memory_order_relaxed);
        s.lost = m_pImpl->statLost.load(std::memory_order_relaxed);
        s.events = m_pImpl->statEvents.load(std::memory_order_relaxed);
        s.blocks = m_pImpl->statBlocks.load(std::memory_order_relaxed);
        s.bytes = m_pImpl->statBytes.load(std::memory_order_relaxed);
        s.files = m_pImpl->statFiles.load(std::memory_order_relaxed);
        s.directIo = m_pImpl->statDirect.load(std::memory_order_relaxed);
    }
    return s;
}

//=============================================================================================================

std::vector<std::filesystem::path> StreamRecorder::files() const
{
    if (!m_pImpl) {
        return {};
    }
    std::lock_guard<std::mutex> lock(m_pImpl->mutex);
    return m_pImpl->paths;
}

//=============================================================================================================

Info StreamRecorder::info() const
{
    return m_pImpl ? m_pImpl->fileInfo : Info();
}

//=============================================================================================================

std::vector<RecorderEvent> StreamRecorder::events() const
{
    if (!m_pImpl) {
        return {};
    }
    std::lock_guard<std::mutex> lock(m_pImpl->notesMutex);
    return m_pImpl->recorded;
}

//=============================================================================================================

std::uint64_t StreamRecorder::origin() const noexcept
{
    return m_pImpl ? m_pImpl->origin : 0;
}

//=============================================================================================================

RawWriterCapabilities StreamRecorder::capabilities() const
{
    return m_pImpl && m_pImpl->writer ? m_pImpl->writer->capabilities() : RawWriterCapabilities();
}
