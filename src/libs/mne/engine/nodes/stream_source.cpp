//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stream_source.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    StreamSource definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "stream_source.h"

#include <mne/acq/acquisition_device.h>
#include <mne/acq/fiff/fiff_replay_backend.h>
#include <mne/acq/fiff/stream_info_conversion.h>
#include <mne/acq/sample_convert.h>
#include <mne/acq/mr_readout.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_reader.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <optional>
#include <string>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** The engine's form of a stream's geometry; the voxel order and the affine are the same. */
SignalGeometry signal_geometry(const StreamGeometry& geometry)
{
    SignalGeometry signal;
    signal.kind = static_cast<SignalGeometryKind>(geometry.kind);
    signal.shape = geometry.shape;
    signal.voxel_size = geometry.voxelSize;
    signal.affine = geometry.affine;
    signal.frame = geometry.frame;
    signal.trajectory = geometry.trajectory;
    return signal;
}

static_assert(static_cast<int>(SignalGeometryKind::KSpace) == static_cast<int>(StreamGeometryKind::KSpace));

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

struct StreamSource::Impl
{
    SampleStream stream;
    std::shared_ptr<const Info> info;
    Settings settings;
    std::unique_ptr<AcquisitionDevice> device; /**< Owned when opened by URI; started by the first acquire(). */
    bool started = false;
    std::optional<StreamReader> reader;
    std::optional<MRReadoutDecoder> kspace; /**< k-space streams with MR readout headers: coils as real and imaginary rows, then the trajectory. */
    SampleBlock view;
    bool holding = false;
    Index channels = 0;
    double sfreq = 0.0;
    Index blockSize = 0;
    std::uint64_t lost = 0;
    std::uint64_t firstSample = 0; /**< Of the acquired block; release() clears the view. */
    Index samples = 0;             /**< Of the acquired block. */
};

//=============================================================================================================

StreamSource::StreamSource(const SampleStream& stream, std::shared_ptr<const Info> info)
: StreamSource(stream, std::move(info), Settings{})
{
}

//=============================================================================================================

StreamSource::StreamSource(const SampleStream& stream, std::shared_ptr<const Info> info, Settings settings)
: m_impl(std::make_unique<Impl>())
{
    m_impl->stream = stream;
    m_impl->info = std::move(info);
    m_impl->settings = settings;
}

//=============================================================================================================

EngineExpected<std::shared_ptr<StreamSource>> StreamSource::open(std::string_view uri)
{
    return open(uri, Settings{});
}

//=============================================================================================================

EngineExpected<std::shared_ptr<StreamSource>> StreamSource::open(std::string_view uri, Settings settings)
{
    static_cast<void>(register_fiff_scheme());
    auto device = AcquisitionDevice::open(uri);
    if (!device) {
        return engine_error(EngineErrorCode::Source, std::format("cannot open {}: {}", uri, device.error().text()));
    }
    auto owned = std::make_unique<AcquisitionDevice>(std::move(*device));
    if (owned->streams().empty()) {
        return engine_error(EngineErrorCode::Source, std::format("{} has no stream", uri));
    }
    auto source = std::make_shared<StreamSource>(owned->stream(0), nullptr, settings);
    source->m_impl->device = std::move(owned);
    return source;
}

//=============================================================================================================

StreamSource::~StreamSource()
{
    if (m_impl->holding) {
        static_cast<void>(m_impl->reader->release(m_impl->view));
    }
    m_impl->reader.reset();
    if (m_impl->device) {
        m_impl->device->close();
    }
}

//=============================================================================================================

