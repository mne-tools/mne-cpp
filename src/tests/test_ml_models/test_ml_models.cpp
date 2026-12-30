//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_ml_models.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for the ML library: InferenceTensor, RobustScaler and the ONNX backend (ONNXModel) and its registration.
 *
 * The registry, the backend descriptions and the variant chooser are tested Qt-free in test_ml_inference_backends.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/math/matrix.h>
#include <mne/ml/inference_backend_registry.h>
#include <mne/ml/inference_model.h>
#include <mne/ml/inference_tensor.h>
#include <mne/ml/robust_scaler.h>
#ifdef MNE_USE_ONNXRUNTIME
#include <mne/ml/backends/onnx/ml_onnx.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <type_traits>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

class TestMlModels
{
public:
#ifdef MNE_USE_ONNXRUNTIME
    void testOnnxModelConstruction();
    void testOnnxModelNotLoaded();
    void testOnnxModelLoadNonexistent();
    void testOnnxBackendRegistration();
#endif
    void testTensor();
    void testChannelScaling();
};

//=============================================================================================================

#ifdef MNE_USE_ONNXRUNTIME
void TestMlModels::testOnnxModelConstruction()
{
    ONNXModel model;
    MNE_VERIFY(!model.isLoaded());
}

//=============================================================================================================

void TestMlModels::testOnnxModelNotLoaded()
{
    ONNXModel model;
    MNE_VERIFY(!model.isLoaded());

    Matrix<float> mat(1, 10);
    InferenceTensor input(mat);
    MNE_VERIFY_THROWS_EXCEPTION(std::runtime_error, static_cast<void>(model.predict(input)));
}

//=============================================================================================================

void TestMlModels::testOnnxModelLoadNonexistent()
{
    ONNXModel model;
    MNE_VERIFY(!model.load("/nonexistent/model.onnx"));
    MNE_VERIFY(!model.isLoaded());
}

//=============================================================================================================

void TestMlModels::testOnnxBackendRegistration()
{
    // Before registration no backend loads .onnx files; registering twice keeps the first registration
    const bool registeredBefore = InferenceBackendRegistry::instance().contains("onnx");
    MNE_VERIFY(!registeredBefore);
    MNE_VERIFY(InferenceBackendRegistry::instance().load("/nonexistent/model.onnx").error().code == ErrorCode::Unsupported);
    MNE_VERIFY(register_onnx_backend());
    MNE_VERIFY(register_onnx_backend());
    MNE_COMPARE(InferenceBackendRegistry::instance().create("onnx")->modelType(), std::string("onnx"));
    MNE_VERIFY(InferenceBackendRegistry::instance().load("/nonexistent/model.onnx").error().code == ErrorCode::Io);
}
#endif

//=============================================================================================================

