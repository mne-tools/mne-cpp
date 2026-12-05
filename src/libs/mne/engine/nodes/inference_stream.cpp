//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inference_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of InferenceStream.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inference_stream.h"

#include <mne/ml/inference_model.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The port of @p ports named @p name, or null. */
const TensorPort* find_port(const std::vector<TensorPort>& ports, const std::string& name)
{
    const auto it = std::ranges::find_if(ports, [&name](const TensorPort& port) { return port.name == name; });
    return it == ports.end() ? nullptr : &*it;
}

/** Whether @p dimension is open (-1) or equal to @p value. */
bool fits(std::int64_t dimension, std::int64_t value)
{
    return dimension < 0 || dimension == value;
}

/** @return The shape of a state tensor: the model's, with an open leading batch dimension set to one; empty if another dimension is open. */
std::vector<std::int64_t> state_shape(const TensorPort& port)
{
    std::vector<std::int64_t> shape = port.shape;
    for (std::size_t d = 0; d < shape.size(); ++d) {
        if (shape[d] < 0) {
            if (d != 0) {
                return {};
            }
            shape[d] = 1;
        }
    }
    return shape;
}

/** Channels-first copy of a block into a row-major [channels, samples] tensor. */
template<class T>
void copy_block_into(const double* block, Index channels, Index samples, T* tensor) noexcept MNE_NONBLOCKING
{
    for (Index c = 0; c < channels; ++c) {
        T* row = tensor + c * samples;
        for (Index t = 0; t < samples; ++t) {
            row[t] = static_cast<T>(block[t * channels + c]);
        }
    }
}

/** The row-major [values, samples] tensor, or a [values] tensor held over @p samples, into a block. */
template<class T>
void copy_tensor_into(const T* tensor, Index values, Index samples, bool held, double* block) noexcept MNE_NONBLOCKING
{
    for (Index t = 0; t < samples; ++t) {
        double* column = block + t * values;
        for (Index k = 0; k < values; ++k) {
            column[k] = static_cast<double>(held ? tensor[k] : tensor[k * samples + t]);
        }
    }
}

} // namespace

//=============================================================================================================
// DEFINE PRIVATE TYPES
//=============================================================================================================

/** A buffer bound to one tensor of the model. */
struct InferenceStream::Tensor
{
    TensorBinding binding;
    std::vector<double> doubles; /**< The elements, if the tensor is Float64. */
    std::vector<float> floats;   /**< The elements, if the tensor is Float32. */

    Tensor(std::string name, std::vector<std::int64_t> shape, TensorElement element)
    {
        std::size_t count = 1;
        for (const std::int64_t dimension : shape) {
            count *= static_cast<std::size_t>(dimension);
        }
        if (element == TensorElement::Float64) {
            doubles.assign(count, 0.0);
        } else {
            floats.assign(count, 0.0F);
        }
        binding.name = std::move(name);
        binding.shape = std::move(shape);
        binding.element = element;
        binding.data = element == TensorElement::Float64 ? static_cast<void*>(doubles.data()) : static_cast<void*>(floats.data());
    }

    void zero() noexcept MNE_NONBLOCKING
    {
        std::fill(doubles.begin(), doubles.end(), 0.0);
        std::fill(floats.begin(), floats.end(), 0.0F);
    }

    /** Copies the elements of @p other, a tensor of the same shape and element type. */
    void copy_from(const Tensor& other) noexcept MNE_NONBLOCKING
    {
        std::copy(other.doubles.begin(), other.doubles.end(), doubles.begin());
        std::copy(other.floats.begin(), other.floats.end(), floats.begin());
    }
};

