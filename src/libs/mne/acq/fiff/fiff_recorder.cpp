//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_recorder.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    FIFFRecorder: a StreamRecorder with the FIFF writer, crash-safe with aligned, double-buffered direct I/O.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_recorder.h"
#include "stream_recorder.h"
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_raw_writer.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL
//=============================================================================================================

namespace
{

/** The options of the StreamRecorder of a FIFF recording: durable blocks and the stim channel STI 101. */
StreamRecorderOptions recorder_options(const FIFFRecorderOptions& options)
{
    StreamRecorderOptions o;
    o.bufferSamples = options.bufferSamples;
    o.splitBytes = options.splitBytes;
    o.directIo = options.directIo;
    o.durable = true;
    o.device = options.device;
    o.thread = options.thread;
    o.datasetName = options.datasetName;
    o.dig = options.dig;
    o.devHeadT = options.devHeadT;
    o.stimChannel = true;
    return o;
}

} // namespace

//=============================================================================================================
// DEFINE PRIVATE IMPLEMENTATION
//=============================================================================================================

struct FIFFRecorder::Impl
{
    StreamRecorder recorder;
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

StreamExpected<FIFFRecorder> FIFFRecorder::start(const SampleStream& stream, const std::string& path, const FIFFRecorderOptions& options)
{
    auto recorder = StreamRecorder::start(stream, std::make_unique<FIFFRawWriter>(), path_from_utf8(path), recorder_options(options));
    if (!recorder) {
        return recorder.error();
    }
    return FIFFRecorder(std::make_unique<Impl>(Impl{std::move(*recorder)}));
}

//=============================================================================================================

StreamExpected<FIFFRecorder> FIFFRecorder::start(const SampleStream& stream, const BIDSPath& bids, const FIFFRecorderOptions& options)
{
    BIDSPath path = bids;
    path.set_extension(".fif");
    auto recorder = StreamRecorder::start(stream, path, recorder_options(options));
    if (!recorder) {
        return recorder.error();
    }
    return FIFFRecorder(std::make_unique<Impl>(Impl{std::move(*recorder)}));
}

//=============================================================================================================

FIFFRecorder::FIFFRecorder() noexcept = default;

//=============================================================================================================

FIFFRecorder::FIFFRecorder(std::unique_ptr<Impl> impl) noexcept
: m_pImpl(std::move(impl))
{
}

//=============================================================================================================

FIFFRecorder::~FIFFRecorder()
{
    stop();
}

//=============================================================================================================

FIFFRecorder::FIFFRecorder(FIFFRecorder&& other) noexcept = default;

//=============================================================================================================

FIFFRecorder& FIFFRecorder::operator=(FIFFRecorder&& other) noexcept
{
    if (this != &other) {
        stop();
        m_pImpl = std::move(other.m_pImpl);
    }
    return *this;
}

//=============================================================================================================

bool FIFFRecorder::isRecording() const noexcept
{
    return m_pImpl && m_pImpl->recorder.isRecording();
}

//=============================================================================================================

StreamError FIFFRecorder::stop()
{
    return m_pImpl ? m_pImpl->recorder.stop() : StreamError();
}

//=============================================================================================================

StreamExpected<std::uint64_t> FIFFRecorder::setPaused(bool paused)
{
    if (!m_pImpl) {
        return StreamError(StreamErrorCode::InvalidState, "the recorder does not record");
    }
    return m_pImpl->recorder.setPaused(paused);
}

//=============================================================================================================

StreamError FIFFRecorder::annotate(std::uint64_t sample, std::uint64_t duration, std::string description)
{
    if (!m_pImpl) {
        return StreamError(StreamErrorCode::InvalidState, "the recorder does not record");
    }
    return m_pImpl->recorder.annotate(sample, duration, std::move(description));
}

//=============================================================================================================

FIFFRecorderStats FIFFRecorder::stats() const noexcept
{
    FIFFRecorderStats s;
    if (m_pImpl) {
        const StreamRecorderStats r = m_pImpl->recorder.stats();
        s.firstSample = r.firstSample;
        s.samples = r.samples;
        s.lost = r.lost;
        s.events = r.events;
        s.buffers = r.blocks;
        s.bytes = r.bytes;
        s.files = r.files;
        s.directIo = r.directIo;
    }
    return s;
}

//=============================================================================================================

std::vector<std::string> FIFFRecorder::files() const
{
    std::vector<std::string> names;
    if (m_pImpl) {
        for (const std::filesystem::path& file : m_pImpl->recorder.files()) {
            names.push_back(utf8_from_path(file));
        }
    }
    return names;
}