void TestMlModels::testTensor()
{
    // Row-major storage of a column-major matrix, negative dimension indices, and reshaping in place
    const double columns[]{1, 4, 2, 5, 3, 6};
    const float rows[]{1, 2, 3, 4, 5, 6};
    const InferenceTensor owned(MatrixView<const double>(columns, 2, 3));
    const auto read = owned.matrix();
    static_assert(std::is_same_v<decltype(read[0, 0]), const float&>);
    MNE_COMPARE(read.extent(0), std::size_t(2));
    MNE_COMPARE(read.extent(1), std::size_t(3));
    MNE_COMPARE(read.stride(0), std::size_t(3));
    MNE_COMPARE(read.stride(1), std::size_t(1));
    MNE_VERIFY(std::equal(std::begin(rows), std::end(rows), owned.data()));
    const auto doubles = owned.toDoubleMatrix();
    MNE_VERIFY(std::equal(std::begin(columns), std::end(columns), doubles.data_handle()));
    auto floats = owned.toFloatMatrix();
    MNE_COMPARE(floats.view().stride(1), std::size_t(2));
    MNE_VERIFY(std::equal(std::begin(columns), std::end(columns), floats.data_handle()));
    const auto reshaped = InferenceTensor(floats).reshape({3, 2});
    floats[0, 0] = -1.0f;
    MNE_VERIFY(std::equal(std::begin(rows), std::end(rows), reshaped.data()));
    MNE_COMPARE((reshaped.matrix()[1, 0]), 3.0f);
    MNE_COMPARE(owned.shape(-1), int64_t(3));
    MNE_VERIFY(!owned.isView());
    const InferenceTensor flat = owned.reshape({6});
    MNE_COMPARE(flat.ndim(), 1);
    MNE_COMPARE(flat.data(), owned.data());
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, static_cast<void>(owned.reshape({4})));
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, InferenceTensor(std::vector<float>(5), {2, 3}));

    // A borrowed acquisition block tracks buffer reuse; its saved copy must keep the old channel order.
    std::vector<float> buffer{1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
    InferenceTensor view = InferenceTensor::view(buffer.data(), {2, 3});
    const auto snapshot = InferenceTensor::fromBuffer(view.data(), view.rows(), view.cols());
    MNE_VERIFY(view.isView() && !snapshot.isView());
    view.matrix()[1, 0] = 7.0f;
    MNE_COMPARE(buffer[3], 7.0f);
    MNE_COMPARE((snapshot.matrix()[1, 0]), 4.0f);
    const auto restored = snapshot.toDoubleMatrix();
    MNE_VERIFY(std::equal(std::begin(columns), std::end(columns), restored.data_handle()));

    // A scalar (shape []) holds one element, as in ONNX and NumPy; only a default tensor is empty
    const InferenceTensor scalar(std::vector<float>{2.5f}, {});
    MNE_COMPARE(scalar.ndim(), 0);
    MNE_COMPARE(scalar.size(), int64_t(1));
    MNE_VERIFY(!scalar.empty());
    MNE_COMPARE(scalar.data()[0], 2.5f);
    MNE_VERIFY(InferenceTensor().empty());
    MNE_VERIFY(!InferenceTensor().isView());
}

//=============================================================================================================

void TestMlModels::testChannelScaling()
{
    // Column-major channels: unsorted samples with a NaN, a constant, and sub-threshold IQR.
    constexpr double eps = std::numeric_limits<double>::epsilon();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double samples[]{10, 7, 1, 2, 7, 1 + eps, nan, 7, 1 + 2 * eps, 4, 7, 1 + 3 * eps};
    RobustScaler scaler;
    const auto scaled = scaler.fitTransform(MatrixView<const double>(samples, 3, 4));
    MNE_COMPARE(scaled.extent(0), std::size_t(3));
    MNE_COMPARE(scaled.extent(1), std::size_t(4));
    // [2, 4, 10] has quartiles 3 and 7. Constant and near-constant channels are only centered.
    MNE_COMPARE(scaler.center()[0], 4.0);
    MNE_COMPARE(scaler.scale()[0], 4.0);
    MNE_COMPARE(scaler.scale()[1], 1.0);
    MNE_COMPARE(scaler.scale()[2], 1.0);
    MNE_VERIFY((scaled[0, 0] == 1.5 && scaled[0, 1] == -0.5 && std::isnan(scaled[0, 2]) && scaled[0, 3] == 0.0));
    MNE_VERIFY((scaled[1, 0] == 0.0 && scaled[2, 3] - scaled[2, 0] == 3 * eps));

    // Transform a different sample count with the same fitted statistics.
    const double next[]{8, 6, 1};
    const auto result = scaler.transform(MatrixView<const double>(next, 3, 1));
    MNE_VERIFY((result[0, 0] == 1.0 && result[1, 0] == -1.0));
}

//=============================================================================================================

// The ONNX functions exist only with ONNX Runtime
#ifdef MNE_USE_ONNXRUNTIME
#define TEST_ML_MODELS_ONNX_FUNCTIONS \
    MNE_TEST(testOnnxModelConstruction), MNE_TEST(testOnnxModelNotLoaded), MNE_TEST(testOnnxModelLoadNonexistent), MNE_TEST(testOnnxBackendRegistration),
#else
#define TEST_ML_MODELS_ONNX_FUNCTIONS
#endif

MNE_TEST_MAIN(TestMlModels, TEST_ML_MODELS_ONNX_FUNCTIONS MNE_TEST(testTensor), MNE_TEST(testChannelScaling))
