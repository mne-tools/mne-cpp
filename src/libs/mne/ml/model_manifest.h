//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     model_manifest.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ModelManifest: the manifest of a model bundle (schema mne-cpp.model-manifest/1).
 *
 * A bundle (T20.4, D52, D53) is a family of models under one licence, e.g. the Universal Brain Model in four sizes
 * for EEG and MEG. Its manifest names, per model, the input and output tensors with units and coordinate frames, the
 * preprocessing, the reference the conversion was checked against, and the files of its variants (per backend,
 * devices and precision) with their size, SHA-256 and download locations. ModelStore installs variants from it and
 * refuses a file whose SHA-256 differs.
 */

#ifndef ML_MODEL_MANIFEST_H
#define ML_MODEL_MANIFEST_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "backend_description.h"
#include "ml_global.h"
#include "model_variant.h"
#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class JSONObject;

//=============================================================================================================
/**
 * @brief The licence of a bundle's files: what a person must see, and accept before the first download if asked to.
 *
 * @snippet ex_ubm_encoder/main.cpp model_store_usage
 *
 * @since 3.0.0
 */
struct ModelLicence
{
    std::string id{};                 /**< SPDX identifier, e.g. "CC-BY-NC-4.0". */
    std::string url{};                /**< The licence text. */
    std::string notice{};             /**< Required notice and attribution, shown before the download and kept with results. */
    bool non_commercial = false;      /**< Whether commercial use is excluded. */
    bool requires_acceptance = false; /**< Whether a person must accept the licence before the first download. */
};

//=============================================================================================================
/**
 * @brief One input or output tensor of a model: shape, element type, axes, unit and coordinate frame.
 *
 * @snippet ex_ubm_encoder/main.cpp model_store_usage
 *
 * @since 3.0.0
 */
struct TensorSchema
{
    std::string name{};                /**< Name in the model file. */
    std::vector<std::int64_t> shape{}; /**< Dimensions; -1 for one the model leaves open. */
    std::string element = "float32";   /**< Element type. */
    std::vector<std::string> axes{};   /**< Meaning of each dimension, e.g. "batch", "channel", "sample". */
    std::string unit{};                /**< Unit of the values, e.g. "m" or "dimensionless (robust-scaled)". */
    std::string coordinate_frame{};    /**< Frame of positions, e.g. "MNI305"; empty for none. */
    std::string description{};         /**< What the values are, padding included. */
};

//=============================================================================================================
/**
 * @brief How a model's conversion was checked: the reference, the inputs, the tolerance and the measured values.
 *
 * @snippet ex_ubm_encoder/main.cpp model_store_usage
 *
 * @since 3.0.0
 */
struct ParityReference
{
    std::string reference{};                  /**< Implementation compared with, e.g. "PyTorch 2.15, universal_brain 0.1.1". */
    std::string inputs{};                     /**< What was run, e.g. the windows of the MNE sample data. */
    std::string weights{};                    /**< Which weights: the release's, or a random initialisation and its seed. */
    double max_abs = 0.0;                     /**< Largest absolute difference allowed. */
    double min_cosine = 0.0;                  /**< Smallest cosine similarity of an output vector allowed. */
    std::map<std::string, double> measured{}; /**< Measured values, e.g. {"max_abs": 2.4e-6}; empty until measured. */
};

//=============================================================================================================
/**
 * @brief One file of a model, for a backend, the devices it runs on and a precision, with where to get it.
 *
 * @snippet ex_ubm_encoder/main.cpp model_store_usage
 *
 * @since 3.0.0
 */
struct ManifestVariant
{
    std::string file{};                                 /**< File name, unique in the bundle. */
    std::string format{};                               /**< Format, e.g. "onnx". */
    std::string backend{};                              /**< Backend that must run it; empty: any that reads the format. */
    std::vector<InferenceDevice> devices{};             /**< Devices it runs on; a portable file lists several. */
    ModelPrecision precision = ModelPrecision::Float32; /**< Precision of its weights. */
    std::vector<std::string> urls{};                    /**< Download locations, the primary first, then mirrors. */
    std::optional<std::uint64_t> bytes{};               /**< Size; none until published. */
    std::string sha256{};                               /**< SHA-256 in lower-case hex; empty until published. */
    bool published = false;                             /**< Whether the file is at its URLs. */
};

