//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tiled_product.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    add_tiled_product(): a matrix product added into its result without allocating, for real-time threads.
 *
 * Eigen's general matrix product packs its operands into buffers that it allocates on the heap once they exceed
 * EIGEN_STACK_ALLOCATION_LIMIT. add_tiled_product() forms the product tile by tile, each tile small enough for the
 * packing buffers to stay on the stack, so per-block operators (inverse kernels, SSP and SPHARA projectors) can be
 * applied on a real-time thread (T14.2).
 */

#ifndef MATH_TILED_PRODUCT_H
#define MATH_TILED_PRODUCT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/realtime.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** Side of the tiles add_tiled_product() multiplies; Eigen packs a tile's two operands on the stack (32 kB each). @since 3.0.0 */
inline constexpr Eigen::Index kProductTile = 64;

MNE_NONBLOCKING_UNCHECKED_BEGIN
//=============================================================================================================
/**
 * result += lhs * rhs, tile by tile, without allocating: the real-time counterpart of
 * result.noalias() += lhs * rhs. The sums of a tile are those of Eigen's product, so the result differs from the
 * untiled product only in the order in which the tiles are added (rounding).
 *
 * @param[in, out] result   lhs.rows() by rhs.cols(); the product is added to it.
 * @param[in] lhs           Left operand.
 * @param[in] rhs           Right operand, lhs.cols() rows.
 *
 * @snippet ex_engine_streams/main.cpp noise_reduction_usage
 *
 * @since 3.0.0
 */
template<typename Result, typename Lhs, typename Rhs>
void add_tiled_product(Result&& result, const Lhs& lhs, const Rhs& rhs) noexcept MNE_NONBLOCKING
{
    for (Eigen::Index i = 0; i < lhs.rows(); i += kProductTile) {
        const Eigen::Index rows = std::min(kProductTile, lhs.rows() - i);
        for (Eigen::Index j = 0; j < rhs.cols(); j += kProductTile) {
            const Eigen::Index cols = std::min(kProductTile, rhs.cols() - j);
            for (Eigen::Index k = 0; k < lhs.cols(); k += kProductTile) {
                const Eigen::Index depth = std::min(kProductTile, lhs.cols() - k);
                result.block(i, j, rows, cols).noalias() += lhs.block(i, k, rows, depth) * rhs.block(k, j, depth, cols);
            }
        }
    }
}
MNE_NONBLOCKING_UNCHECKED_END

} // namespace mne

#endif // MATH_TILED_PRODUCT_H
