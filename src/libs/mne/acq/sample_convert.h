//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sample_convert.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    decode() native samples into caller-owned matrices and encode() matrices into output rings.
 *
 * One memory pass: format conversion, layout transposition and per-channel scaling are fused and
 * cache-blocked, written as fixed-width loops the compiler vectorises without platform intrinsics.
 * The same code builds for embedded targets. Converters never allocate.
 *
 * Arithmetic is defined, so results are bit-exact against the scalar reference used in the tests:
 * float targets compute float(raw) * float(scale) + float(offset) without FMA contraction, double
 * targets the same in double (use double for int32 data beyond 2^24). encode() computes
 * (value - offset) / scale in double, saturates to the channel range and to the native type, and
 * rounds to nearest, ties to even; NaN encodes as 0. Both count what they could not represent.
 * Channels with StreamChannelInfo::digitalBits = d use raw = signExtend(low W-d bits) << d on decode (W = word width)
 * and keep the top d bits untouched on encode (value quantised to W-d bits).
 *
 * A channel range lets several threads convert disjoint channel blocks of the same view in parallel.
 */

#ifndef ACQ_SAMPLE_CONVERT_H
#define ACQ_SAMPLE_CONVERT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_global.h"
#include <mne/base/realtime.h>
#include "sample_block.h"
#include "stream_error.h"
#include "sample_format.h"
#include "stream_info.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Whether converters apply the per-channel scale and offset.
 */
enum class SampleScaling : std::uint8_t
{
    Raw = 0,     /**< Numeric sample value, no scaling. */
    Physical = 1 /**< raw * scale + offset, in the channel's StreamUnit. */
};

//=============================================================================================================
/**
 * Non-owning channels x samples matrix with element strides; describes column-major, row-major
 * or strided storage in caller-owned memory.
 *
 * @tparam T   float, double or std::complex<float>, optionally const.
 *
 * @snippet ex_acq_oddball/main.cpp acq_epoch_stream
 */
template<typename T>
struct StridedMatrixRef
{
    T* data = nullptr;            /**< Element (0, 0). */
    std::size_t rows = 0;         /**< Channels. */
    std::size_t cols = 0;         /**< Samples. */
    std::ptrdiff_t rowStride = 1; /**< Elements between consecutive channels. */
    std::ptrdiff_t colStride = 0; /**< Elements between consecutive samples. */

    /**
     * @param[in] data   Element (0, 0).
     * @param[in] rows   Channels.
     * @param[in] cols   Samples.
     *
     * @return A view of column-major storage (Fortran order, one contiguous column per sample).
     */
    [[nodiscard]] static constexpr StridedMatrixRef columnMajor(T* data, std::size_t rows, std::size_t cols) noexcept
    {
        return {data, rows, cols, 1, static_cast<std::ptrdiff_t>(rows)};
    }

    /**
     * @param[in] data   Element (0, 0).
     * @param[in] rows   Channels.
     * @param[in] cols   Samples.
     *
     * @return A view of row-major storage (C order, one contiguous row per channel).
     */
    [[nodiscard]] static constexpr StridedMatrixRef rowMajor(T* data, std::size_t rows, std::size_t cols) noexcept
    {
        return {data, rows, cols, static_cast<std::ptrdiff_t>(cols), 1};
    }
};

//=============================================================================================================
/**
 * Contiguous channel subset [first, first + count) of a view; the matrix rows map to these channels.
 */
struct ChannelRange
{
    std::size_t first = 0;                                       /**< First channel. */
    std::size_t count = std::numeric_limits<std::size_t>::max(); /**< Number of channels; max = to the end. */
};

//=============================================================================================================
/**
 * Placement of a conversion inside the matrix.
 */
struct SampleConvertOptions
{
    SampleScaling scaling = SampleScaling::Physical; /**< Raw or physical values. */
    ChannelRange channels;                           /**< Channels of the view mapped to rows 0..count-1. */
    std::size_t firstColumn = 0;                     /**< Matrix column of the view's first sample. */
};

//=============================================================================================================
/**
 * Decodes all samples of @p view into @p out.
 *
 * @param[in] view      Source view.
 * @param[out] out      Destination; rows >= channel count, cols >= firstColumn + view.sampleCount().
 * @param[in] options   Scaling, channel subset, first column.
 *
 * @return ShapeMismatch, UnsupportedFormat (complex view into a real matrix), DeviceMemory, or success.
 */
ACQSHARED_EXPORT StreamError decode(const SampleBlock& view, const StridedMatrixRef<float>& out,
                                    const SampleConvertOptions& options = {}) noexcept MNE_NONBLOCKING;

/** @copydoc decode(const SampleBlock&, const StridedMatrixRef<float>&, const SampleConvertOptions&) */
ACQSHARED_EXPORT StreamError decode(const SampleBlock& view, const StridedMatrixRef<double>& out,
                                    const SampleConvertOptions& options = {}) noexcept MNE_NONBLOCKING;

/** @copydoc decode(const SampleBlock&, const StridedMatrixRef<float>&, const SampleConvertOptions&) Real formats yield a zero imaginary part. */
ACQSHARED_EXPORT StreamError decode(const SampleBlock& view, const StridedMatrixRef<std::complex<float>>& out,
                                    const SampleConvertOptions& options = {}) noexcept MNE_NONBLOCKING;

//=============================================================================================================
/**
 * Result of encode().
 *
 * @snippet ex_acq_scope/main.cpp acq_scope_stimulate
 */
struct SampleEncodeResult
{
    std::uint64_t clipped = 0; /**< Elements saturated to the channel range or native type, or NaN. */
};

