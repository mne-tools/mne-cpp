//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inference_model.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Pure-virtual @ref mne::InferenceModel interface that every mne_ml inference backend implements.
 *
 * @ref mne::InferenceModel is the polymorphic seam between mne-cpp
 * application code and the underlying runtime that actually executes a
 * graph (ONNX Runtime today, potentially LibTorch or a native kernel
 * tomorrow). The interface intentionally exposes only a few operations
 * - @c predict, @c save, @c load, the @c modelType / @c taskType
 * descriptors and the exporter's @c metadata - so any backend can be slotted in without leaking
 * runtime-specific types into the public API.
 *
 * Backends are registered explicitly with @ref mne::InferenceBackendRegistry
 * (mne_ml_onnx: @c register_onnx_backend()), so libraries such as mne_inv
 * load models through this interface without linking a runtime.
 *
 * Inputs and outputs flow through @ref mne::InferenceTensor, the shared
 * N-dimensional float32 carrier, which gives ONNX Runtime a zero-copy
 * path into its own tensor representation while keeping Eigen-based
 * pre/post-processing in mne-cpp idiomatic. Implementations are
 * shared through @c std::shared_ptr, so
 * models can be parked on UI threads and invoked from worker threads
 * without ownership questions.
 */

#ifndef ML_INFERENCE_MODEL_H
#define ML_INFERENCE_MODEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bound_inference.h"
#include "ml_global.h"
#include "ml_types.h"
#include "inference_tensor.h"
#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Backend-agnostic inference interface: load, predict, save plus model/task descriptors.
 *
 * @snippet ex_ml/main.cpp onnx_model_usage
 */
class MLSHARED_EXPORT InferenceModel
{
public:
    //=========================================================================================================
    /**
     * Virtual destructor.
     */
    virtual ~InferenceModel() = default;

    //=========================================================================================================
    /**
     * Run inference on the given input tensor.
     *
     * @param[in] input   The input data.
     * @return The prediction result.
     */
    virtual InferenceTensor predict(const InferenceTensor& input) const = 0;

    //=========================================================================================================
    /**
     * Serialise the model to disk.
     *
     * @param[in] path   File path.
     * @return True if successful.
     */
    virtual bool save(const std::string& path) const = 0;

    //=========================================================================================================
    /**
     * Load a model from disk.
     *
     * @param[in] path   File path.
     * @return True if successful.
     */
    virtual bool load(const std::string& path) = 0;

    //=========================================================================================================
    /**
     * @return Human-readable model type name.
     */
    virtual std::string modelType() const = 0;

    //=========================================================================================================
    /**
     * @return The task type this model is configured for.
     */
    virtual ModelTask taskType() const = 0;

    //=========================================================================================================
    /**
     * A value stored with the model by the program that exported it (ONNX custom metadata, for example).
     *
     * @param[in] key   Metadata key.
     * @return The value stored under @p key, or an empty string if the model has none.
     * @since 3.0.0
     */
    virtual std::string metadata(const std::string& key) const
    {
        static_cast<void>(key);
        return {};
    }

    //=========================================================================================================
    /**
     * @return The inputs of the loaded model with their declared shapes and element types; none if the model is
     *         not loaded or the backend does not describe them.
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::vector<TensorPort> input_ports() const
    {
        return {};
    }

    //=========================================================================================================
    /**
     * @return The outputs of the loaded model with their declared shapes and element types; none if the model is
     *         not loaded or the backend does not describe them.
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::vector<TensorPort> output_ports() const
    {
        return {};
    }

    //=========================================================================================================
    /**
     * Binds caller-owned buffers to inputs and outputs of the model, for BoundInference::run() per block; the
     * prepare step of per-block inference, which may allocate. Every input of the model and at least one output
     * are bound; outputs that are not bound are not fetched. The result is independent of this model object, which
     * may be destroyed before it.
     *
     * @param[in] inputs      One buffer per input of the model, shapes fixed.
     * @param[in] outputs     Buffers of the outputs to keep, shapes fixed.
     * @param[in] placement   Threads of the execution provider.
     *
     * @return The bound model, or ErrorCode::Unsupported if the backend cannot bind buffers, ErrorCode::Format if a
     *         name, shape or element type does not match the model or no output is bound.
     * @since 3.0.0
     */
    [[nodiscard]] virtual Expected<std::unique_ptr<BoundInference>> bind(std::span<const TensorBinding> inputs, std::span<const TensorBinding> outputs,
                                                                         const InferencePlacement& placement) const
    {
        static_cast<void>(inputs);
        static_cast<void>(outputs);
        static_cast<void>(placement);
        return fail(ErrorCode::Unsupported, "the {} backend cannot bind buffers", modelType());
    }
};

} // namespace mne

#endif // ML_INFERENCE_MODEL_H