/** The tensors, the bound model and the shapes of the data tensors. */
struct InferenceStream::Bindings
{
    std::vector<Tensor> inputs;                              /**< Data input first, then the state inputs; never resized after binding. */
    std::vector<Tensor> outputs;                             /**< Data output first, then the state outputs. */
    std::vector<std::pair<std::size_t, std::size_t>> states; /**< Output index -> input index. */
    std::unique_ptr<BoundInference> bound;
    Index channels = 0; /**< Rows of the data input. */
    Index samples = 0;  /**< Samples of the data tensors. */
    Index values = 0;   /**< Rows of the node's output. */
    bool held = false;  /**< The data output is one vector per block. */
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

InferenceStream::InferenceStream(std::shared_ptr<const InferenceModel> model, Settings settings)
: m_model(std::move(model))
, m_settings(std::move(settings))
{
}

//=============================================================================================================

InferenceStream::~InferenceStream() = default;

//=============================================================================================================

NodeSpec InferenceStream::spec() const
{
    const bool allocationFree = m_bindings && m_bindings->bound && m_bindings->bound->allocation_free();
    // A model: the safety rules of graph validation (T14.6) list its paths to stimulation outputs and silence the
    // outputs to a person it feeds when it fails; it reports no confidence, so it has no confidence port
    return {.type = "inference_stream",
            .inputs = {"in"},
            .outputs = {"out"},
            .delay = 0,
            .allocation_free = allocationFree,
            .model = true,
            .confidence = {},
            .person_output = PersonOutput::None};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> InferenceStream::prepare(std::span<const SignalInfo> inputs, Index max_samples)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("an inference node has one input, not {}", inputs.size()));
    }
    if (!m_model) {
        return engine_error(EngineErrorCode::InvalidParameter, "the inference node has no model");
    }
    if (m_settings.placements.empty()) {
        return engine_error(EngineErrorCode::InvalidParameter, "the inference node has no placement to measure");
    }
    const std::vector<TensorPort> inPorts = m_model->input_ports();
    const std::vector<TensorPort> outPorts = m_model->output_ports();
    const SignalInfo& in = inputs.front();
    auto bindings = std::make_unique<Bindings>();

    // The data input: [1, channels, samples]
    const TensorPort* dataIn = find_port(inPorts, m_settings.input);
    if (dataIn == nullptr || dataIn->element == TensorElement::Other || dataIn->shape.size() != 3 || !fits(dataIn->shape[0], 1)) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("the model has no input '{}' of shape [1, channels, samples] in float or double", m_settings.input));
    }
    if (!fits(dataIn->shape[1], in.channels)) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("input '{}' takes {} channels, the signal has {}", m_settings.input, dataIn->shape[1], in.channels));
    }
    bindings->channels = in.channels;
    bindings->samples = dataIn->shape[2] >= 0 ? dataIn->shape[2] : max_samples;
    if (bindings->samples != max_samples || max_samples < 1) {
        return engine_error(EngineErrorCode::InvalidParameter,
                            std::format("input '{}' takes blocks of {} samples, the graph's are {}", m_settings.input, bindings->samples, max_samples));
    }

    // The data output: [1, values, samples] or [1, values]
    const TensorPort* dataOut = find_port(outPorts, m_settings.output);
    const bool rankOk = dataOut != nullptr && (dataOut->shape.size() == 3 || dataOut->shape.size() == 2);
    if (!rankOk || dataOut->element == TensorElement::Other || !fits(dataOut->shape[0], 1) || dataOut->shape[1] < 1 ||
        (dataOut->shape.size() == 3 && !fits(dataOut->shape[2], bindings->samples))) {
        return engine_error(EngineErrorCode::InvalidParameter,
                            std::format("the model has no output '{}' of shape [1, values, samples] or [1, values] in float or double", m_settings.output));
    }
    bindings->values = dataOut->shape[1];
    bindings->held = dataOut->shape.size() == 2;

    const std::size_t stateCount = m_settings.states.size();
    bindings->inputs.reserve(1 + stateCount);
    bindings->outputs.reserve(1 + stateCount);
    bindings->inputs.emplace_back(dataIn->name, std::vector<std::int64_t>{1, bindings->channels, bindings->samples}, dataIn->element);
    std::vector<std::int64_t> outShape{1, bindings->values};
    if (!bindings->held) {
        outShape.push_back(bindings->samples);
    }
    bindings->outputs.emplace_back(dataOut->name, std::move(outShape), dataOut->element);

    // The state: fixed shapes, output and input alike
    for (const StateLink& link : m_settings.states) {
        const TensorPort* stateIn = find_port(inPorts, link.input);
        const TensorPort* stateOut = find_port(outPorts, link.output);
        if (stateIn == nullptr || stateOut == nullptr) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("the model has no state input '{}' or output '{}'", link.input, link.output));
        }
        std::vector<std::int64_t> shape = state_shape(*stateIn);
        if (shape.empty() || stateIn->element == TensorElement::Other || stateIn->element != stateOut->element || state_shape(*stateOut) != shape) {
            return engine_error(EngineErrorCode::InvalidParameter,
                                std::format("state '{}' -> '{}' needs fixed, equal shapes and element types", link.output, link.input));
        }
        bindings->states.emplace_back(bindings->outputs.size(), bindings->inputs.size());
        bindings->inputs.emplace_back(stateIn->name, shape, stateIn->element);
        bindings->outputs.emplace_back(stateOut->name, std::move(shape), stateOut->element);
    }
    if (bindings->inputs.size() != inPorts.size()) {
        return engine_error(EngineErrorCode::InvalidParameter,
                            std::format("the model has {} inputs; the node binds the data input and {} state inputs", inPorts.size(), stateCount));
    }

    std::vector<TensorBinding> inBindings;
    std::vector<TensorBinding> outBindings;
    inBindings.reserve(bindings->inputs.size());
    outBindings.reserve(bindings->outputs.size());
    for (const Tensor& tensor : bindings->inputs) {
        inBindings.push_back(tensor.binding);
    }
    for (const Tensor& tensor : bindings->outputs) {
        outBindings.push_back(tensor.binding);
    }

    // Placement by measured latency: the candidate with the lowest median of timed runs on zeros
    m_latencies.clear();
    m_latencies.reserve(m_settings.placements.size());
    const int runs = std::max(m_settings.calibration_runs, 1);
    std::vector<std::chrono::nanoseconds> times(static_cast<std::size_t>(runs));
    for (const InferencePlacement& placement : m_settings.placements) {
        auto bound = m_model->bind(inBindings, outBindings, placement);
        if (!bound) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("the model cannot be bound: {}", bound.error().what()));
        }
        if (!(*bound)->run()) {
            return engine_error(EngineErrorCode::InvalidParameter, "the model does not run on the bound tensors");
        }
        for (auto& time : times) {
            const auto start = std::chrono::steady_clock::now();
            static_cast<void>((*bound)->run());
            time = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start);
        }
        std::ranges::nth_element(times, times.begin() + std::ssize(times) / 2);
        const std::chrono::nanoseconds median = times[times.size() / 2];
        m_latencies.push_back(median);
        if (!bindings->bound || median < m_latency) {
            bindings->bound = std::move(*bound);
            m_latency = median;
        }
    }
    m_bindings = std::move(bindings);
    reset();
    return std::vector<SignalInfo>{SignalInfo{.channels = m_bindings->values, .sfreq = in.sfreq, .info = nullptr, .geometry = {}}};
}