//=============================================================================================================
/**
 * Encodes @p in into the reserved space of @p view (an output stream, or an input ring written by a
 * backend that receives physical values).
 *
 * @param[in] in        Source; rows = channel count, cols >= firstColumn + view.sampleCount().
 * @param[in] view      Destination view from StreamWriter::beginWrite().
 * @param[in] options   Scaling, channel subset, first source column.
 *
 * @return Clipping count, or ShapeMismatch / UnsupportedFormat / DeviceMemory.
 */
ACQSHARED_EXPORT StreamExpected<SampleEncodeResult> encode(const StridedMatrixRef<const float>& in, const SampleBlockWriter& view,
                                                           const SampleConvertOptions& options = {}) noexcept MNE_NONBLOCKING;

/** @copydoc encode(const StridedMatrixRef<const float>&, const SampleBlockWriter&, const SampleConvertOptions&) */
ACQSHARED_EXPORT StreamExpected<SampleEncodeResult> encode(const StridedMatrixRef<const double>& in, const SampleBlockWriter& view,
                                                           const SampleConvertOptions& options = {}) noexcept MNE_NONBLOCKING;

/** @copydoc encode(const StridedMatrixRef<const float>&, const SampleBlockWriter&, const SampleConvertOptions&) For real formats the imaginary part must be 0, otherwise the element counts as clipped. */
ACQSHARED_EXPORT StreamExpected<SampleEncodeResult> encode(const StridedMatrixRef<const std::complex<float>>& in,
                                                           const SampleBlockWriter& view,
                                                           const SampleConvertOptions& options = {}) noexcept MNE_NONBLOCKING;

//=============================================================================================================
/**
 * Extracts the StreamInfo::bitFields of @p view; row f of @p out holds field f for every sample.
 *
 * @param[in] view          Source view of an integer stream.
 * @param[in] fields        Bit fields of the stream's info version.
 * @param[out] out          fields.size() x at least firstColumn + view.sampleCount().
 * @param[in] firstColumn   Matrix column of the view's first sample.
 *
 * @return ShapeMismatch, UnsupportedFormat (non-integer format), InvalidParameter (a field outside its
 *         channel's digitalBits), DeviceMemory, or success.
 */
ACQSHARED_EXPORT StreamError decode_bits(const SampleBlock& view, std::span<const SampleBitField> fields,
                                         const StridedMatrixRef<std::uint32_t>& out, std::size_t firstColumn = 0) noexcept MNE_NONBLOCKING;

//=============================================================================================================
/**
 * Writes bit fields into the reserved samples of @p view, leaving the analog bits untouched; call before
 * or after encode() of the same view. Values wider than a field are truncated and counted as clipped.
 *
 * @param[in] in            fields.size() x at least firstColumn + view.sampleCount().
 * @param[in] fields        Bit fields of the stream's info version.
 * @param[in] view          Destination view.
 * @param[in] firstColumn   Matrix column of the view's first sample.
 *
 * @return Clipping count, or ShapeMismatch / UnsupportedFormat / InvalidParameter / DeviceMemory.
 */
ACQSHARED_EXPORT StreamExpected<SampleEncodeResult> encode_bits(const StridedMatrixRef<const std::uint32_t>& in,
                                                                std::span<const SampleBitField> fields,
                                                                const SampleBlockWriter& view,
                                                                std::size_t firstColumn = 0) noexcept MNE_NONBLOCKING;

//=============================================================================================================
/**
 * Decodes one raw run, for adopted device buffers that are not read through a StreamReader.
 *
 * @param[in] part      Source run.
 * @param[in] format    Native format of the run.
 * @param[in] scales    Per-channel scale (size = out.rows); ignored for SampleScaling::Raw.
 * @param[in] offsets   Per-channel offset (size = out.rows); ignored for SampleScaling::Raw.
 * @param[out] out      Destination, out.rows channels x part.samples.
 * @param[in] scaling   Raw or physical values.
 *
 * @return ShapeMismatch, UnsupportedFormat, or success.
 */
ACQSHARED_EXPORT StreamError decode_part(const SampleBlockReadPart& part, SampleFormat format, std::span<const double> scales,
                                         std::span<const double> offsets, const StridedMatrixRef<float>& out,
                                         SampleScaling scaling) noexcept MNE_NONBLOCKING;

//=============================================================================================================
/**
 * Decodes one raw run whose channels may carry digital bits (StreamInfo channels with digitalBits) in double
 * precision, e.g. a copy of a ring's run that a recorder decodes on its writer thread.
 *
 * @param[in] part          Source run.
 * @param[in] format        Native format of the run.
 * @param[in] scales        Per-channel scale (size = out.rows); ignored for SampleScaling::Raw.
 * @param[in] offsets       Per-channel offset (size = out.rows); ignored for SampleScaling::Raw.
 * @param[in] digitalBits   Per-channel digital bits on top of the analog value (size = out.rows), or empty for none.
 * @param[out] out          Destination, out.rows channels x part.samples.
 * @param[in] scaling       Raw or physical values.
 *
 * @return ShapeMismatch, UnsupportedFormat, or success.
 *
 * @since 3.0.0
 */
ACQSHARED_EXPORT StreamError decode_part(const SampleBlockReadPart& part, SampleFormat format, std::span<const double> scales, std::span<const double> offsets, std::span<const std::uint8_t> digitalBits, const StridedMatrixRef<double>& out, SampleScaling scaling) noexcept MNE_NONBLOCKING;

} // namespace mne

#endif // ACQ_SAMPLE_CONVERT_H
