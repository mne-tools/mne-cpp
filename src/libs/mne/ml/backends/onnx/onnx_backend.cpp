//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     onnx_backend.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of register_onnx_backend().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "onnx_backend.h"
#include "onnx_model.h"
#include <mne/ml/inference_backend_registry.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

bool mne::register_onnx_backend()
{
    static const bool registered = InferenceBackendRegistry::instance().add("onnx", {".onnx"}, [] {
        return std::make_unique<ONNXModel>();
    });
    return registered;
}
