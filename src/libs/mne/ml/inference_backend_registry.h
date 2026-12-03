//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inference_backend_registry.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    InferenceBackendRegistry: the inference backends a program has registered, by name and file extension.
 *
 * mne_ml defines the @ref mne::InferenceModel interface but runs no model itself; a backend library implements it
 * and registers a factory here. Registration is explicit: a program that runs ONNX models links mne_ml_onnx and
 * calls @c mne::register_onnx_backend() once, so static builds keep the backend (no static initialisers).
 * Libraries that only use the interface, such as the contextual minimum norm of mne_inv, load models through
 * @ref mne::InferenceBackendRegistry::load and report a missing backend as an error value.
 */

#ifndef ML_INFERENCE_BACKEND_REGISTRY_H
#define ML_INFERENCE_BACKEND_REGISTRY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inference_model.h"
#include "ml_global.h"
#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The inference backends of the program: each creates InferenceModel objects and claims file extensions.
 *
 * Thread-safe. Backends are added once and never removed; the first backend that claims an extension handles
 * files with it.
 *
 * @snippet ex_ml/main.cpp inference_backend_usage
 *
 * @since 3.0.0
 */
class MLSHARED_EXPORT InferenceBackendRegistry
{
public:
    /** Creates an empty model of one backend. */
    using Factory = std::function<std::unique_ptr<InferenceModel>()>;

    InferenceBackendRegistry(const InferenceBackendRegistry&) = delete;
    InferenceBackendRegistry& operator=(const InferenceBackendRegistry&) = delete;

    //=========================================================================================================
    /**
     * @return The registry of the process.
     *
     * @since 3.0.0
     */
    static InferenceBackendRegistry& instance();

    //=========================================================================================================
    /**
     * Registers a backend.
     *
     * @param[in] name         Name of the backend, as InferenceModel::modelType() returns it (e.g. "onnx").
     * @param[in] extensions   File extensions it loads, with the dot (e.g. ".onnx"); compared case-insensitively.
     * @param[in] factory      Creates an empty model of the backend.
     * @return False if the name is empty, already registered, or the factory is empty.
     *
     * @since 3.0.0
     */
    bool add(const std::string& name, const std::vector<std::string>& extensions, Factory factory);

    //=========================================================================================================
    /**
     * @param[in] name   Name of a backend.
     * @return True if a backend of this name is registered.
     *
     * @since 3.0.0
     */
    bool contains(const std::string& name) const;

    //=========================================================================================================
    /**
     * @return The names of the registered backends, in the order they were registered.
     *
     * @since 3.0.0
     */
    std::vector<std::string> names() const;

    //=========================================================================================================
    /**
     * @param[in] name   Name of a backend.
     * @return An empty model of the backend, or nullptr if no backend of this name is registered.
     *
     * @since 3.0.0
     */
    std::unique_ptr<InferenceModel> create(const std::string& name) const;

    //=========================================================================================================
    /**
     * Loads a model with the backend registered for the extension of @p path.
     *
     * @param[in] path   Model file (UTF-8).
     * @return The loaded model, or the Error: ErrorCode::Unsupported if no registered backend loads files with
     *         this extension, ErrorCode::Io if the file does not exist, ErrorCode::Format if the backend
     *         cannot load it.
     *
     * @since 3.0.0
     */
    Expected<std::unique_ptr<InferenceModel>> load(const std::string& path) const;

private:
    InferenceBackendRegistry() = default;

    /** A registered backend. */
    struct Backend
    {
        std::string name;                    /**< Name of the backend. */
        std::vector<std::string> extensions; /**< Lower-case file extensions with the dot. */
        Factory factory;                     /**< Creates an empty model. */
    };

    mutable std::mutex m_mutex;      /**< Guards m_backends. */
    std::vector<Backend> m_backends; /**< Registered backends, in registration order. */
};

} // namespace mne

#endif // ML_INFERENCE_BACKEND_REGISTRY_H