//=============================================================================================================

BlockResult InferenceStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING
{
    if (!m_bindings || !m_bindings->bound) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || outputs.size() != 1 || inputs[0].channels() != m_bindings->channels || inputs[0].samples() != m_bindings->samples ||
        outputs[0].channels() != m_bindings->values || outputs[0].samples() != m_bindings->samples) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    write_input(inputs[0]);
    if (!m_bindings->bound->run()) {
        return std::unexpected(EngineErrorCode::Failed);
    }
    read_output(outputs[0]);
    carry_state();
    return {};
}

//=============================================================================================================

void InferenceStream::write_input(const BlockView& block) noexcept MNE_NONBLOCKING
{
    Tensor& tensor = m_bindings->inputs.front();
    const double* data = block.data().data();
    if (tensor.binding.element == TensorElement::Float64) {
        copy_block_into(data, m_bindings->channels, m_bindings->samples, tensor.doubles.data());
    } else {
        copy_block_into(data, m_bindings->channels, m_bindings->samples, tensor.floats.data());
    }
}

//=============================================================================================================

void InferenceStream::read_output(const BlockWriteView& block) const noexcept MNE_NONBLOCKING
{
    const Tensor& tensor = m_bindings->outputs.front();
    double* data = block.data().data();
    if (tensor.binding.element == TensorElement::Float64) {
        copy_tensor_into(tensor.doubles.data(), m_bindings->values, m_bindings->samples, m_bindings->held, data);
    } else {
        copy_tensor_into(tensor.floats.data(), m_bindings->values, m_bindings->samples, m_bindings->held, data);
    }
}

//=============================================================================================================

void InferenceStream::carry_state() noexcept MNE_NONBLOCKING
{
    for (const auto& [output, input] : m_bindings->states) {
        m_bindings->inputs[input].copy_from(m_bindings->outputs[output]);
    }
}

//=============================================================================================================

void InferenceStream::reset() noexcept
{
    if (!m_bindings) {
        return;
    }
    for (const auto& link : m_bindings->states) {
        m_bindings->inputs[link.second].zero();
    }
}

//=============================================================================================================

InferencePlacement InferenceStream::placement() const noexcept
{
    return m_bindings && m_bindings->bound ? m_bindings->bound->placement() : InferencePlacement{};
}

//=============================================================================================================

std::chrono::nanoseconds InferenceStream::measured_latency() const noexcept
{
    return m_latency;
}

//=============================================================================================================

const std::vector<std::chrono::nanoseconds>& InferenceStream::candidate_latencies() const noexcept
{
    return m_latencies;
}

//=============================================================================================================

Index InferenceStream::bound_samples() const noexcept
{
    return m_bindings ? m_bindings->samples : 0;
}
