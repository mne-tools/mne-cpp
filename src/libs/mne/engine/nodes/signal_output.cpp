//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     signal_output.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of SignalOutput.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "signal_output.h"

#include <mne/acq/sample_convert.h>
#include <mne/acq/sample_stream.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <cmath>
#include <format>
#include <optional>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/** The stream, its writer and one block of the output channels. */
struct SignalOutput::Impl
{
    SampleStream stream;
    Settings settings;
    std::optional<StreamWriter> writer; /**< Taken by the first prepare(). */
    std::vector<int> rows;              /**< Input row of each output channel. */
    MatrixXd block;                     /**< Output channels by the most samples of a block. */
    MatrixXd silence;                   /**< Output channels by Settings::lead_samples, zeros. */
    bool prepared = false;
    bool lead = true; /**< The next block follows a start or a gap: silence first. */
    std::atomic<std::uint64_t> written{0};
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<std::uint64_t> underrun{0};
};

//=============================================================================================================

SignalOutput::SignalOutput(const SampleStream& output, Settings settings)
: m_impl(std::make_unique<Impl>())
{
    m_impl->stream = output;
    m_impl->settings = std::move(settings);
}

//=============================================================================================================

SignalOutput::~SignalOutput() = default;

//=============================================================================================================

NodeSpec SignalOutput::spec() const
{
    return {.type = "signal_output", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> SignalOutput::prepare(std::span<const SignalInfo> inputs, Index max_samples)
{
    Impl& d = *m_impl;
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("a signal output has one input, not {}", inputs.size()));
    }
    if (!d.stream.isValid() || d.stream.direction() != StreamDirection::Output) {
        return engine_error(EngineErrorCode::Source, "a signal output needs an output stream");
    }
    const std::shared_ptr<const StreamInfo> info = d.stream.info();
    const auto channels = static_cast<Index>(info ? info->channelCount() : 0);
    const double sfreq = info ? info->sfreq : 0.0;
    if (std::abs(inputs.front().sfreq - sfreq) > 1e-9 * sfreq) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("the input has {} Hz, the output stream {} Hz", inputs.front().sfreq, sfreq));
    }
    std::vector<int> rows = d.settings.channels;
    if (rows.empty()) {
        for (int row = 0; row < std::min<Index>(channels, inputs.front().channels); ++row) {
            rows.push_back(row);
        }
    }
    if (std::ssize(rows) > channels) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("{} rows for an output of {} channels", rows.size(), channels));
    }
    for (const int row : rows) {
        if (row < 0 || row >= inputs.front().channels) {
            return engine_error(EngineErrorCode::ShapeMismatch, std::format("row {} of an input of {} channels", row, inputs.front().channels));
        }
    }
    if (!d.writer) {
        auto writer = d.stream.writer(WaitMode::Spin);
        if (!writer) {
            return engine_error(EngineErrorCode::Source, writer.error().text());
        }
        d.writer.emplace(std::move(*writer));
    }
    d.rows = std::move(rows);
    // Channels without a row play zeros
    d.block = MatrixXd::Zero(channels, std::max<Index>(max_samples, 1));
    d.silence = MatrixXd::Zero(channels, std::max<Index>(d.settings.lead_samples, 0));
    d.lead = true;
    d.prepared = true;
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
BlockResult SignalOutput::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    Impl& d = *m_impl;
    if (!d.prepared) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || inputs.front().samples() > d.block.cols()) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    const BlockView& in = inputs.front();
    const Index n = in.samples();
    if (n == 0) {
        return {};
    }
    auto out = d.block.leftCols(n);
    for (std::size_t k = 0; k < d.rows.size(); ++k) {
        out.row(static_cast<Index>(k)) = d.settings.gain * in.data().row(d.rows[k]);
    }
    if (d.lead && d.silence.cols() > 0) {
        // The margin against the graph's jitter; without space it waits for the next block
        if (auto margin = d.writer->beginWrite(static_cast<std::size_t>(d.silence.cols()), std::chrono::nanoseconds(0))) {
            const StridedMatrixRef<const double> zeros{d.silence.data(), static_cast<std::size_t>(d.silence.rows()), static_cast<std::size_t>(d.silence.cols()), 1,
                                                       d.silence.rows()};
            d.writer->commit(static_cast<bool>(encode(zeros, *margin)) ? margin->sampleCount() : 0);
            d.underrun.fetch_add(margin->underrun(), std::memory_order_relaxed);
            d.lead = false;
        }
    }
    // No space: the device is behind or stopped; the block is dropped rather than played late
    auto view = d.writer->beginWrite(static_cast<std::size_t>(n), std::chrono::nanoseconds(0));
    if (!view) {
        d.dropped.fetch_add(static_cast<std::uint64_t>(n), std::memory_order_relaxed);
        return {};
    }
    const StridedMatrixRef<const double> samples{out.data(), static_cast<std::size_t>(out.rows()), static_cast<std::size_t>(n), 1, d.block.rows()};
    const bool encoded = static_cast<bool>(encode(samples, *view));
    d.writer->commit(encoded ? view->sampleCount() : 0);
    d.underrun.fetch_add(view->underrun(), std::memory_order_relaxed);
    d.lead = d.lead || view->underrun() > 0;
    (encoded ? d.written : d.dropped).fetch_add(static_cast<std::uint64_t>(n), std::memory_order_relaxed);
    return {};
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

void SignalOutput::reset() noexcept
{
    m_impl->lead = true;
}

//=============================================================================================================

const SignalOutput::Settings& SignalOutput::settings() const
{
    return m_impl->settings;
}

//=============================================================================================================

std::uint64_t SignalOutput::written_samples() const noexcept
{
    return m_impl->written.load(std::memory_order_relaxed);
}

//=============================================================================================================

std::uint64_t SignalOutput::dropped_samples() const noexcept
{
    return m_impl->dropped.load(std::memory_order_relaxed);
}

//=============================================================================================================

std::uint64_t SignalOutput::underrun_samples() const noexcept
{
    return m_impl->underrun.load(std::memory_order_relaxed);
}