NodeSpec StreamSource::spec() const
{
    return {.type = "stream_source", .inputs = {}, .outputs = {"out"}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> StreamSource::prepare(std::span<const SignalInfo> inputs, Index max_samples)
{
    if (!inputs.empty()) {
        return engine_error(EngineErrorCode::ShapeMismatch, "a source has no inputs");
    }
    Impl& d = *m_impl;
    if (!d.reader) {
        StreamReaderOptions options;
        options.gating = d.settings.gating;
        auto reader = d.stream.reader(d.settings.low_latency ? StreamReader::ReadMode::LowLatency : StreamReader::ReadMode::Lossless, options);
        if (!reader) {
            return engine_error(EngineErrorCode::Source, std::format("cannot read the stream: {}", reader.error().text()));
        }
        d.reader.emplace(std::move(*reader));
    }
    const auto streamInfo = d.stream.info();
    if (!streamInfo) {
        return engine_error(EngineErrorCode::Source, "the stream has no description");
    }
    if (MRReadoutDecoder::decodes(*streamInfo)) {
        // k-space has no measurement info: its rows are the coils' real and imaginary parts and the trajectory
        d.kspace.emplace(*streamInfo);
        d.info.reset();
        d.channels = static_cast<Index>(d.kspace->rows());
    } else if (is_complex(streamInfo->format)) {
        return engine_error(EngineErrorCode::Source, std::format("the complex stream '{}' has no MR readout headers ({})", streamInfo->name, mr_readout_schema));
    } else {
        if (!d.info) {
            if (auto converted = to_info(*streamInfo)) {
                d.info = std::make_shared<const Info>(std::move(*converted));
            }
        }
        d.channels = std::ssize(streamInfo->channels);
    }
    d.sfreq = streamInfo->sfreq;
    d.blockSize = max_samples;
    return std::vector<SignalInfo>{{.channels = d.channels, .sfreq = d.sfreq, .info = d.info, .geometry = signal_geometry(streamInfo->geometry), .replay_first_sample = streamInfo->replayFirstSample}};
}

//=============================================================================================================

BlockResult StreamSource::acquire(std::chrono::nanoseconds timeout) noexcept
{
    return acquire_samples(m_impl->blockSize, timeout);
}

//=============================================================================================================

BlockResult StreamSource::acquire_samples(Index count, std::chrono::nanoseconds timeout) noexcept
{
    Impl& d = *m_impl;
    if (!d.reader || d.blockSize <= 0) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (count < 1 || count > d.blockSize) {
        return std::unexpected(EngineErrorCode::InvalidParameter);
    }
    if (d.holding) {
        static_cast<void>(d.reader->release(d.view));
        d.holding = false;
    }
    if (d.device && !d.started) {
        if (!d.device->start().ok()) {
            return std::unexpected(EngineErrorCode::Source);
        }
        d.started = true;
    }
    const auto samples = static_cast<std::size_t>(count);
    auto view = d.reader->acquire(samples, timeout, samples);
    if (!view) {
        switch (view.error().code()) {
            case StreamErrorCode::Timeout:
                return std::unexpected(EngineErrorCode::Timeout);
            case StreamErrorCode::EndOfStream:
                return std::unexpected(EngineErrorCode::EndOfStream);
            default:
                return std::unexpected(EngineErrorCode::Source);
        }
    }
    d.view = *view;
    d.holding = true;
    d.firstSample = d.view.firstSample();
    d.samples = static_cast<Index>(d.view.sampleCount());
    d.lost += d.view.lost();
    return {};
}

//=============================================================================================================

BlockResult StreamSource::process(std::span<const BlockView> /*inputs*/, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING
{
    Impl& d = *m_impl;
    if (!d.holding || outputs.size() != 1) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    const BlockWriteView& out = outputs.front();
    const auto rows = static_cast<std::size_t>(out.channels());
    const auto cols = static_cast<std::size_t>(out.samples());
    const StridedMatrixRef<double> matrix = StridedMatrixRef<double>::columnMajor(out.data().data(), rows, cols);
    const StreamError decoded = d.kspace ? d.kspace->decode(d.view, matrix) : decode(d.view, matrix);
    const StreamError released = d.reader->release(d.view);
    d.holding = false;
    if (released.code() == StreamErrorCode::Overrun) {
        d.lost += cols;
        return std::unexpected(EngineErrorCode::SamplesLost);
    }
    if (!decoded.ok()) {
        return std::unexpected(EngineErrorCode::Source);
    }
    return {};
}

//=============================================================================================================

void StreamSource::reset() noexcept
{
}

//=============================================================================================================

Index StreamSource::acquired_samples() const noexcept MNE_NONBLOCKING
{
    return m_impl->samples;
}

//=============================================================================================================

std::uint64_t StreamSource::acquired_first_sample() const noexcept MNE_NONBLOCKING
{
    return m_impl->firstSample;
}

//=============================================================================================================

std::uint64_t StreamSource::lost_samples() const noexcept
{
    return m_impl->lost;
}
