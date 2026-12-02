//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tensor.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Implementation of @ref mne::Tensor including row-major/Eigen interop and shared-buffer reshape.
 *
 * The translation unit keeps the storage rule in one place: every
 * owning constructor allocates a @c std::shared_ptr<std::vector<float>>
 * sized from the product of the shape, copies (or moves) the caller's
 * buffer in, and points @c m_data at the shared vector. The static
 * @ref mne::Tensor::view factory bypasses that allocation and
 * leaves @c m_storage null so @ref mne::Tensor::isView can still
 * distinguish the two cases later.
 *
 * Eigen interop is handled with @c Eigen::Map: row-major maps over the
 * tensor's own buffer for in-place access, and assignment from a
 * column-major @c MatrixXf / @c MatrixXd transposes the layout in a
 * single Eigen expression. @ref mne::Tensor::reshape simply
 * clones the @c shared_ptr and rewrites the shape vector, which is why
 * any number of reshaped or sliced tensors can share one allocation
 * without lifetime headaches.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "tensor.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstring>
#include <numeric>
#include <stdexcept>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// STATIC HELPERS
//=============================================================================================================

int64_t Tensor::computeSize(const std::vector<int64_t>& shape)
{
    // An empty shape is a scalar with one element, as in ONNX and NumPy
    return std::accumulate(shape.begin(), shape.end(),
                           int64_t(1), std::multiplies<int64_t>());
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Tensor::Tensor()
: m_storage(nullptr)
, m_data(nullptr)
, m_shape()
, m_size(0)
{
}

//=============================================================================================================

Tensor::Tensor(std::vector<float>&& data, std::vector<int64_t> shape)
: m_shape(std::move(shape))
, m_size(computeSize(m_shape))
{
    if (static_cast<int64_t>(data.size()) != m_size) {
        throw std::invalid_argument("Tensor: buffer size does not match shape");
    }
    m_storage = std::make_shared<std::vector<float>>(std::move(data));
    m_data = m_storage->data();
}

//=============================================================================================================

Tensor::Tensor(const float* data, std::vector<int64_t> shape)
: m_shape(std::move(shape))
, m_size(computeSize(m_shape))
{
    m_storage = std::make_shared<std::vector<float>>(data, data + m_size);
    m_data = m_storage->data();
}

//=============================================================================================================

Tensor::Tensor(const MatrixXf& mat)
: m_shape({mat.rows(), mat.cols()})
, m_size(mat.size())
{
    m_storage = std::make_shared<std::vector<float>>(static_cast<size_t>(m_size));
    m_data = m_storage->data();
    // Copy column-major Eigen → row-major contiguous storage (one memop)
    Map<RowMajorMatrixXf>(m_data, mat.rows(), mat.cols()) = mat;
}

//=============================================================================================================

Tensor::Tensor(const MatrixXd& mat)
: m_shape({mat.rows(), mat.cols()})
, m_size(mat.size())
{
    m_storage = std::make_shared<std::vector<float>>(static_cast<size_t>(m_size));
    m_data = m_storage->data();
    Map<RowMajorMatrixXf>(m_data, mat.rows(), mat.cols()) = mat.cast<float>();
}

//=============================================================================================================

Tensor Tensor::view(float* data, std::vector<int64_t> shape)
{
    Tensor t;
    t.m_shape = std::move(shape);
    t.m_size = computeSize(t.m_shape);
    t.m_storage = nullptr; // non-owning
    t.m_data = data;
    return t;
}

//=============================================================================================================

Tensor Tensor::fromBuffer(const float* data, int rows, int cols)
{
    return Tensor(data, {static_cast<int64_t>(rows), static_cast<int64_t>(cols)});
}

//=============================================================================================================

int Tensor::ndim() const
{
    return static_cast<int>(m_shape.size());
}

//=============================================================================================================

int64_t Tensor::size() const
{
    return m_size;
}

//=============================================================================================================

const std::vector<int64_t>& Tensor::shape() const
{
    return m_shape;
}

//=============================================================================================================

int64_t Tensor::shape(int dim) const
{
    if (dim < 0)
        dim += ndim();
    assert(dim >= 0 && dim < ndim());
    return m_shape[static_cast<size_t>(dim)];
}

//=============================================================================================================

int Tensor::rows() const
{
    assert(ndim() >= 1);
    return static_cast<int>(m_shape[0]);
}

//=============================================================================================================

int Tensor::cols() const
{
    assert(ndim() >= 2);
    return static_cast<int>(m_shape[1]);
}

//=============================================================================================================

float* Tensor::data()
{
    return m_data;
}

//=============================================================================================================

const float* Tensor::data() const
{
    return m_data;
}

//=============================================================================================================

Tensor::RowMajorMatrixMap Tensor::matrix()
{
    assert(ndim() == 2);
    return RowMajorMatrixMap(m_data, rows(), cols());
}

//=============================================================================================================

Tensor::ConstRowMajorMatrixMap Tensor::matrix() const
{
    assert(ndim() == 2);
    return ConstRowMajorMatrixMap(m_data, rows(), cols());
}

//=============================================================================================================

MatrixXf Tensor::toMatrixXf() const
{
    assert(ndim() == 2);
    // Assign row-major map to column-major MatrixXf (Eigen transposes layout)
    return Map<const RowMajorMatrixXf>(m_data, rows(), cols());
}

//=============================================================================================================

MatrixXd Tensor::toMatrixXd() const
{
    assert(ndim() == 2);
    return Map<const RowMajorMatrixXf>(m_data, rows(), cols()).cast<double>();
}

//=============================================================================================================

Tensor Tensor::reshape(std::vector<int64_t> newShape) const
{
    int64_t newSize = computeSize(newShape);
    if (newSize != m_size) {
        throw std::invalid_argument("Tensor::reshape: new shape size differs from current");
    }

    Tensor t;
    t.m_storage = m_storage; // share ownership (or null for views)
    t.m_data = m_data;
    t.m_shape = std::move(newShape);
    t.m_size = newSize;
    return t;
}

//=============================================================================================================

bool Tensor::isView() const
{
    return m_storage == nullptr && m_data != nullptr;
}

//=============================================================================================================

bool Tensor::empty() const
{
    return m_size == 0;
}
