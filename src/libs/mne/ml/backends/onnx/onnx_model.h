//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     onnx_model.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    ONNX Runtime backed @ref mne::InferenceModel implementation for loading and evaluating @c .onnx graphs.
 *
 * @ref mne::ONNXModel is the ONNX Runtime backend of mne_ml, in the library mne_ml_onnx, the only library that
 * links ONNX Runtime: load any model exported to the ONNX format - from PyTorch,
 * scikit-learn (via @c skl2onnx), TensorFlow, or hand-crafted - and
 * predict on @ref mne::InferenceTensor inputs without any framework runtime
 * other than ONNX Runtime itself. The class owns the @c Ort::Session,
 * a reusable CPU @c Ort::MemoryInfo, and the cached input/output node
 * names and shapes so per-call overhead stays minimal.
 *
 * Each @c predict wraps the input tensor's row-major float buffer in
 * an @c Ort::Value zero-copy, dispatches @c Session::Run, and copies
 * the first output tensor into a fresh @ref mne::InferenceTensor; multi-IO
 * graphs are supported by the cached name arrays but the public API
 * intentionally exposes a single-in / single-out shape until a use
 * case requires more. mne_ml_onnx is built only when ONNX Runtime is
 * found (@c USE_ONNXRUNTIME); code that uses models through the
 * @ref mne::InferenceModel interface loads them with
 * @ref mne::InferenceBackendRegistry once @c mne::register_onnx_backend()
 * has run, and gets an error value instead when the backend is missing.
 */

#ifndef ML_ONNX_ONNX_MODEL_H
#define ML_ONNX_ONNX_MODEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ml_onnx_global.h"
#include <mne/ml/inference_model.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARE ORT TYPES
//=============================================================================================================

namespace Ort
{
class Env;
class Session;
class MemoryInfo;
} // namespace Ort

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief @ref InferenceModel backend that runs @c .onnx graphs through ONNX Runtime with a cached CPU session.
 *
 * Registered as the backend "onnx" for @c .onnx files by @c mne::register_onnx_backend().
 *
 * @snippet ex_ml/main.cpp onnx_model_usage
 */
class MLONNXSHARED_EXPORT ONNXModel : public InferenceModel
{
public:
    //=========================================================================================================
    /**
     * Default constructor.
     */
    ONNXModel();

    //=========================================================================================================
    /**
     * Destructor.
     */
    ~ONNXModel() override;

    //=========================================================================================================
    InferenceTensor predict(const InferenceTensor& input) const override;
    bool save(const std::string& path) const override;
    bool load(const std::string& path) override;
    std::string modelType() const override;
    ModelTask taskType() const override;

    //=========================================================================================================
    /**
     * @return True if an ONNX Runtime session has been loaded and is ready for inference.
     */
    bool isLoaded() const;

    //=========================================================================================================
    /**
     * @param[in] key  Custom metadata key stored in the model file.
     * @return The value stored under @p key, or an empty string if the model has none or is not loaded.
     */
    std::string metadata(const std::string& key) const override;

    //=========================================================================================================
    /**
     * @return The inputs of the loaded model with their declared shapes and element types.
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<TensorPort> input_ports() const override;

    //=========================================================================================================
    /**
     * @return The outputs of the loaded model with their declared shapes and element types.
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<TensorPort> output_ports() const override;

    //=========================================================================================================
    /**
     * Creates a session of its own for per-block inference: CPU execution provider with @p placement.threads
     * operator threads (one runs on the caller's thread alone), memory arena and memory pattern on, and the buffers
     * bound once through an ONNX Runtime IoBinding, so run() passes no arguments and copies nothing. ONNX Runtime
     * still allocates inside Run (its execution frame), so BoundInference::allocation_free() is false.
     *
     * @param[in] inputs      One buffer per input of the model.
     * @param[in] outputs     Buffers of the outputs to keep.
     * @param[in] placement   Operator threads and spinning.
     *
     * @return The bound model, or Unsupported (no model loaded), Format (a name, shape or element type that does not
     *         match, no output bound, or an ONNX Runtime error).
     * @since 3.0.0
     */
    [[nodiscard]] Expected<std::unique_ptr<BoundInference>> bind(std::span<const TensorBinding> inputs, std::span<const TensorBinding> outputs,
                                                                 const InferencePlacement& placement) const override;

private:
    static Ort::Env& ortEnv();

    std::string m_modelPath;                          /**< Path to ONNX model file. */
    ModelTask m_taskType = ModelTask::Classification; /**< Task type.               */

    std::unique_ptr<Ort::Session> m_session;         /**< ORT inference session.              */
    std::unique_ptr<Ort::MemoryInfo> m_memoryInfo;   /**< CPU memory info (reused).            */
    std::vector<std::string> m_inputNames;           /**< Cached input node names.             */
    std::vector<std::string> m_outputNames;          /**< Cached output node names.            */
    std::vector<std::vector<int64_t>> m_inputShapes; /**< Cached input node shapes.            */
    std::vector<TensorPort> m_inputPorts;            /**< Inputs with shapes and element types. */
    std::vector<TensorPort> m_outputPorts;           /**< Outputs with shapes and element types. */
};

} // namespace mne

#endif // ML_ONNX_ONNX_MODEL_H
