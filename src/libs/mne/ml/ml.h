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
 * signals, as mne.decoding does (ml/decoding: CSP, SPoC, SSD, ICA labelling), with RobustScaler for the
 * per-channel scaling of scikit-learn. Inference backends register their
 * BackendDescription with InferenceBackendRegistry, which loads the best ModelVariant of a model for the hardware;
 * the ONNX Runtime backend is the library mne_ml_onnx (<mne/ml/backends/onnx/ml_onnx.h>), so mne_ml links no
 * inference runtime.
 *
 * Opt-in, included directly where they are used: Riemannian covariance classification (<mne/ml/decoding/riemannian_mdm.h>),
 * the Universal Brain Model encoder (<mne/ml/universal_brain_encoder.h>)
 * and the model bundles and per-user model store (<mne/ml/model_manifest.h>, <mne/ml/model_store.h>).
 */

#ifndef ML_ML_H
#define ML_ML_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "backend_description.h"
#include "bound_inference.h"
#include "inference_backend_registry.h"
#include "inference_model.h"
#include "inference_tensor.h"
#include "ml_global.h"
#include "ml_types.h"
#include "model_trainer.h"
#include "model_variant.h"
#include "robust_scaler.h"

#include "decoding/csp.h"
#include "decoding/ica_label.h"
#include "decoding/spoc.h"
#include "decoding/ssd.h"

#endif // ML_ML_H
