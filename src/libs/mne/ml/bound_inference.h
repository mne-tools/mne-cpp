//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bound_inference.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BoundInference runs a model on input and output buffers bound once, for per-block inference.
 *
 * InferenceModel::predict() allocates its result and the runtime's arguments on every call. For a model that runs
 * once per block on a real-time thread, the caller allocates the tensors once, binds them with
 * InferenceModel::bind() (the prepare step), and then calls BoundInference::run() per block, which reads the bound
 * inputs and writes the bound outputs in place. Tensors are row-major, in the element type the model declares:
 * the precision of a model is part of the model (D22). Whether the runtime itself allocates inside run() is the
 * backend's to say (BoundInference::allocation_free()).
 */

#ifndef ML_BOUND_INFERENCE_H
#define ML_BOUND_INFERENCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ml_global.h"
#include <mne/base/realtime.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Element type of a tensor.
 *
 * @since 3.0.0
 */
enum class TensorElement : std::uint8_t
{
    Other = 0,   /**< Any type the bound inference does not handle. */
    Float32 = 1, /**< 32-bit IEEE float. */
    Float64 = 2  /**< 64-bit IEEE float. */
};

//=============================================================================================================
/**
 * @brief An input or output of a model: name, shape and element type.
 *
 * @snippet ex_engine_inference/main.cpp engine_inference_usage
 *
 * @since 3.0.0
 */
struct TensorPort
{
    std::string name{};                           /**< Name in the model. */
    std::vector<std::int64_t> shape{};            /**< Dimensions; -1 for a dimension the model leaves open. */
    TensorElement element = TensorElement::Other; /**< Element type. */
};

//=============================================================================================================
/**
 * @brief A caller-owned buffer bound to an input or output of a model: row-major, of the given shape and type.
 *
 * @snippet ex_engine_inference/main.cpp engine_inference_usage
 *
 * @since 3.0.0
 */
struct TensorBinding
{
    std::string name{};                             /**< Name of the input or output in the model. */
    std::vector<std::int64_t> shape{};              /**< Every dimension fixed. */
    TensorElement element = TensorElement::Float32; /**< Element type; the model's. */
    void* data = nullptr;                           /**< First element; the buffer outlives the bound inference. */
};

//=============================================================================================================
/**
 * @brief Where and how a bound model runs on the CPU: threads of the execution provider and their spinning.
 *
 * @snippet ex_engine_inference/main.cpp engine_inference_usage
 *
 * @since 3.0.0
 */
struct InferencePlacement
{
    int threads = 1;       /**< Threads of the operators; 1 runs the model on the calling thread alone. */
    bool spinning = false; /**< Whether the runtime's worker threads spin while idle (lower latency, a busy core each). */
};

//=============================================================================================================
/**
 * A model bound to buffers by InferenceModel::bind(). run() reads the inputs and writes the outputs in place;
 * nothing else changes between calls, so a stateful model's state is carried by copying a state output into the
 * matching input buffer between runs. Not thread-safe: one run at a time.
 *
 * @brief A model bound to caller-owned input and output buffers; run() per block.
 *
 * @snippet ex_engine_inference/main.cpp engine_inference_usage
 *
 * @since 3.0.0
 */
class MLSHARED_EXPORT BoundInference
{
public:
    virtual ~BoundInference();

    //=========================================================================================================
    /**
     * Runs the model on the bound buffers. Takes no lock and never throws; allocates nothing if
     * allocation_free() says so.
     *
     * @return Whether the model ran; on false the outputs are undefined.
     */
    virtual bool run() noexcept MNE_NONBLOCKING = 0;

    /** @return Whether run() allocates nothing in the runtime as well; false if the runtime is known to allocate per run. */
    [[nodiscard]] virtual bool allocation_free() const noexcept = 0;

    /** @return The placement the model runs with. */
    [[nodiscard]] virtual InferencePlacement placement() const noexcept = 0;

protected:
    BoundInference() = default;
    BoundInference(const BoundInference&) = default;
    BoundInference(BoundInference&&) noexcept = default;
    BoundInference& operator=(const BoundInference&) = default;
    BoundInference& operator=(BoundInference&&) noexcept = default;
};

} // namespace mne

#endif // ML_BOUND_INFERENCE_H
