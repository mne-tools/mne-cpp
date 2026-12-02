//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ml_types.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    The task of a model, shared by the mne_ml interfaces.
 *
 * @ref mne::ModelTask labels what a loaded model is meant to do so
 * calling code can route the output tensor without inspecting the graph
 * (classification logits, regression scalars, embedding vectors).
 *
 * Keeping it as a scoped enum avoids the usual implicit-int hazards and
 * lets the header stay dependency-free so any other mne_ml header can
 * pull it in without dragging Eigen or ONNX along.
 */

#ifndef ML_TYPES_H
#define ML_TYPES_H

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * ML task categories.
 *
 * @brief What a model is meant to do: classify, regress or extract features.
 */
enum class ModelTask
{
    Classification,
    Regression,
    FeatureExtraction
};

} // namespace mne

#endif // ML_TYPES_H
