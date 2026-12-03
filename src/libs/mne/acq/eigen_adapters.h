//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     eigen_adapters.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Optional header-only Eigen adapters for mne_acq: zero-copy maps, read() and write() with Eigen matrices,
 *           and the Eigen types of the std::array positions, orientations and transforms of the Polhemus API.
 *
 * mne_acq itself depends only on the C++20 standard library. Code that uses Eigen includes this header
 * (and provides Eigen's include path); nothing here is compiled into the library.
 */

#ifndef ACQ_EIGEN_ADAPTERS_H
#define ACQ_EIGEN_ADAPTERS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cassert>
#include <chrono>
#include <complex>
#include <cstddef>
#include <type_traits>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** Strided read-only channels x samples map of one part of a view. */
template<typename T>
using EigenSampleMap = Eigen::Map<const Eigen::Matrix<T, Eigen::Dynamic, Eigen::Dynamic>, Eigen::Unaligned,
                                  Eigen::Stride<Eigen::Dynamic, Eigen::Dynamic>>;

//=============================================================================================================
/**
 * Maps part @p i of @p view as a channels x samples matrix of the native type, without copy.
 *
 * @tparam T   std::int16_t, std::int32_t, float, double or std::complex<float>; must match view.format().
 *             Packed int24 and complex int16 have no Eigen scalar type; use decode().
 * @param[in] view   An acquired view.
 * @param[in] i      Part index. @pre i < view.partCount()
 *
 * @return Strided map into the ring, valid until the view is released.
 */
template<typename T>
[[nodiscard]] EigenSampleMap<T> map(const SampleBlock& view, std::size_t i) noexcept
{
    static_assert(std::is_arithmetic_v<T> || std::is_same_v<T, std::complex<float>>,
                  "map<T>() needs an Eigen scalar type; use decode() for int24 and complex int16");
    assert(SampleTraits<T>::format == view.format());
    const SampleBlockReadPart& p = view.part(i);
    constexpr auto size = static_cast<std::ptrdiff_t>(sizeof(T));
    return EigenSampleMap<T>(reinterpret_cast<const T*>(p.data), static_cast<Eigen::Index>(view.channelCount()),
                             static_cast<Eigen::Index>(p.samples),
                             Eigen::Stride<Eigen::Dynamic, Eigen::Dynamic>(p.sampleStride / size, p.channelStride / size));
}

/**
 * @param[in] m   An Eigen matrix.
 *
 * @return A StridedMatrixRef over its storage.
 */
template<typename T>
[[nodiscard]] StridedMatrixRef<T> ref(Eigen::Matrix<T, Eigen::Dynamic, Eigen::Dynamic>& m) noexcept
{
    return StridedMatrixRef<T>::columnMajor(m.data(), static_cast<std::size_t>(m.rows()), static_cast<std::size_t>(m.cols()));
}

/**
 * @param[in] m   An Eigen matrix.
 *
 * @return A read-only StridedMatrixRef over its storage.
 */
template<typename T>
[[nodiscard]] StridedMatrixRef<const T> ref(const Eigen::Matrix<T, Eigen::Dynamic, Eigen::Dynamic>& m) noexcept
{
    return StridedMatrixRef<const T>::columnMajor(m.data(), static_cast<std::size_t>(m.rows()),
                                                  static_cast<std::size_t>(m.cols()));
}

//=============================================================================================================
/**
 * Reads samples into an Eigen matrix, resizing it only when its shape differs (so a reused matrix does
 * not allocate).
 *
 * @param[in] reader    The reader.
 * @param[in] samples   Samples per channel.
 * @param[out] out      Destination, channels x samples.
 * @param[in] timeout   Maximum wait.
 * @param[in] scaling   Raw or physical values.
 *
 * @return Position and loss of the block, or the reader's error.
 */
template<typename T>
[[nodiscard]] StreamExpected<StreamReadResult> read(StreamReader& reader, std::size_t samples,
                                                    Eigen::Matrix<T, Eigen::Dynamic, Eigen::Dynamic>& out,
                                                    std::chrono::nanoseconds timeout,
                                                    SampleScaling scaling = SampleScaling::Physical)
{
    const auto rows = static_cast<Eigen::Index>(reader.channelCount());
    const auto cols = static_cast<Eigen::Index>(samples);
    if (out.rows() != rows || out.cols() != cols) {
        out.resize(rows, cols);
    }
    return reader.read(ref(out), timeout, scaling);
}

//=============================================================================================================
/**
 * Writes all columns of an Eigen matrix to an output stream: reserves, encodes, commits.
 *
 * @param[in] writer    The writer of the output stream.
 * @param[in] in        Source, channels x samples.
 * @param[in] timeout   Maximum wait for space.
 * @param[in] scaling   Raw or physical values.
 *
 * @return Clipping count, or the writer's or encoder's error.
 */
template<typename T>
[[nodiscard]] StreamExpected<SampleEncodeResult> write(StreamWriter& writer,
                                                       const Eigen::Matrix<T, Eigen::Dynamic, Eigen::Dynamic>& in,
                                                       std::chrono::nanoseconds timeout,
                                                       SampleScaling scaling = SampleScaling::Physical)
{
    auto view = writer.beginWrite(static_cast<std::size_t>(in.cols()), timeout);
    if (!view) {
        return view.error();
    }
    SampleConvertOptions options;
    options.scaling = scaling;
    auto result = encode(ref(in), *view, options);
    writer.commit(result ? view->sampleCount() : 0);
    return result;
}

//=============================================================================================================
/**
 * @param[in] v   Position or direction x, y, z, as DigitizedPoint and PolhemusCoregistration use them.
 *
 * @return The vector as Eigen type.
 *
 * @since 3.0.0
 */
[[nodiscard]] inline Eigen::Vector3f to_eigen(const std::array<float, 3>& v) noexcept
{
    return {v[0], v[1], v[2]};
}

/**
 * @param[in] q   Unit quaternion w, x, y, z, as PolhemusCoregistration and polhemus:// streams use it.
 *
 * @return The quaternion as Eigen type.
 *
 * @since 3.0.0
 */
[[nodiscard]] inline Eigen::Quaternionf to_eigen_quaternion(const std::array<float, 4>& q) noexcept
{
    return {q[0], q[1], q[2], q[3]};
}

/**
 * @param[in] m   Homogeneous 4x4 transform, column-major, as PolhemusCoregistration returns it.
 *
 * @return The matrix as Eigen type.
 *
 * @since 3.0.0
 */
[[nodiscard]] inline Eigen::Matrix4f to_eigen(const std::array<float, 16>& m) noexcept
{
    return Eigen::Map<const Eigen::Matrix4f>(m.data());
}

/**
 * @param[in] v   An Eigen vector.
 *
 * @return Its x, y, z.
 *
 * @since 3.0.0
 */
[[nodiscard]] inline std::array<float, 3> to_array(const Eigen::Vector3f& v) noexcept
{
    return {v.x(), v.y(), v.z()};
}

/**
 * @param[in] q   An Eigen quaternion.
 *
 * @return Its w, x, y, z.
 *
 * @since 3.0.0
 */
[[nodiscard]] inline std::array<float, 4> to_array(const Eigen::Quaternionf& q) noexcept
{
    return {q.w(), q.x(), q.y(), q.z()};
}

/**
 * @param[in] m   An Eigen 4x4 matrix.
 *
 * @return Its elements, column-major.
 *
 * @since 3.0.0
 */
[[nodiscard]] inline std::array<float, 16> to_array(const Eigen::Matrix4f& m) noexcept
{
    std::array<float, 16> out{};
    Eigen::Map<Eigen::Matrix4f>(out.data()) = m;
    return out;
}

} // namespace mne

#endif // ACQ_EIGEN_ADAPTERS_H
