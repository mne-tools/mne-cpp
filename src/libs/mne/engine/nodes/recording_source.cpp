//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     recording_source.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    RecordingSource definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "recording_source.h"

#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <exception>
#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

struct RecordingSource::Impl
{
    std::unique_ptr<Raw> raw; /**< The file, or null for data in memory. */
    MatrixXd memory;          /**< Data in memory. */
    std::shared_ptr<const Info> info;
    double sfreq = 0.0;
    Index channels = 0;
    Index total = 0;    /**< Samples of the recording. */
    Index position = 0; /**< Next sample to acquire. */
    Index blockSize = 0;
    MatrixXd block;          /**< Block read from the file. */
    MatrixXd times;          /**< Times of the block, unused. */
    Index acquired = 0;      /**< Samples of the acquired block. */
    Index acquiredFirst = 0; /**< Its first sample. */
};

//=============================================================================================================

RecordingSource::RecordingSource(Raw raw)
: m_impl(std::make_unique<Impl>())
{
    m_impl->info = std::make_shared<const Info>(raw.info);
    m_impl->sfreq = raw.info.sfreq;
    m_impl->channels = std::ssize(raw.info.chs);
    m_impl->total = raw.first_samp >= 0 ? static_cast<Index>(raw.last_samp) - raw.first_samp + 1 : 0;
    m_impl->raw = std::make_unique<Raw>(std::move(raw));
}

//=============================================================================================================

RecordingSource::RecordingSource(MatrixXd data, std::shared_ptr<const Info> info, double sfreq)
: m_impl(std::make_unique<Impl>())
{
    m_impl->sfreq = info ? info->sfreq : sfreq;
    m_impl->info = std::move(info);
    m_impl->channels = data.rows();
    m_impl->total = data.cols();
    m_impl->memory = std::move(data);
}

//=============================================================================================================

EngineExpected<std::shared_ptr<RecordingSource>> RecordingSource::open(const std::filesystem::path& path)
{
    auto raw = read_raw_fif(path);
    if (!raw) {
        return engine_error(EngineErrorCode::Source, raw.error().what());
    }
    return std::make_shared<RecordingSource>(std::move(*raw));
}

//=============================================================================================================

RecordingSource::~RecordingSource() = default;

//=============================================================================================================

NodeSpec RecordingSource::spec() const
{
    return {.type = "recording_source", .inputs = {}, .outputs = {"out"}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> RecordingSource::prepare(std::span<const SignalInfo> inputs, Index max_samples)
{
    if (!inputs.empty()) {
        return engine_error(EngineErrorCode::ShapeMismatch, "a source has no inputs");
    }
    if (m_impl->sfreq <= 0.0) {
        return engine_error(EngineErrorCode::Source, "the recording has no sampling rate");
    }
    m_impl->blockSize = max_samples;
    if (m_impl->raw) {
        m_impl->block = MatrixXd::Zero(m_impl->channels, max_samples);
    }
    return std::vector<SignalInfo>{{.channels = m_impl->channels, .sfreq = m_impl->sfreq, .info = m_impl->info, .geometry = {}, .replay_first_sample = m_impl->raw ? std::optional(m_impl->raw->first_samp) : std::nullopt}};
}

//=============================================================================================================

BlockResult RecordingSource::acquire(std::chrono::nanoseconds timeout) noexcept
{
    return acquire_samples(m_impl->blockSize, timeout);
}

//=============================================================================================================

BlockResult RecordingSource::acquire_samples(Index count, std::chrono::nanoseconds /*timeout*/) noexcept
{
    Impl& d = *m_impl;
    if (d.blockSize <= 0) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (count < 1 || count > d.blockSize) {
        return std::unexpected(EngineErrorCode::InvalidParameter);
    }
    if (d.position >= d.total) {
        d.acquired = 0;
        return std::unexpected(EngineErrorCode::EndOfStream);
    }
    const Index samples = std::min(count, d.total - d.position);
    if (d.raw) {
        // Reading a file allocates and may throw; acquire() is the offline source's wait, not on the real-time path
        try {
            const auto from = static_cast<std::int32_t>(d.raw->first_samp + d.position);
            const auto to = static_cast<std::int32_t>(from + samples - 1);
            if (!d.raw->read_raw_segment(d.block, d.times, from, to) || d.block.cols() != samples || d.block.rows() != d.channels) {
                return std::unexpected(EngineErrorCode::Source);
            }
        } catch (const std::exception&) {
            return std::unexpected(EngineErrorCode::Source);
        }
    }
    d.acquired = samples;
    d.acquiredFirst = d.position;
    d.position += samples;
    return {};
}

//=============================================================================================================

BlockResult RecordingSource::process(std::span<const BlockView> /*inputs*/, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING
{
    const Impl& d = *m_impl;
    if (outputs.size() != 1 || outputs.front().channels() != d.channels || outputs.front().samples() != d.acquired) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (d.raw) {
        outputs.front().data() = d.block.leftCols(d.acquired);
    } else {
        outputs.front().data() = d.memory.middleCols(d.acquiredFirst, d.acquired);
    }
    return {};
}

//=============================================================================================================

void RecordingSource::reset() noexcept
{
    m_impl->position = 0;
    m_impl->acquired = 0;
    m_impl->acquiredFirst = 0;
}

//=============================================================================================================

Index RecordingSource::acquired_samples() const noexcept MNE_NONBLOCKING
{
    return m_impl->acquired;
}

//=============================================================================================================

std::uint64_t RecordingSource::acquired_first_sample() const noexcept MNE_NONBLOCKING
{
    return static_cast<std::uint64_t>(m_impl->acquiredFirst);
}

//=============================================================================================================

Index RecordingSource::samples() const noexcept
{
    return m_impl->total;
}
