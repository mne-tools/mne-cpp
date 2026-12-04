//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     onnx_model.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Implementation of @ref mne::ONNXModel including session creation, IO-binding cache and zero-copy predict.
 *
 * The translation unit holds every direct dependency on the ONNX
 * Runtime C++ API; mne_ml_onnx is built only when ORT is found. The single
 * static @c Ort::Env returned by @ref mne::ONNXModel::ortEnv is
 * shared by all sessions in the process; per-instance @c Ort::Session
 * and @c Ort::MemoryInfo are held in @c std::unique_ptr so the
 * destructor must live in this TU (the forward-declared Ort types are
 * incomplete at the header).
 *
 * @c load opens the file with @c GraphOptimizationLevel::ORT_ENABLE_ALL,
 * forces a single intra-op thread for deterministic output, disables
 * memory patterns to keep peak RSS small, and caches input/output node
 * names and shapes once so @c predict only pays for the actual
 * @c Session::Run call. @c predict builds a zero-copy @c Ort::Value over
 * the @ref mne::InferenceTensor buffer, runs the session, and copies the
 * first output back into an owning tensor. @c save is intentionally a
 * no-op: ONNX graphs are produced by their training framework, not by
 * this thin inference wrapper.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "onnx_model.h"

#include <onnxruntime_cxx_api.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <filesystem>
#include <tuple>
#include <stdexcept>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

TensorElement tensor_element(ONNXTensorElementDataType type) noexcept
{
    switch (type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
            return TensorElement::Float32;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE:
            return TensorElement::Float64;
        default:
            return TensorElement::Other;
    }
}

ONNXTensorElementDataType onnx_element(TensorElement element) noexcept
{
    return element == TensorElement::Float64 ? ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE : ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT;
}

std::size_t element_bytes(TensorElement element) noexcept
{
    return element == TensorElement::Float64 ? sizeof(double) : sizeof(float);
}

/** The tensor type info of every input or output of @p session, as ports. */
template<class Count, class Name, class Type>
std::vector<TensorPort> session_ports(Count count, Name name, Type type)
{
    Ort::AllocatorWithDefaultOptions allocator;
    std::vector<TensorPort> ports;
    const std::size_t n = count();
    ports.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        TensorPort port;
        port.name = name(i, allocator).get();
        const Ort::TypeInfo info = type(i);
        if (info.GetONNXType() == ONNX_TYPE_TENSOR) {
            const auto tensor = info.GetTensorTypeAndShapeInfo();
            port.shape = tensor.GetShape();
            port.element = tensor_element(tensor.GetElementType());
        }
        ports.push_back(std::move(port));
    }
    return ports;
}

/** Whether @p binding fits @p port: every dimension fixed, equal to the model's where the model fixes it, same type. */
bool fits(const TensorBinding& binding, const TensorPort& port)
{
    if (binding.data == nullptr || binding.element != port.element || binding.element == TensorElement::Other) {
        return false;
    }
    if (binding.shape.size() != port.shape.size()) {
        return false;
    }
    for (std::size_t d = 0; d < binding.shape.size(); ++d) {
        if (binding.shape[d] < 0 || (port.shape[d] >= 0 && port.shape[d] != binding.shape[d])) {
            return false;
        }
    }
    return true;
}

/**
 * A session of its own with buffers bound through an IoBinding. run() goes through the C API, which returns its
 * status instead of throwing.
 */
class ONNXBoundInference final : public BoundInference
{
public:
    ONNXBoundInference(Ort::Session session, const InferencePlacement& placement)
    : m_session(std::move(session))
    , m_binding(m_session)
    , m_memory(Ort::MemoryInfo::CreateCpu(OrtDeviceAllocator, OrtMemTypeCPU))
    , m_placement(placement)
    {
    }

    /** @param[in] count   Buffers that bind() will wrap. */
    void reserve(std::size_t count)
    {
        m_values.reserve(count);
    }

    /** Wraps @p binding's buffer in a tensor that the session reads or writes in place. */
    void bind(const TensorBinding& binding, bool input)
    {
        std::size_t count = 1;
        for (const std::int64_t dimension : binding.shape) {
            count *= static_cast<std::size_t>(dimension);
        }
        m_values.push_back(Ort::Value::CreateTensor(m_memory, binding.data, count * element_bytes(binding.element), binding.shape.data(),
                                                    binding.shape.size(), onnx_element(binding.element)));
        if (input) {
            m_binding.BindInput(binding.name.c_str(), m_values.back());
        } else {
            m_binding.BindOutput(binding.name.c_str(), m_values.back());
        }
    }

    bool run() noexcept MNE_NONBLOCKING override
    {
        // ONNX Runtime allocates its execution frame and may lock inside Run: allocation_free() says so
        const RealtimeExemption exemption;
        return run_session();
    }

    [[nodiscard]] bool allocation_free() const noexcept override
    {
        return false;
    }

