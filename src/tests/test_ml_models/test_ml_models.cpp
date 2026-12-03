//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_ml_models.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for the ML library: InferenceTensor, InferenceBackendRegistry and the ONNX backend (ONNXModel).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/ml/inference_backend_registry.h>
#include <mne/ml/inference_model.h>
#include <mne/ml/inference_tensor.h>
#ifdef MNE_USE_ONNXRUNTIME
#include <mne/ml/backends/onnx/ml_onnx.h>
#endif

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QObject>
#include <QFile>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================

namespace
{

// A backend that loads files named good.* and predicts its input.
class FakeModel : public InferenceModel
{
public:
    InferenceTensor predict(const InferenceTensor& input) const override
    {
        return input;
    }
    bool save(const std::string& /*path*/) const override
    {
        return false;
    }
    bool load(const std::string& path) override
    {
        return std::filesystem::path(path).stem() == "good";
    }
    std::string modelType() const override
    {
        return "fake";
    }
    ModelTask taskType() const override
    {
        return ModelTask::Regression;
    }
};

} // namespace

//=============================================================================================================

class TestMlModels : public QObject
{
    Q_OBJECT

private slots:
    void testBackendRegistry();
#ifdef MNE_USE_ONNXRUNTIME
    void testOnnxModelConstruction();
    void testOnnxModelNotLoaded();
    void testOnnxModelLoadNonexistent();
    void testOnnxBackendRegistration();
#endif
    void testTensor();
};

//=============================================================================================================

void TestMlModels::testBackendRegistry()
{
    InferenceBackendRegistry& registry = InferenceBackendRegistry::instance();
    QVERIFY(registry.add("fake", {".FAKE"}, [] { return std::make_unique<FakeModel>(); }));
    QVERIFY(!registry.add("fake", {".other"}, [] { return std::make_unique<FakeModel>(); }));
    QVERIFY(!registry.add("", {".x"}, [] { return std::make_unique<FakeModel>(); }));
    QVERIFY(!registry.add("empty", {".x"}, {}));
    QVERIFY(registry.contains("fake"));
    QVERIFY(!registry.contains("empty"));
    const std::vector<std::string> names = registry.names();
    QVERIFY(std::ranges::find(names, "fake") != names.end());
    QCOMPARE(registry.create("fake")->modelType(), std::string("fake"));
    QVERIFY(registry.create("none") == nullptr);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    for (const char* name : {"good.Fake", "bad.fake", "model.unknown"}) {
        QFile file(dir.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
    }
    auto path = [&dir](const char* name) {
        return dir.filePath(name).toStdString();
    };

    // A file no registered backend loads, a missing file and one the backend refuses are errors, not exceptions
    const auto unsupported = registry.load(path("model.unknown"));
    QVERIFY(!unsupported);
    QVERIFY(unsupported.error().code == ErrorCode::Unsupported);
    QVERIFY(std::string(unsupported.error().what()).find("'.unknown'") != std::string::npos);
    const auto missing = registry.load(path("missing.fake"));
    QVERIFY(!missing);
    QVERIFY(missing.error().code == ErrorCode::Io);
    const auto refused = registry.load(path("bad.fake"));
    QVERIFY(!refused);
    QVERIFY(refused.error().code == ErrorCode::Format);

    // Extensions compare case-insensitively; a backend without metadata returns none
    const auto loaded = registry.load(path("good.Fake"));
    QVERIFY(loaded.has_value());
    QCOMPARE((*loaded)->modelType(), std::string("fake"));
    QVERIFY((*loaded)->metadata("classes").empty());
}

//=============================================================================================================

#ifdef MNE_USE_ONNXRUNTIME
void TestMlModels::testOnnxModelConstruction()
{
    ONNXModel model;
    QVERIFY(!model.isLoaded());
}

//=============================================================================================================

void TestMlModels::testOnnxModelNotLoaded()
{
    ONNXModel model;
    QVERIFY(!model.isLoaded());

    MatrixXf mat = MatrixXf::Random(1, 10);
    InferenceTensor input(mat);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, static_cast<void>(model.predict(input)));
}

//=============================================================================================================

void TestMlModels::testOnnxModelLoadNonexistent()
{
    ONNXModel model;
    QVERIFY(!model.load("/nonexistent/model.onnx"));
    QVERIFY(!model.isLoaded());
}

//=============================================================================================================

void TestMlModels::testOnnxBackendRegistration()
{
    // Before registration no backend loads .onnx files; registering twice keeps the first registration
    const bool registeredBefore = InferenceBackendRegistry::instance().contains("onnx");
    QVERIFY(!registeredBefore);
    QVERIFY(InferenceBackendRegistry::instance().load("/nonexistent/model.onnx").error().code == ErrorCode::Unsupported);
    QVERIFY(register_onnx_backend());
    QVERIFY(register_onnx_backend());
    QCOMPARE(InferenceBackendRegistry::instance().create("onnx")->modelType(), std::string("onnx"));
    QVERIFY(InferenceBackendRegistry::instance().load("/nonexistent/model.onnx").error().code == ErrorCode::Io);
}
#endif

//=============================================================================================================

void TestMlModels::testTensor()
{
    // Row-major storage of a column-major matrix, negative dimension indices, and reshaping in place
    MatrixXd mat(2, 3);
    mat << 1, 2, 3, 4, 5, 6;
    const InferenceTensor owned(mat);
    QCOMPARE(owned.data()[1], 2.0f);
    QCOMPARE(owned.shape(-1), int64_t(3));
    QVERIFY(!owned.isView());
    const InferenceTensor flat = owned.reshape({6});
    QCOMPARE(flat.ndim(), 1);
    QCOMPARE(flat.data(), owned.data());
    QVERIFY_THROWS_EXCEPTION(std::invalid_argument, static_cast<void>(owned.reshape({4})));
    QVERIFY_THROWS_EXCEPTION(std::invalid_argument, InferenceTensor(std::vector<float>(5), {2, 3}));

    // A view borrows the buffer
    std::vector<float> buffer{1.0f, 2.0f};
    InferenceTensor view = InferenceTensor::view(buffer.data(), {1, 2});
    QVERIFY(view.isView());
    view.data()[0] = 7.0f;
    QCOMPARE(buffer[0], 7.0f);

    // A scalar (shape []) holds one element, as in ONNX and NumPy; only a default tensor is empty
    const InferenceTensor scalar(std::vector<float>{2.5f}, {});
    QCOMPARE(scalar.ndim(), 0);
    QCOMPARE(scalar.size(), int64_t(1));
    QVERIFY(!scalar.empty());
    QCOMPARE(scalar.data()[0], 2.5f);
    QVERIFY(InferenceTensor().empty());
    QVERIFY(!InferenceTensor().isView());
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestMlModels)
#include "test_ml_models.moc"
