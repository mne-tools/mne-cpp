//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     math_global.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Export macro and lightweight dense matrix declarations of mne_math.
 *
 * @c MATHSHARED_EXPORT marks the public symbols: exported when building the shared library, imported by
 * its clients, and empty in a static build (@c STATICBUILD).
 */

#ifndef MATH_GLOBAL_H
#define MATH_GLOBAL_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <concepts>
#include <cstddef>
#include <mdspan>
#include <span>

//=============================================================================================================
// DEFINES
//=============================================================================================================

#if defined(STATICBUILD)
#define MATHSHARED_EXPORT
#elif defined(_WIN32)
#if defined(MNE_MATH_LIBRARY)
#define MATHSHARED_EXPORT __declspec(dllexport) /**< Exported when building the shared library. */
#else
#define MATHSHARED_EXPORT __declspec(dllimport) /**< Imported by clients of the shared library. */
#endif
#else
#define MATHSHARED_EXPORT __attribute__((visibility("default"))) /**< Default visibility on ELF/Mach-O. */
#endif

// Exported classes hold Eigen and standard-library members and share their ABI with clients built by the same
// compiler, so MSVC's warnings about members and bases without dll-interface do not apply (Qt disables them alike).
#if defined(_MSC_VER)
#pragma warning(disable : 4251 4275)
#endif

namespace mne
{

/** Borrowed contiguous columns. Element [r,c] lives at r + c * extent(0). The owner must outlive the view. @since 3.0.0 */
template<typename T>
using MatrixView = std::mdspan<T, std::dextents<std::size_t, 2>, std::layout_left>;

/** Borrowed unit-stride vector. @since 3.0.0 */
template<typename T>
using VectorView = std::span<T>;

/** Scalars with compiled offline arithmetic. @since 3.0.0 */
template<typename T>
concept ArithmeticScalar = std::same_as<T, float> || std::same_as<T, double> || std::same_as<T, std::complex<double>>;

// Include matrix.h when constructing or accessing an owning matrix.
template<typename T>
requires(ArithmeticScalar<T> || std::same_as<T, int>) class Matrix;

} // namespace mne

#endif // MATH_GLOBAL_H