    [[nodiscard]] InferencePlacement placement() const noexcept override
    {
        return m_placement;
    }

private:
    MNE_NONBLOCKING_UNCHECKED_BEGIN
    bool run_session() noexcept MNE_NONBLOCKING
    {
        const OrtApi& api = Ort::GetApi();
        OrtStatus* status = api.RunWithBinding(m_session, m_runOptions, m_binding);
        if (status == nullptr) {
            return true;
        }
        api.ReleaseStatus(status);
        return false;
    }
    MNE_NONBLOCKING_UNCHECKED_END

    Ort::Session m_session;
    Ort::IoBinding m_binding;
    Ort::MemoryInfo m_memory;
    Ort::RunOptions m_runOptions;
    std::vector<Ort::Value> m_values;
    InferencePlacement m_placement;
};

} // namespace

//=============================================================================================================
// STATIC HELPERS
//=============================================================================================================

Ort::Env& ONNXModel::ortEnv()
{
    static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "mne-cpp");
    return env;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ONNXModel::ONNXModel()
{
}

//=============================================================================================================

ONNXModel::~ONNXModel()
{
    // Explicit destructor needed so unique_ptr can see the complete ORT types.
}

//=============================================================================================================

InferenceTensor ONNXModel::predict(const InferenceTensor& input) const
{
    if (!m_session) {
        throw std::runtime_error("ONNXModel::predict – No ONNX model loaded. Call load() first.");
    }

    // Create input Ort::Value — zero-copy from InferenceTensor's row-major float buffer
    auto inputShape = input.shape();
    Ort::Value inputTensor = Ort::Value::CreateTensor<float>(
        *m_memoryInfo,
        const_cast<float*>(input.data()),
        static_cast<size_t>(input.size()),
        inputShape.data(),
        inputShape.size());

    // Build C-string name arrays for Run()
    std::vector<const char*> inputNamePtrs;
    inputNamePtrs.reserve(m_inputNames.size());
    for (const auto& n : m_inputNames)
        inputNamePtrs.push_back(n.c_str());

    std::vector<const char*> outputNamePtrs;
    outputNamePtrs.reserve(m_outputNames.size());
    for (const auto& n : m_outputNames)
        outputNamePtrs.push_back(n.c_str());

    // Run inference
    Ort::RunOptions runOpts;
    auto outputTensors = m_session->Run(
        runOpts,
        inputNamePtrs.data(), &inputTensor, inputNamePtrs.size(),
        outputNamePtrs.data(), outputNamePtrs.size());

    if (outputTensors.empty() || !outputTensors[0].IsTensor()) {
        throw std::runtime_error("ONNXModel::predict – Model produced no valid output tensor.");
    }

    // Extract output shape and data — copy into an owning InferenceTensor
    auto outputInfo = outputTensors[0].GetTensorTypeAndShapeInfo();
    std::vector<int64_t> outputShape = outputInfo.GetShape();
    const float* outputData = outputTensors[0].GetTensorData<float>();

    return InferenceTensor(outputData, std::move(outputShape));
}

//=============================================================================================================

bool ONNXModel::save(const std::string& /*path*/) const
{
    mne::Log::warning("ONNXModel::save – ONNX models cannot be saved from this interface.");
    return false;
}

//=============================================================================================================

bool ONNXModel::load(const std::string& path)
{
    m_modelPath = path;

    const std::filesystem::path file = mne::path_from_utf8(path);
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        mne::Log::warning("ONNXModel::load – File does not exist: {}", path);
        return false;
    }

    try {
        // Session options — enable all graph optimizations, single intra-op thread for determinism
        Ort::SessionOptions sessionOpts;
        sessionOpts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        sessionOpts.SetIntraOpNumThreads(1);
        sessionOpts.DisableMemPattern(); // reduces peak memory for small models

        // Create session from the ONNX file
        // The native path type matches ORTCHAR_T, which is wchar_t on Windows.
        m_session = std::make_unique<Ort::Session>(ortEnv(), file.c_str(), sessionOpts);

        // CPU memory info (reused for every predict call)
        m_memoryInfo = std::make_unique<Ort::MemoryInfo>(
            Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault));

        // Cache input names and shapes
        Ort::AllocatorWithDefaultOptions allocator;
        size_t numInputs = m_session->GetInputCount();
        m_inputNames.clear();
        m_inputShapes.clear();
        m_inputNames.reserve(numInputs);
        m_inputShapes.reserve(numInputs);

        for (size_t i = 0; i < numInputs; ++i) {
            auto namePtr = m_session->GetInputNameAllocated(i, allocator);
            m_inputNames.emplace_back(namePtr.get());

            auto typeInfo = m_session->GetInputTypeInfo(i);
            auto shape = typeInfo.GetTensorTypeAndShapeInfo().GetShape();
            // Replace dynamic dimensions (-1) with 1 for logging; actual shape comes from input tensor
            m_inputShapes.push_back(std::move(shape));
        }

        // Cache output names
        size_t numOutputs = m_session->GetOutputCount();
        m_outputNames.clear();
        m_outputNames.reserve(numOutputs);
        for (size_t i = 0; i < numOutputs; ++i) {
            auto namePtr = m_session->GetOutputNameAllocated(i, allocator);
            m_outputNames.emplace_back(namePtr.get());
        }

        Ort::Session& session = *m_session;
        m_inputPorts = session_ports([&session] { return session.GetInputCount(); },
                                     [&session](std::size_t i, OrtAllocator* a) { return session.GetInputNameAllocated(i, a); },
                                     [&session](std::size_t i) { return session.GetInputTypeInfo(i); });
        m_outputPorts = session_ports([&session] { return session.GetOutputCount(); },
                                      [&session](std::size_t i, OrtAllocator* a) { return session.GetOutputNameAllocated(i, a); },
                                      [&session](std::size_t i) { return session.GetOutputTypeInfo(i); });

        mne::Log::debug("ONNXModel::load – Session created for {} ({} inputs, {} outputs)", path, numInputs, numOutputs);
        return true;

    } catch (const Ort::Exception& e) {
        mne::Log::warning("ONNXModel::load – ORT error: {}", e.what());
        m_session.reset();
        m_inputPorts.clear();
        m_outputPorts.clear();
        return false;
    }
}

