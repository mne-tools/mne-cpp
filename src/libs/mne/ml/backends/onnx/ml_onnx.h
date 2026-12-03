//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ml_onnx.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_ml_onnx, the ONNX Runtime backend of mne_ml, in a single include.
 *
 * mne_ml_onnx runs ONNX models behind the InferenceModel interface of mne_ml (ONNXModel) and registers them with
 * its InferenceBackendRegistry (register_onnx_backend()). It is the only library that links ONNX Runtime and is
 * built only when ONNX Runtime is found.
 */

#ifndef ML_ONNX_ML_ONNX_H
#define ML_ONNX_ML_ONNX_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ml_onnx_global.h"
#include "onnx_backend.h"
#include "onnx_model.h"

#endif // ML_ONNX_ML_ONNX_H
