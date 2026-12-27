//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_project.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MNA projects in MNE Analyze, as MNE Inspect opened and wrote them: the files of a project, embedded ones
 *           extracted and referenced ones resolved against the project's folder, and a project of the opened files.
 */

#ifndef MNE_ANALYZE_PROJECT_H
#define MNE_ANALYZE_PROJECT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_file_kind.h"

#include <mne/mna/mna.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A file of an MNA project, ready to open.
 *
 * @since 3.0.0
 */
struct AnalyzeProjectFile
{
    std::filesystem::path path;                     /**< The file to open: extracted or resolved. */
    std::string reference;                          /**< The path as the project names it. */
    std::string subject;                            /**< The subject it belongs to. */
    ProjectFileRole role = ProjectFileRole::Custom; /**< Its role in the project. */
    bool embedded = false;                          /**< Whether it was extracted from the project. */
    JSONArray processing{};                         /**< Ordered Analyze batch nodes for this result. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief A file to write into an MNA project.
 *
 * @since 3.0.0
 */
struct AnalyzeExportFile
{
    std::filesystem::path path;                     /**< The file. */
    ProjectFileRole role = ProjectFileRole::Custom; /**< Its role. */
    JSONArray processing{};                         /**< Ordered Analyze batch nodes for this result. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @param[in] role  A role of a project file.
 *
 * @return The kind MNE Analyze opens a file of that role as; Unknown to find it from the file.
 *
 * @since 3.0.0
 */
AnalyzeFileKind analyze_kind_of_role(ProjectFileRole role) noexcept;

//=============================================================================================================
/**
 * @param[in] kind  A kind of file.
 *
 * @return The role of a file of that kind in a project.
 *
 * @since 3.0.0
 */
ProjectFileRole analyze_role_of_kind(AnalyzeFileKind kind) noexcept;

//=============================================================================================================
/**
 * @param[in] project   A project.
 *
 * @return Where its embedded files are extracted: a folder of the temporary directory named after the project.
 *
 * @since 3.0.0
 */
std::filesystem::path analyze_project_extraction_root(const Project& project);

//=============================================================================================================
/**
 * The files of every recording of a project, as MNE Inspect resolved them: embedded files extracted below
 * @p extract_root, referenced ones resolved lexically against the project's folder; files that do not exist are
 * left out. The project's references become absolute, so it can be written to another folder.
 *
 * @param[in,out] project       The project.
 * @param[in] project_file      Its file.
 * @param[in] extract_root      Where embedded files go.
 * @param[out] missing          The references that could not be resolved or extracted; may be nullptr.
 *
 * @return The files to open.
 *
 * @since 3.0.0
 */
std::vector<AnalyzeProjectFile> resolve_analyze_project_files(Project& project, const std::filesystem::path& project_file, const std::filesystem::path& extract_root,
                                                              std::vector<std::string>* missing = nullptr);

//=============================================================================================================
/**
 * A project of the opened files, as MNE Inspect exported it: an opened project keeps its metadata, pipeline and the
 * files of roles MNE Analyze does not show; the opened files replace the others in its first recording. Without an
 * opened project a new one has one subject, session and recording.
 *
 * @param[in] opened        The opened project; empty for none.
 * @param[in] files         The opened files.
 * @param[in] project_file  Where the project is written; references are relative to its folder.
 * @param[in] embed         Whether the files are embedded (an .mnx container) instead of referenced.
 * @param[in] subject       The subject of a new project.
 *
 * @return The project.
 *
 * @since 3.0.0
 */
Project build_analyze_export_project(const Project& opened, const std::vector<AnalyzeExportFile>& files, const std::filesystem::path& project_file, bool embed,
                                     const std::string& subject = "sample");

} // namespace mne

#endif // MNE_ANALYZE_PROJECT_H
