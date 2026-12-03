//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inference_backend_registry.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of the InferenceBackendRegistry class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inference_backend_registry.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATIC FUNCTIONS
//=============================================================================================================

namespace
{

std::string lower(std::string text)
{
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

InferenceBackendRegistry& InferenceBackendRegistry::instance()
{
    static InferenceBackendRegistry registry;
    return registry;
}

//=============================================================================================================

bool InferenceBackendRegistry::add(const std::string& name, const std::vector<std::string>& extensions, Factory factory)
{
    if (name.empty() || !factory) {
        return false;
    }
    Backend backend{name, {}, std::move(factory)};
    backend.extensions.reserve(extensions.size());
    for (const std::string& extension : extensions) {
        backend.extensions.push_back(lower(extension));
    }
    const std::scoped_lock lock(m_mutex);
    if (std::ranges::any_of(m_backends, [&name](const Backend& b) { return b.name == name; })) {
        return false;
    }
    m_backends.push_back(std::move(backend));
    return true;
}

//=============================================================================================================

bool InferenceBackendRegistry::contains(const std::string& name) const
{
    const std::scoped_lock lock(m_mutex);
    return std::ranges::any_of(m_backends, [&name](const Backend& b) { return b.name == name; });
}

//=============================================================================================================

std::vector<std::string> InferenceBackendRegistry::names() const
{
    const std::scoped_lock lock(m_mutex);
    std::vector<std::string> result;
    result.reserve(m_backends.size());
    for (const Backend& backend : m_backends) {
        result.push_back(backend.name);
    }
    return result;
}

//=============================================================================================================

std::unique_ptr<InferenceModel> InferenceBackendRegistry::create(const std::string& name) const
{
    Factory factory;
    {
        const std::scoped_lock lock(m_mutex);
        const auto it = std::ranges::find_if(m_backends, [&name](const Backend& b) { return b.name == name; });
        if (it == m_backends.end()) {
            return nullptr;
        }
        factory = it->factory;
    }
    return factory();
}

//=============================================================================================================

Expected<std::unique_ptr<InferenceModel>> InferenceBackendRegistry::load(const std::string& path) const
{
    const std::filesystem::path file = path_from_utf8(path);
    const std::string extension = lower(utf8_from_path(file.extension()));
    Factory factory;
    {
        const std::scoped_lock lock(m_mutex);
        const auto it = std::ranges::find_if(m_backends, [&extension](const Backend& b) { return std::ranges::find(b.extensions, extension) != b.extensions.end(); });
        if (it != m_backends.end()) {
            factory = it->factory;
        }
    }
    if (!factory) {
        return fail(ErrorCode::Unsupported,
                    "{}: no inference backend is registered for '{}' files (an ONNX model needs mne_ml_onnx and register_onnx_backend())",
                    path, extension);
    }
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return fail(ErrorCode::Io, "{}: the model file does not exist", path);
    }
    std::unique_ptr<InferenceModel> model = factory();
    if (!model || !model->load(path)) {
        return fail(ErrorCode::Format, "{}: the {} backend cannot load the model", path, model ? model->modelType() : extension);
    }
    return model;
}
