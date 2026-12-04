//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inference_stream.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    InferenceStream runs a model (mne_ml, e.g. ONNX) on every block, with its tensors bound once and its
 *           state carried from block to block.
 */

#ifndef ENGINE_INFERENCE_STREAM_H
#define ENGINE_INFERENCE_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/ml/bound_inference.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class InferenceModel;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Runs a model on each block. prepare() allocates one buffer per tensor of the model and binds them once
 * (InferenceModel::bind(), an ONNX Runtime IoBinding for ONNX models); process() copies the block into the data
 * input, runs the model on the bound buffers, writes the data output to the node's output and copies each state
 * output into its state input, so a recurrent model continues from block to block. The state starts at zero and
 * returns to zero with reset().
 *
 * Tensors: the data input is [1, channels, samples] (channels first, row-major), in the element type the model
 * declares (double or float, D22: the precision of a model is part of the model); the block's samples must equal
 * the bound samples, which are the graph's block length where the model leaves them open. The data output is
 * [1, outputs, samples], written sample by sample, or [1, outputs], one vector per block that the node holds over
 * the block's samples (class probabilities, an embedding). State tensors have fixed shapes.
 *
 * Placement by measured latency: prepare() binds the model with each candidate of Settings::placements (operator
 * threads and spinning on the CPU), times Settings::calibration_runs runs on zeros and keeps the one with the
 * lowest median; with one candidate, it only times it. The runs also warm up the runtime's memory arena. Other
 * execution providers (Core ML, CUDA, ...) become further candidates once mne_ml_onnx offers them.
 *
 * Allocation: the node's own work per block allocates nothing. Whether the model's run does is the backend's to
 * say (BoundInference::allocation_free()): ONNX Runtime allocates its execution frame on every Run, so with an
 * ONNX model NodeSpec::allocation_free is false and the run is a RealtimeExemption.
 *
 * @brief Model node: tensors bound once in prepare(), state carried across blocks, placement by measured latency.
 *
 * @snippet ex_engine_inference/main.cpp engine_inference_usage
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT InferenceStream : public Node
{
public:
    /** @brief A state output of the model and the input it feeds in the next block. */
    struct StateLink
    {
        std::string output{}; /**< Model output holding the new state. */
        std::string input{};  /**< Model input receiving it in the next block; same shape and element type. */
    };

    /** @brief Which tensors carry the data and the state, and the placements to measure. */
    struct Settings
    {
        std::string input = "x";                                          /**< Model input that receives the block. */
        std::string output = "y";                                         /**< Model output written to the node's output. */
        std::vector<StateLink> states{};                                  /**< State carried from block to block. */
        std::vector<InferencePlacement> placements{InferencePlacement{}}; /**< Candidates; prepare() keeps the fastest. */
        int calibration_runs = 20;                                        /**< Timed runs per candidate in prepare(). */
    };

    //=========================================================================================================
    /**
     * @param[in] model      A loaded model; shared, since the node binds its own copy of the runtime session.
     * @param[in] settings   Data and state tensors, placements.
     */
    InferenceStream(std::shared_ptr<const InferenceModel> model, Settings settings);

    ~InferenceStream() override;
    InferenceStream(const InferenceStream&) = delete;
    InferenceStream& operator=(const InferenceStream&) = delete;

    /**
     * @return Type "inference_stream", input "in", output "out"; allocation-free if the bound model is; a model
     *         node (NodeSpec::model, T14.6) without a confidence port.
     */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Allocates and binds the tensors, measures the placements and keeps the fastest; the state is zero after.
     *
     * @param[in] inputs        One signal, as many channels as the data input has (where the model fixes them).
     * @param[in] max_samples   The block length; the samples of the data tensors where the model leaves them open.
     *
     * @return The output signal (as many channels as the data output has values per sample, the input's sampling
     *         rate, no measurement info), or InvalidParameter (a tensor that is missing, has an unknown element type
     *         or a shape the node cannot bind, a model that cannot be bound), ShapeMismatch (not one input, other
     *         channels).
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Copies the block into the data input, runs the model, writes the data output and carries the state.
     *
     * @param[in] inputs    One block of the bound samples.
     * @param[in] outputs   One block.
     *
     * @return Nothing, NotPrepared, ShapeMismatch (other channels or samples) or Failed (the model did not run).
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Sets the state to zero; allocates nothing. */
    void reset() noexcept override;

    /** @return The placement prepare() kept. */
    [[nodiscard]] InferencePlacement placement() const noexcept;

    /** @return Median time of a run with the kept placement, measured in prepare(); zero before. */
    [[nodiscard]] std::chrono::nanoseconds measured_latency() const noexcept;

    /** @return Median time of a run with each candidate placement, in the order of Settings::placements. */
    [[nodiscard]] const std::vector<std::chrono::nanoseconds>& candidate_latencies() const noexcept;

    /** @return Samples of the data tensors; every block has this many; 0 before prepare(). */
    [[nodiscard]] Eigen::Index bound_samples() const noexcept;

private:
    struct Tensor;
    struct Bindings;

    /** Copies the block into the data input, transposed and converted; allocates nothing. */
    void write_input(const BlockView& block) noexcept MNE_NONBLOCKING;

    /** Writes the data output to the node's output; allocates nothing. */
    void read_output(const BlockWriteView& block) const noexcept MNE_NONBLOCKING;

    /** Copies every state output into its state input; allocates nothing. */
    void carry_state() noexcept MNE_NONBLOCKING;

    std::shared_ptr<const InferenceModel> m_model;
    Settings m_settings;
    std::unique_ptr<Bindings> m_bindings;
    std::vector<std::chrono::nanoseconds> m_latencies;
    std::chrono::nanoseconds m_latency{0};
};

} // namespace mne

#endif // ENGINE_INFERENCE_STREAM_H
