//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inference_tensor.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    N-dimensional, row-major, reference-counted float32 tensor used as the universal mne_ml data carrier.
 *
 * @ref mne::InferenceTensor is the interchange type that crosses every
 * mne_ml boundary: feature matrices going into a classifier, batched
 * activations between pre-processing and inference, prediction tensors
 * coming back from ONNX Runtime. The storage is contiguous row-major
 * float32 wrapped in a @c std::shared_ptr so copies and reshapes
 * share storage; a non-owning @c view borrows an external row-major
 * CPU buffer. Two-dimensional matrix inputs and outputs keep the same
 * indices while copying between column-major and row-major storage.
 */

#ifndef ML_INFERENCE_TENSOR_H
#define ML_INFERENCE_TENSOR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ml_global.h"
#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <mdspan>
#include <memory>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief N-dimensional row-major float32 tensor with shared or borrowed storage.
 *
 * The last index varies fastest. Copies and reshapes share the buffer;
 * matrix() borrows it, while toFloatMatrix() and toDoubleMatrix() return
 * independent column-major matrices with the same rows and columns.
 * Include <mne/math/matrix.h> to use the owning results.
 *
 * @snippet ex_ml/main.cpp tensor_usage
 */
class MLSHARED_EXPORT InferenceTensor
{
public:
    /** Borrowed C-order view of a two-dimensional tensor. @since 3.0.0 */
    template<typename T>
    using RowMajorView = std::mdspan<T, std::dextents<std::size_t, 2>, std::layout_right>;

    //=========================================================================================================
    /**
     * Default constructor – creates an empty 0-element tensor with shape {}.
     */
    InferenceTensor();

    //=========================================================================================================
    /**
     * Construct from a moved data buffer and an arbitrary shape.
     * The buffer size must equal the product of shape elements.
     *
     * @param[in] data   Flat float32 buffer (row-major order). Moved in.
     * @param[in] shape  Dimension sizes (e.g. {batch, seq, features}).
     */
    InferenceTensor(std::vector<float>&& data, std::vector<int64_t> shape);

    //=========================================================================================================
    /**
     * Construct by copying from a raw pointer and a shape.
     *
     * @param[in] data   Pointer to contiguous float32 data (row-major).
     * @param[in] shape  Dimension sizes.
     */
    InferenceTensor(const float* data, std::vector<int64_t> shape);

    //=========================================================================================================
    /**
     * Copy a column-major matrix into row-major float32 storage without changing its shape.
     *
     * @param[in] mat Source matrix. Double values are rounded to float on input.
     * @since 3.0.0
     */
    explicit InferenceTensor(MatrixView<const float> mat);
    /**
     * Copy a double matrix into row-major float32 storage without changing its shape.
     * @param[in] mat Source matrix in column-major order.
     * @since 3.0.0
     */
    explicit InferenceTensor(MatrixView<const double> mat);

    //=========================================================================================================
    /**
     * Create a non-owning view over external mutable memory.
     * The caller is responsible for keeping the buffer alive for the
     * lifetime of this tensor (and any copies / reshapes derived from it).
     *
     * @param[in] data   Pointer to external float32 data (row-major).
     * @param[in] shape  Dimension sizes.
     * @return A non-owning InferenceTensor.
     */
    static InferenceTensor view(float* data, std::vector<int64_t> shape);

    //=========================================================================================================
    /**
     * Copy raw data into a new owning tensor (legacy 2-D helper).
     *
     * @param[in] data   Pointer to row-major float data.
     * @param[in] rows   Number of rows.
     * @param[in] cols   Number of columns.
     * @return Newly constructed tensor with shape {rows, cols}.
     */
    static InferenceTensor fromBuffer(const float* data, int rows, int cols);

    //  --- shape access -------------------------------------------------------

    //=========================================================================================================
    /**
     * @return Number of dimensions.
     */
    int ndim() const;

    //=========================================================================================================
    /**
     * @return Total number of elements (product of all dimensions).
     */
    int64_t size() const;

    //=========================================================================================================
    /**
     * @return Const reference to the full shape vector.
     */
    const std::vector<int64_t>& shape() const;

    //=========================================================================================================
    /**
     * @param[in] dim   Dimension index (negative indices count from the end).
     * @return Size of the requested dimension.
     */
    int64_t shape(int dim) const;

    //=========================================================================================================
    /**
     * 2-D convenience — equivalent to shape(0). Asserts ndim >= 1.
     * @return Number of rows.
     */
    int rows() const;

    //=========================================================================================================
    /**
     * 2-D convenience — equivalent to shape(1). Asserts ndim >= 2.
     * @return Number of columns.
     */
    int cols() const;

    //  --- raw data access (zero-copy) ----------------------------------------

    //=========================================================================================================
    /**
     * @return Mutable pointer to the contiguous float32 buffer.
     */
    float* data();

    //=========================================================================================================
    /**
     * @return Const pointer to the contiguous float32 buffer.
     */
    const float* data() const;

    //=========================================================================================================
    /**
     * Borrow the row-major buffer of a 2-D tensor. The underlying storage must outlive the view.
     *
     * @return A mutable or read-only view, with strides {columns, 1}.
     * @since 3.0.0
     */
    [[nodiscard]] RowMajorView<float> matrix() &;
    /**
     * @return A read-only view of the row-major buffer of this 2-D tensor.
     * @since 3.0.0
     */
    [[nodiscard]] RowMajorView<const float> matrix() const&;
    RowMajorView<const float> matrix() const&& = delete;

    /** @return A column-major float copy of this 2-D tensor. @since 3.0.0 */
    [[nodiscard]] Matrix<float> toFloatMatrix() const;
    /** @return A column-major double copy of this 2-D tensor. @since 3.0.0 */
    [[nodiscard]] Matrix<double> toDoubleMatrix() const;

    //  --- reshape / query ----------------------------------------------------

    //=========================================================================================================
    /**
     * Return a tensor that shares the same storage but has a different shape.
     * The total element count must be unchanged.  If this tensor owns its
     * data the result shares ownership (reference-counted).  If this tensor
     * is a view, the result is also a view into the same external buffer.
     *
     * @param[in] newShape   New shape (product must equal size()).
     * @return Reshaped tensor (zero-copy).
     */
    InferenceTensor reshape(std::vector<int64_t> newShape) const;

    //=========================================================================================================
    /**
     * @return True if this tensor does not own its data buffer.
     */
    bool isView() const;

    //=========================================================================================================
    /**
     * @return True if the tensor contains zero elements.
     */
    bool empty() const;

private:
    static int64_t computeSize(const std::vector<int64_t>& shape);

    std::shared_ptr<std::vector<float>> m_storage; /**< Ref-counted owned buffer (null for views). */
    float* m_data = nullptr;                       /**< Always points to valid data (owned or external). */
    std::vector<int64_t> m_shape;                  /**< Dimension sizes. */
    int64_t m_size = 0;                            /**< Cached total element count. */
};

} // namespace mne

#endif // ML_INFERENCE_TENSOR_H
