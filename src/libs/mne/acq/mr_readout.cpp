//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mr_readout.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MRReadoutDecoder definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mr_readout.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <cstring>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return a . b. */
double dot(const std::array<float, 3>& a, const std::array<double, 3>& b) noexcept MNE_NONBLOCKING
{
    return static_cast<double>(a[0]) * b[0] + static_cast<double>(a[1]) * b[1] + static_cast<double>(a[2]) * b[2];
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MRReadoutDecoder::MRReadoutDecoder(const StreamInfo& info) noexcept
: m_coils(info.channels.size())
, m_format(info.format)
, m_valid(decodes(info))
{
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double fov = static_cast<double>(info.geometry.shape[axis]) * info.geometry.voxelSize[axis] * 1e-3;
        m_fov[axis] = fov > 0.0 ? fov : 1.0;
    }
}

//=============================================================================================================

bool MRReadoutDecoder::isValid() const noexcept
{
    return m_valid;
}

//=============================================================================================================

std::size_t MRReadoutDecoder::rows() const noexcept
{
    return 2 * m_coils + kTrajectoryRows;
}

//=============================================================================================================

bool MRReadoutDecoder::decodes(const StreamInfo& info) noexcept
{
    return info.geometry.kind == StreamGeometryKind::KSpace && is_complex(info.format) && !info.channels.empty() &&
        info.segmentation.mode == StreamSegmentation::Mode::Triggered && info.segmentation.headerSchema == std::string_view(mr_readout_schema) &&
        info.segmentation.headerBytes == sizeof(MRReadoutHeader);
}

//=============================================================================================================

void MRReadoutDecoder::reset() noexcept
{
    m_hasHeader = false;
    m_headerFirst = 0;
    m_header = MRReadoutHeader{};
}

//=============================================================================================================

StreamError MRReadoutDecoder::decode(const SampleBlock& view, const StridedMatrixRef<double>& out) noexcept MNE_NONBLOCKING
{
    if (!m_valid) {
        return StreamErrorCode::InvalidState;
    }
    const std::size_t samples = view.sampleCount();
    if (view.format() != m_format || view.channelCount() != m_coils || out.rows < rows() || out.cols < samples) {
        return StreamErrorCode::ShapeMismatch;
    }
    if (!view.memory().hostAccessible()) {
        return StreamErrorCode::UnsupportedFormat;
    }
    const auto at = [&out](std::size_t row, std::size_t col) noexcept MNE_NONBLOCKING -> double& {
        return out.data[static_cast<std::ptrdiff_t>(row) * out.rowStride + static_cast<std::ptrdiff_t>(col) * out.colStride];
    };
    const SpanPair<const SegmentHeader>& segments = view.segments();
    const std::span<const double> scales = view.scales();
    const std::span<const double> offsets = view.offsets();
    std::size_t next = 0;
    std::size_t column = 0;
    for (std::size_t p = 0; p < view.partCount(); ++p) {
        const SampleBlockReadPart& part = view.part(p);
        for (std::size_t i = 0; i < part.samples; ++i, ++column) {
            const std::uint64_t sample = view.firstSample() + column;
            while (next < segments.size() && segments[next].firstSample <= sample) {
                const std::span<const std::byte> payload = view.segmentPayload(next);
                if (payload.size() == sizeof(MRReadoutHeader)) {
                    std::memcpy(&m_header, payload.data(), sizeof(MRReadoutHeader));
                    m_headerFirst = segments[next].firstSample;
                    m_hasHeader = true;
                }
                ++next;
            }
            for (std::size_t c = 0; c < m_coils; ++c) {
                double re = 0.0;
                double im = 0.0;
                if (m_format == SampleFormat::ComplexFloat32) {
                    std::complex<float> value;
                    std::memcpy(&value, part.at(c, i), sizeof(value));
                    re = static_cast<double>(value.real());
                    im = static_cast<double>(value.imag());
                } else {
                    ComplexInt16 value{};
                    std::memcpy(&value, part.at(c, i), sizeof(value));
                    re = static_cast<double>(value.re);
                    im = static_cast<double>(value.im);
                }
                const double scale = c < scales.size() ? scales[c] : 1.0;
                const double offset = c < offsets.size() ? offsets[c] : 0.0;
                at(2 * c, column) = re * scale + offset;
                at(2 * c + 1, column) = im * scale;
            }
            const std::size_t row = 2 * m_coils;
            if (!m_hasHeader) {
                for (std::size_t r = 0; r < kTrajectoryRows; ++r) {
                    at(row + r, column) = 0.0;
                }
                at(row + 6, column) = -1.0;
                continue;
            }
            const auto index = static_cast<double>(sample - m_headerFirst);
            std::array<double, 3> measured{};
            for (std::size_t axis = 0; axis < 3; ++axis) {
                at(row + axis, column) = (m_header.kStart[axis] + index * m_header.kStep[axis]) * m_fov[axis];
                measured[axis] = m_header.monitoredKStart[axis] + index * m_header.monitoredKStep[axis];
            }
            at(row + 3, column) = dot(m_header.readDir, measured) * m_fov[0];
            at(row + 4, column) = dot(m_header.phaseDir, measured) * m_fov[1];
            at(row + 5, column) = dot(m_header.sliceDir, measured) * m_fov[2];
            at(row + 6, column) = static_cast<double>(m_header.scanCounter);
            at(row + 7, column) = index;
            at(row + 8, column) = static_cast<double>(m_header.sampleCount);
            at(row + 9, column) = static_cast<double>(m_header.flags);
        }
    }
    return {};
}