//=============================================================================================================
/**
 * @brief One model of a bundle: what it computes, its tensors, preprocessing, parity and variants.
 *
 * @snippet ex_ubm_encoder/main.cpp model_store_usage
 *
 * @since 3.0.0
 */
struct ManifestModel
{
    std::string id{};                        /**< Unique id, e.g. "universal-brain-small-meg". */
    std::string title{};                     /**< Name for people. */
    std::string description{};               /**< What it computes. */
    std::string task{};                      /**< "feature-extraction", "classification", "regression". */
    std::uint64_t parameters = 0;            /**< Number of parameters. */
    std::string preprocessing{};             /**< Id of the preprocessing its inputs need, e.g. "universal-brain-meg-200hz". */
    std::vector<TensorSchema> inputs{};      /**< Inputs. */
    std::vector<TensorSchema> outputs{};     /**< Outputs. */
    ParityReference parity{};                /**< How the conversion was checked. */
    std::vector<ManifestVariant> variants{}; /**< Its files. */

    //=========================================================================================================
    /**
     * @param[in] file   A variant's file name.
     *
     * @return The variant, or nullptr.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const ManifestVariant* findVariant(std::string_view file) const;
};

//=============================================================================================================
/**
 * The manifest of a model bundle, schema "mne-cpp.model-manifest/1": a JSON object with "schema", "id", "version",
 * "title", "publisher", "homepage", "licence" (ModelLicence of the files), "code_licence" (of the code that runs and
 * converts them) and "models" (ManifestModel). from_json() checks the schema, unique model ids and file names,
 * SHA-256 of 64 hex digits, a published file with a size, a URL and a SHA-256, and known devices and precisions.
 *
 * @brief The manifest of a model bundle.
 *
 * @snippet ex_ubm_encoder/main.cpp model_store_usage
 *
 * @since 3.0.0
 */
class MLSHARED_EXPORT ModelManifest
{
public:
    /** The schema this class reads and writes. @since 3.0.0 */
    static constexpr std::string_view schema = "mne-cpp.model-manifest/1";

    std::string id{};                    /**< Bundle id, e.g. "universal-brain". */
    std::string version{};               /**< Version of the bundle, e.g. the release it converts. */
    std::string title{};                 /**< Name for people. */
    std::string publisher{};             /**< Who made the models. */
    std::string homepage{};              /**< Where they are described. */
    ModelLicence licence{};              /**< Licence of the model files. */
    ModelLicence code_licence{};         /**< Licence of the code that runs and converts them. */
    std::vector<ManifestModel> models{}; /**< The models. */

    //=========================================================================================================
    /**
     * @param[in] json   A manifest.
     *
     * @return The manifest, or ErrorCode::Format naming the first problem.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<ModelManifest> from_json(const JSONObject& json);

    //=========================================================================================================
    /**
     * @param[in] path   A manifest file (UTF-8 JSON).
     *
     * @return The manifest, or ErrorCode::Io (unreadable), ErrorCode::Format (not a valid manifest).
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<ModelManifest> read(const std::filesystem::path& path);

    //=========================================================================================================
    /**
     * @return The manifest as JSON; from_json() of it gives the same manifest.
     *
     * @since 3.0.0
     */
    [[nodiscard]] JSONObject to_json() const;

    //=========================================================================================================
    /**
     * @param[in] modelId   A model id.
     *
     * @return The model, or nullptr.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const ManifestModel* findModel(std::string_view modelId) const;
};

//=============================================================================================================
/**
 * The variants InferenceBackendRegistry::load() takes for files of @p model in @p folder: one per variant and device
 * it runs on.
 *
 * @param[in] model    A model of a manifest.
 * @param[in] folder   Folder of the files.
 * @param[in] files    The variants' files to include; empty for all.
 *
 * @return The variants.
 *
 * @since 3.0.0
 */
MLSHARED_EXPORT std::vector<ModelVariant> model_variants(const ManifestModel& model, const std::filesystem::path& folder,
                                                         const std::vector<std::string>& files = {});

} // namespace mne

#endif // ML_MODEL_MANIFEST_H
