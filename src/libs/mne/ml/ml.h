//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ml.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_ml, the model interface, tensors, training and decoding, in a single include.
 *
 * mne_ml runs and trains models behind the InferenceModel interface on InferenceTensor data, and decodes brain
 * signals, as mne.decoding does (ml/decoding: CSP, SPoC, SSD, ICA labelling). Inference backends register with
 * InferenceBackendRegistry; the ONNX Runtime backend is the library mne_ml_onnx (<mne/ml/backends/onnx/ml_onnx.h>),
 * so mne_ml links no inference runtime.
 */

#ifndef ML_ML_H
#define ML_ML_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bound_inference.h"
#include "inference_backend_registry.h"
#include "inference_model.h"
#include "inference_tensor.h"
#include "ml_global.h"
#include "ml_types.h"
#include "model_trainer.h"

#include "decoding/csp.h"
#include "decoding/ica_label.h"
#include "decoding/spoc.h"
#include "decoding/ssd.h"

#endif // ML_ML_H
