//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     project.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Top-level MNA container binding subjects, processing pipeline, schema version and project metadata.
 *
 * @ref mne::Project is the in-memory representation of one @c .mna
 * (JSON) or @c .mnx (CBOR) file and the entry point for every other
 * mne_mna type: it owns the @ref mne::Subject list (subject → session
 * → recording → file) plus the @ref mne::PipelineNode pipeline that describes
 * how derivatives are produced from raw inputs. Reading or writing
 * a project is a single @ref mne::MnaFile call away — @ref mne::Project::read "read" and
 * @ref mne::Project::write "write" are thin façades that dispatch on extension.
 *
 * The container is intentionally @em declarative: it records what
 * should be computed (operations, parameters, file references and
 * hashes) rather than embedding executable code, so collaborators
 * on different platforms can reproduce the analysis using their
 * own MNE-CPP build. @c mna_version / @ref mne::Project::CURRENT_SCHEMA_VERSION "CURRENT_SCHEMA_VERSION"
 * are bumped on breaking schema changes, while @c extras preserves
 * forward-compatible additions so projects written by a newer
 * version round-trip losslessly through an older one.
 */

#ifndef MNA_PROJECT_H
#define MNA_PROJECT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_setup.h"
#include "mna_global.h"
#include "pipeline_node.h"
#include "subject.h"

#include <mne/base/cbor.h>
#include <mne/base/error.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Top-level MNA project container. Holds subjects, pipeline steps, and project metadata.
 *
 * @snippet ex_mna/main.cpp mna_project_save
 */
class MNASHARED_EXPORT Project
{
public:
    /** Creates an empty project of the current schema version, created and modified now. */
    Project();

    static constexpr std::string_view CURRENT_SCHEMA_VERSION = "1.0"; /**< Current MNA schema version. */

    std::string name;                   /**< Project name. */
    std::string description;            /**< Project description. */
    std::string mna_version;            /**< MNA schema version. */
    std::optional<UtcTime> created;     /**< Creation timestamp. */
    std::optional<UtcTime> modified;    /**< Last modification timestamp. */
    std::vector<Subject> subjects;      /**< Subjects in the project. */
    std::vector<PipelineNode> pipeline; /**< Processing pipeline nodes. */
    std::vector<EngineSetup> setups;    /**< Engine setups (streaming graphs to run), stored under "setups"; since 3.0.0. */
    JSONObject extras;                  /**< Unknown keys preserved for lossless round-trip. */

    /** @return The project as a JSON object, dates as ISO 8601 text. */
    JSONObject to_json() const;

    /** @param[in] json   A project as written by to_json(). @return The project; unknown keys go to extras. */
    static Project from_json(const JSONObject& json);

    /** @return The project as a CBOR map, dates as tag 0 (ISO 8601 with milliseconds). */
    CBORMap to_cbor() const;

    /** @param[in] cbor   A project as written by to_cbor(). @return The project; unknown keys go to extras. */
    static Project from_cbor(const CBORMap& cbor);

    /** @param[in] path   A .mna or .mnx file. @return The project, or why it cannot be read. Delegates to MnaFile. */
    static Expected<Project> read(const std::filesystem::path& path);

    /** @param[in] path   A .mna or .mnx file. @return Nothing, or why it cannot be written. Delegates to MnaFile. */
    Expected<void> write(const std::filesystem::path& path) const;
};

} // namespace mne

#endif // MNA_PROJECT_H