//=============================================================================================================

bool ONNXModel::isLoaded() const
{
    return m_session != nullptr;
}

//=============================================================================================================

std::string ONNXModel::metadata(const std::string& key) const
{
    if (!m_session)
        return {};
    Ort::AllocatorWithDefaultOptions allocator;
    auto value = m_session->GetModelMetadata().LookupCustomMetadataMapAllocated(key.c_str(), allocator);
    return value ? std::string(value.get()) : std::string();
}

//=============================================================================================================

std::string ONNXModel::modelType() const
{
    return "onnx";
}

//=============================================================================================================

ModelTask ONNXModel::taskType() const
{
    return m_taskType;
}

//=============================================================================================================

std::vector<TensorPort> ONNXModel::input_ports() const
{
    return m_session ? m_inputPorts : std::vector<TensorPort>{};
}

//=============================================================================================================

std::vector<TensorPort> ONNXModel::output_ports() const
{
    return m_session ? m_outputPorts : std::vector<TensorPort>{};
}

//=============================================================================================================

Expected<std::unique_ptr<BoundInference>> ONNXModel::bind(std::span<const TensorBinding> inputs, std::span<const TensorBinding> outputs,
                                                          const InferencePlacement& placement) const
{
    if (!m_session) {
        return fail(ErrorCode::Unsupported, "no ONNX model loaded");
    }
    if (inputs.size() != m_inputPorts.size()) {
        return fail(ErrorCode::Format, "{} binds {} inputs; the model has {}", m_modelPath, inputs.size(), m_inputPorts.size());
    }
    if (outputs.empty()) {
        return fail(ErrorCode::Format, "no output of {} is bound", m_modelPath);
    }
    auto find = [](const std::vector<TensorPort>& ports, const std::string& name) {
        return std::find_if(ports.begin(), ports.end(), [&name](const TensorPort& port) { return port.name == name; });
    };
    for (const auto& [bindings, ports, kind] : {std::tuple{inputs, &m_inputPorts, "input"}, std::tuple{outputs, &m_outputPorts, "output"}}) {
        for (const TensorBinding& binding : bindings) {
            const auto port = find(*ports, binding.name);
            if (port == ports->end()) {
                return fail(ErrorCode::Format, "{} has no {} '{}'", m_modelPath, kind, binding.name);
            }
            if (!fits(binding, *port)) {
                return fail(ErrorCode::Format, "the buffer of {} '{}' does not match its shape or element type in {}", kind, binding.name, m_modelPath);
            }
        }
    }
    try {
        Ort::SessionOptions options;
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        options.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
        options.SetIntraOpNumThreads(std::max(placement.threads, 1));
        options.SetInterOpNumThreads(1);
        options.EnableCpuMemArena();
        options.EnableMemPattern();
        options.AddConfigEntry("session.intra_op.allow_spinning", placement.spinning ? "1" : "0");
        options.AddConfigEntry("session.inter_op.allow_spinning", "0");
        auto bound = std::make_unique<ONNXBoundInference>(Ort::Session(ortEnv(), mne::path_from_utf8(m_modelPath).c_str(), options), placement);
        bound->reserve(inputs.size() + outputs.size());
        for (const TensorBinding& binding : inputs) {
            bound->bind(binding, true);
        }
        for (const TensorBinding& binding : outputs) {
            bound->bind(binding, false);
        }
        return std::unique_ptr<BoundInference>(std::move(bound));
    } catch (const Ort::Exception& e) {
        return fail(ErrorCode::Format, "ONNX Runtime cannot bind {}: {}", m_modelPath, e.what());
    }
}
