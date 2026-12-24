//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mri_reconstruction_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MRIReconstructionStream definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mri_reconstruction_stream.h"

#include <mne/acq/mr_readout.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

static_assert(MRIReconstructionStream::trajectory_rows == static_cast<std::ptrdiff_t>(MRReadoutDecoder::kTrajectoryRows),
              "the node reads the rows MRReadoutDecoder writes");

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** Rows after the coils, as MRReadoutDecoder writes them. */
enum TrajectoryRow : std::ptrdiff_t
{
    RowKx = 0,
    RowKy = 1,
    RowKz = 2,
    RowMeasuredKx = 3,
    RowMeasuredKy = 4,
    RowMeasuredKz = 5,
    RowReadout = 6,
    RowSample = 7,
    RowSamples = 8,
    RowFlags = 9
};

/** Raises @p target to @p value if it is larger; any thread may read it meanwhile. */
void raise_to(std::atomic<double>& target, double value) noexcept MNE_NONBLOCKING
{
    if (value > target.load(std::memory_order_relaxed)) {
        target.store(value, std::memory_order_relaxed);
    }
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MRIReconstructionStream::MRIReconstructionStream()
: MRIReconstructionStream(Settings{})
{
}

//=============================================================================================================

MRIReconstructionStream::MRIReconstructionStream(Settings settings)
: m_settings(settings)
, m_publishEveryLine(settings.publish_every_line)
, m_tolerance(settings.trajectory_tolerance)
{
}

//=============================================================================================================

NodeSpec MRIReconstructionStream::spec() const
{
    return {.type = "mri_reconstruction_stream", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> MRIReconstructionStream::prepare(std::span<const SignalInfo> inputs, std::ptrdiff_t /*max_samples*/)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("an MRI reconstruction has one input, not {}", inputs.size()));
    }
    const SignalInfo& input = inputs.front();
    const SignalGeometry& geometry = input.geometry;
    if (geometry.kind != SignalGeometryKind::KSpace || geometry.shape[0] == 0 || geometry.shape[1] == 0) {
        return engine_error(EngineErrorCode::ShapeMismatch, "an MRI reconstruction needs a k-space signal");
    }
    const std::ptrdiff_t coilRows = input.channels - trajectory_rows;
    if (coilRows < 2 || coilRows % 2 != 0) {
        return engine_error(EngineErrorCode::ShapeMismatch,
                            std::format("a k-space signal of {} rows is not 2 rows per coil plus {} trajectory rows", input.channels, trajectory_rows));
    }
    m_rows = input.channels;
    m_coils = coilRows / 2;
    const std::size_t nx = geometry.shape[0];
    const std::size_t ny = geometry.shape[1];
    m_reconstruction = KSpaceReconstruction(geometry.shape[0], geometry.shape[1], m_coils);
    m_line.assign(nx * static_cast<std::size_t>(m_coils), std::complex<double>());
    m_lineSamples = 0;
    m_lineError = 0.0;
    m_frame = 0;
    m_frameDone = false;
    m_frameGeometry = geometry;
    m_frameGeometry.kind = SignalGeometryKind::ImageFrame;
    m_frameGeometry.shape[2] = 1;
    m_frameGeometry.trajectory.clear();
    m_published = std::make_unique<LatestValue<MRIImageFrame>>(
        MRIImageFrame{.magnitude = Matrix<double>(ny, nx), .image = Matrix<std::complex<double>>(ny, nx), .frame = 0, .lines = 0, .complete = false});
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

BlockResult MRIReconstructionStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    if (!m_published) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || inputs.front().channels() != m_rows) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    return collect(inputs.front());
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
BlockResult MRIReconstructionStream::collect(const BlockView& block) noexcept MNE_NONBLOCKING
{
    // The view's storage is contiguous and column major: one column per sample
    const double* data = block.data().data();
    const std::ptrdiff_t nx = m_reconstruction.nx();
    const std::ptrdiff_t first = 2 * m_coils;
    for (std::ptrdiff_t s = 0; s < block.samples(); ++s) {
        const double* column = data + s * m_rows;
        const double* trajectory = column + first;
        if (trajectory[RowReadout] < 0.0) {
            continue; // before the first readout header
        }
        const auto index = static_cast<std::ptrdiff_t>(std::llround(trajectory[RowSample]));
        if (index == 0) {
            const auto flags = static_cast<std::uint64_t>(trajectory[RowFlags]);
            if ((flags & MRReadoutHeader::kFirstInSlice) != 0 || m_frameDone) {
                m_reconstruction.reset();
                m_frameDone = false;
            }
            start_line();
        }
        const double kx = trajectory[RowKx];
        const double sampleX = kx + 0.5 * static_cast<double>(nx);
        const double sampleY = trajectory[RowKy] + 0.5 * static_cast<double>(m_reconstruction.ny());
        const auto x = static_cast<std::ptrdiff_t>(std::llround(sampleX));
        if (x >= 0 && x < nx) {
            for (std::ptrdiff_t c = 0; c < m_coils; ++c) {
                m_line[static_cast<std::size_t>(c * nx + x)] = {column[2 * c], column[2 * c + 1]};
            }
            ++m_lineSamples;
        }
        // Grid indices are integral even when the centred k coordinates are half-integral.
        const double error = std::max({std::abs(sampleX - std::round(sampleX)), std::abs(sampleY - std::round(sampleY)),
                                       std::abs(trajectory[RowMeasuredKx] - kx), std::abs(trajectory[RowMeasuredKy] - trajectory[RowKy]),
                                       std::abs(trajectory[RowMeasuredKz] - trajectory[RowKz])});
        m_lineError = std::max(m_lineError, error);
        if (index == static_cast<std::ptrdiff_t>(std::llround(trajectory[RowSamples])) - 1) {
            finish_line(trajectory, block.first_sample() + static_cast<std::uint64_t>(s) + 1);
        }
    }
    return {};
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

void MRIReconstructionStream::start_line() noexcept MNE_NONBLOCKING
{
    for (std::complex<double>& value : m_line) {
        value = 0.0;
    }
    m_lineSamples = 0;
    m_lineError = 0.0;
}

//=============================================================================================================

void MRIReconstructionStream::finish_line(const double* trajectory, std::uint64_t sample) noexcept MNE_NONBLOCKING
{
    const std::ptrdiff_t nx = m_reconstruction.nx();
    const auto y = static_cast<std::ptrdiff_t>(std::llround(trajectory[RowKy] + 0.5 * static_cast<double>(m_reconstruction.ny())));
    if (m_lineSamples == nx && y >= 0 && y < m_reconstruction.ny()) {
        for (std::ptrdiff_t c = 0; c < m_coils; ++c) {
            static_cast<void>(m_reconstruction.add_line(y, c, std::span<const std::complex<double>>(m_line.data() + c * nx, static_cast<std::size_t>(nx))));
        }
        m_reconstruction.finish_line();
    }
    if (m_lineError <= m_tolerance && m_lineSamples == nx) {
        m_linesVerified.fetch_add(1, std::memory_order_relaxed);
    } else {
        m_linesFailed.fetch_add(1, std::memory_order_relaxed);
    }
    raise_to(m_largestError, m_lineError);
    const auto flags = static_cast<std::uint64_t>(trajectory[RowFlags]);
    if ((flags & MRReadoutHeader::kLastInSlice) != 0) {
        publish(sample, true);
        ++m_frame;
        m_frameDone = true;
    } else if (m_publishEveryLine) {
        publish(sample, false);
    }
}

//=============================================================================================================

void MRIReconstructionStream::publish(std::uint64_t sample, bool complete) noexcept MNE_NONBLOCKING
{
    // Coefficient-wise writes into the matrices prepare() allocated
    MRIImageFrame& back = m_published->back();
    m_reconstruction.magnitude(back.magnitude);
    const auto image = m_reconstruction.image();
    std::copy_n(image.data_handle(), image.size(), back.image.data_handle());
    back.frame = m_frame;
    back.lines = m_reconstruction.lines();
    back.complete = complete;
    m_published->publish(sample);
}

//=============================================================================================================

void MRIReconstructionStream::reset() noexcept
{
    m_reconstruction.reset();
    start_line();
    m_frameDone = false;
}

//=============================================================================================================

std::vector<NodeParameterInfo> MRIReconstructionStream::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(2);
    infos.push_back({.id = "publish_every_line",
                     .label = "Publish every line",
                     .group = "Reconstruction",
                     .description = "Publish the image after every line (a growing image), not only when it is complete.",
                     .type = NodeParameterType::Bool,
                     .default_value = true,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "trajectory_tolerance",
                     .label = "Trajectory tolerance",
                     .group = "Reconstruction",
                     .description = "Largest deviation of a readout's trajectory from the grid and from its measurement, in cycles per field of view.",
                     .type = NodeParameterType::Double,
                     .minimum = 0.0,
                     .step = 1e-3,
                     .default_value = 1e-3,
                     .apply = ParameterApply::Immediate});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> MRIReconstructionStream::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> MRIReconstructionStream::parameter(std::string_view id) const
{
    if (id == "publish_every_line") {
        return NodeParameterValue(m_settings.publish_every_line);
    }
    if (id == "trajectory_tolerance") {
        return NodeParameterValue(m_settings.trajectory_tolerance);
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("an MRI reconstruction has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> MRIReconstructionStream::stage_parameter(std::string_view id, const NodeParameterValue& value)
{
    if (id == "publish_every_line") {
        m_settings.publish_every_line = std::get<bool>(value);
        if (!m_published) {
            m_publishEveryLine = m_settings.publish_every_line;
            return std::unique_ptr<ParameterChange>();
        }
        return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<bool>>(m_publishEveryLine, m_settings.publish_every_line));
    }
    if (id == "trajectory_tolerance") {
        m_settings.trajectory_tolerance = std::get<double>(value);
        if (!m_published) {
            m_tolerance = m_settings.trajectory_tolerance;
            return std::unique_ptr<ParameterChange>();
        }
        return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<double>>(m_tolerance, m_settings.trajectory_tolerance));
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("an MRI reconstruction has no parameter '{}'", id));
}

//=============================================================================================================

std::vector<PublishedResultInfo> MRIReconstructionStream::published_results() const
{
    return {{.name = "image", .kind = ResultKind::ImageFrame, .description = "The MR image reconstructed so far, magnitude and complex."}};
}

//=============================================================================================================

EngineExpected<JSONObject> MRIReconstructionStream::result_summary(std::string_view name) const
{
    if (name != "image") {
        return engine_error(EngineErrorCode::UnknownData, std::format("an MRI reconstruction publishes no result '{}'", name));
    }
    const TrajectoryCheck check = trajectory_check();
    JSONObject summary{{"name", "image"}, {"kind", std::string(to_string(ResultKind::ImageFrame))}, {"version", 0}, {"sample", 0}};
    summary.insert("nx", static_cast<std::int64_t>(m_reconstruction.nx()));
    summary.insert("ny", static_cast<std::int64_t>(m_reconstruction.ny()));
    summary.insert("coils", static_cast<std::int64_t>(m_coils));
    summary.insert("fft", m_reconstruction.uses_fft());
    summary.insert("lines_verified", static_cast<std::int64_t>(check.lines_verified));
    summary.insert("lines_failed", static_cast<std::int64_t>(check.lines_failed));
    summary.insert("largest_trajectory_error", check.largest_error);
    if (!m_published) {
        return summary;
    }
    m_published->visit([&summary](const MRIImageFrame& frame, std::uint64_t version, std::uint64_t sample) {
        summary.insert("version", static_cast<std::int64_t>(version));
        summary.insert("sample", static_cast<std::int64_t>(sample));
        summary.insert("frame", static_cast<std::int64_t>(frame.frame));
        summary.insert("lines", static_cast<std::int64_t>(frame.lines));
        summary.insert("complete", frame.complete);
        const std::span pixels(frame.magnitude.data_handle(), frame.magnitude.size());
        summary.insert("peak", pixels.empty() ? 0.0 : std::ranges::max(pixels));
    });
    return summary;
}

//=============================================================================================================

std::uint64_t MRIReconstructionStream::latest(MRIImageFrame& frame) const
{
    return m_published ? m_published->read(frame) : 0;
}

//=============================================================================================================

const SignalGeometry& MRIReconstructionStream::frame_geometry() const noexcept
{
    return m_frameGeometry;
}

//=============================================================================================================

MRIReconstructionStream::TrajectoryCheck MRIReconstructionStream::trajectory_check() const noexcept
{
    return {.lines_verified = m_linesVerified.load(std::memory_order_relaxed),
            .lines_failed = m_linesFailed.load(std::memory_order_relaxed),
            .largest_error = m_largestError.load(std::memory_order_relaxed)};
}

//=============================================================================================================

const MRIReconstructionStream::Settings& MRIReconstructionStream::settings() const noexcept
{
    return m_settings;
}
