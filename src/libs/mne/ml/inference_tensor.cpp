//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inference_tensor.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Shared tensor storage and shape-preserving conversion between C and Fortran order.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inference_tensor.h"
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cassert>
#include <functional>
#include <numeric>
#include <stdexcept>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// STATIC HELPERS
//=============================================================================================================

namespace
{

template<typename T>
std::vector<float> row_major_copy(MatrixView<const T> mat)
{
    std::vector<float> result(mat.size());
    for (std::size_t row = 0; row < mat.extent(0); ++row) {
        for (std::size_t col = 0; col < mat.extent(1); ++col) {
            result[row * mat.extent(1) + col] = static_cast<float>(mat[row, col]);
        }
    }
    return result;
}

template<typename T>
Matrix<T> column_major_copy(InferenceTensor::RowMajorView<const float> mat)
{
    Matrix<T> result(mat.extent(0), mat.extent(1));
    for (std::size_t col = 0; col < mat.extent(1); ++col) {
        for (std::size_t row = 0; row < mat.extent(0); ++row) {
            result[row, col] = mat[row, col];
        }
    }
    return result;
}

} // namespace

int64_t InferenceTensor::computeSize(const std::vector<int64_t>& shape)
{
    // An empty shape is a scalar with one element, as in ONNX and NumPy
    return std::accumulate(shape.begin(), shape.end(),
                           int64_t(1), std::multiplies<int64_t>());
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

InferenceTensor::InferenceTensor()
: m_storage(nullptr)
, m_data(nullptr)
, m_shape()
, m_size(0)
{
}

//=============================================================================================================

InferenceTensor::InferenceTensor(std::vector<float>&& data, std::vector<int64_t> shape)
: m_shape(std::move(shape))
, m_size(computeSize(m_shape))
{
    if (static_cast<int64_t>(data.size()) != m_size) {
        throw std::invalid_argument("InferenceTensor: buffer size does not match shape");
    }
    m_storage = std::make_shared<std::vector<float>>(std::move(data));
    m_data = m_storage->data();
}

//=============================================================================================================

InferenceTensor::InferenceTensor(const float* data, std::vector<int64_t> shape)
: m_shape(std::move(shape))
, m_size(computeSize(m_shape))
{
    m_storage = std::make_shared<std::vector<float>>(data, data + m_size);
    m_data = m_storage->data();
}

//=============================================================================================================

InferenceTensor::InferenceTensor(MatrixView<const float> mat)
: InferenceTensor(row_major_copy(mat), {static_cast<int64_t>(mat.extent(0)), static_cast<int64_t>(mat.extent(1))})
{
}

//=============================================================================================================

InferenceTensor::InferenceTensor(MatrixView<const double> mat)
: InferenceTensor(row_major_copy(mat), {static_cast<int64_t>(mat.extent(0)), static_cast<int64_t>(mat.extent(1))})
{
}

//=============================================================================================================

InferenceTensor InferenceTensor::view(float* data, std::vector<int64_t> shape)
{
    InferenceTensor t;
    t.m_shape = std::move(shape);
    t.m_size = computeSize(t.m_shape);
    t.m_storage = nullptr; // non-owning
    t.m_data = data;
    return t;
}

//=============================================================================================================

InferenceTensor InferenceTensor::fromBuffer(const float* data, int rows, int cols)
{
    return InferenceTensor(data, {static_cast<int64_t>(rows), static_cast<int64_t>(cols)});
}

//=============================================================================================================

int InferenceTensor::ndim() const
{
    return static_cast<int>(m_shape.size());
}

//=============================================================================================================

int64_t InferenceTensor::size() const
{
    return m_size;
}

//=============================================================================================================

const std::vector<int64_t>& InferenceTensor::shape() const
{
    return m_shape;
}

//=============================================================================================================

int64_t InferenceTensor::shape(int dim) const
{
    if (dim < 0)
        dim += ndim();
    assert(dim >= 0 && dim < ndim());
    return m_shape[static_cast<size_t>(dim)];
}

//=============================================================================================================

int InferenceTensor::rows() const
{
    assert(ndim() >= 1);
    return static_cast<int>(m_shape[0]);
}

//=============================================================================================================

int InferenceTensor::cols() const
{
    assert(ndim() >= 2);
    return static_cast<int>(m_shape[1]);
}

//=============================================================================================================

float* InferenceTensor::data()
{
    return m_data;
}

//=============================================================================================================

const float* InferenceTensor::data() const
{
    return m_data;
}

//=============================================================================================================

InferenceTensor::RowMajorView<float> InferenceTensor::matrix() &
{
    assert(ndim() == 2);
    return RowMajorView<float>(m_data, static_cast<std::size_t>(m_shape[0]), static_cast<std::size_t>(m_shape[1]));
}

//=============================================================================================================

InferenceTensor::RowMajorView<const float> InferenceTensor::matrix() const&
{
    assert(ndim() == 2);
    return RowMajorView<const float>(m_data, static_cast<std::size_t>(m_shape[0]), static_cast<std::size_t>(m_shape[1]));
}

//=============================================================================================================

Matrix<float> InferenceTensor::toFloatMatrix() const
{
    return column_major_copy<float>(matrix());
}

//=============================================================================================================

Matrix<double> InferenceTensor::toDoubleMatrix() const
{
    return column_major_copy<double>(matrix());
}

//=============================================================================================================

InferenceTensor InferenceTensor::reshape(std::vector<int64_t> newShape) const
{
    int64_t newSize = computeSize(newShape);
    if (newSize != m_size) {
        throw std::invalid_argument("InferenceTensor::reshape: new shape size differs from current");
    }

    InferenceTensor t;
    t.m_storage = m_storage; // share ownership (or null for views)
    t.m_data = m_data;
    t.m_shape = std::move(newShape);
    t.m_size = newSize;
    return t;
}

//=============================================================================================================

bool InferenceTensor::isView() const
{
    return m_storage == nullptr && m_data != nullptr;
}

//=============================================================================================================

bool InferenceTensor::empty() const
{
    return m_size == 0;
}
