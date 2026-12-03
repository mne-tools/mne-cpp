//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     onnx_backend.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    register_onnx_backend(): registers ONNXModel with the InferenceBackendRegistry of mne_ml.
 *
 * A program that runs ONNX models links mne_ml_onnx and calls register_onnx_backend() once before it loads a
 * model; code that uses models only through InferenceModel, such as the contextual minimum norm of mne_inv, then
 * loads @c .onnx files through InferenceBackendRegistry. Registration is explicit rather than a static
 * initialiser, which a static link would drop.
 *
 * @code
 * mne::register_onnx_backend();
 * auto model = mne::InferenceBackendRegistry::instance().load("cmne_lstm.onnx");
 * @endcode
 */

#ifndef ML_ONNX_ONNX_BACKEND_H
#define ML_ONNX_ONNX_BACKEND_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ml_onnx_global.h"

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Registers ONNXModel as the inference backend "onnx" for @c .onnx files with InferenceBackendRegistry::instance().
 * Thread-safe; later calls return the result of the first.
 *
 * @return True if the backend is registered, false if another backend took the name "onnx" first.
 *
 * @since 3.0.0
 */
MLONNXSHARED_EXPORT bool register_onnx_backend();

} // namespace mne

#endif // ML_ONNX_ONNX_BACKEND_H
