//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inspect_project.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The MNA projects of MNE Inspect in standard C++: resolving the files of an opened project and building
 *           the project to export from the loaded files.
 */

#ifndef MNEINSPECT_INSPECT_PROJECT_H
#define MNEINSPECT_INSPECT_PROJECT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/mna/project.h>
#include <mne/mna/mna_types.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE MNEINSPECT
//=============================================================================================================

namespace MNEINSPECT
{

//=============================================================================================================
/**
 * A file MNE Inspect has loaded, with its role in a project.
 *
 * @since 3.0.0
 */
struct LoadedFile
{
    std::string path;                                         /**< Absolute path, UTF-8. */
    mne::ProjectFileRole role = mne::ProjectFileRole::Custom; /**< Role of the file. */
};

//=============================================================================================================
/**
 * A file of an opened project, ready to load.
 *
 * @since 3.0.0
 */
struct ProjectFile
{
    std::string path;                                         /**< Path to load, UTF-8: extracted or resolved. */
    std::string refPath;                                      /**< The path as the project names it. */
    std::string subjectId;                                    /**< Subject the file belongs to. */
    mne::ProjectFileRole role = mne::ProjectFileRole::Custom; /**< Role of the file. */
};

//=============================================================================================================
/**
 * Hemisphere and surface type of a FreeSurfer surface by its file name.
 *
 * @since 3.0.0
 */
struct SurfaceKind
{
    std::string hemi; /**< "lh" or "rh"; "lh" when the name has neither. */
    std::string type; /**< "inflated", "white", "orig" or "pial". */
};

//=============================================================================================================
/**
 * @param[in] fileName   File name of a FreeSurfer surface, e.g. "lh.inflated".
 *
 * @return Its hemisphere and type.
 *
 * @since 3.0.0
 */
SurfaceKind surfaceKindOf(const std::string& fileName);

//=============================================================================================================
/**
 * @param[in] subjectId   Subject id.
 * @param[in] sessionId   Session id.
 * @param[in] role        Role of the file.
 * @param[in] filePath    The file.
 *
 * @return The BIDS-like path of the file in a project, sub-<subject>/ses-<session>/<modality>/<file name>.
 *
 * @since 3.0.0
 */
std::string bidsRelativePath(const std::string& subjectId, const std::string& sessionId, mne::ProjectFileRole role, const std::string& filePath);

//=============================================================================================================
/**
 * @param[in] project   A project.
 *
 * @return Where MNE Inspect extracts its embedded files: /tmp/mna_<name>, the name in lower case with every run of
 *         other characters than a-z and 0-9 as one '_'.
 *
 * @since 3.0.0
 */
std::filesystem::path extractionRoot(const mne::Project& project);

//=============================================================================================================
/**
 * Resolves the files of a project read from @p projectFile: embedded files are extracted under @p extractRoot in
 * their BIDS layout, external ones resolved against the directory of the project; files that cannot be extracted
 * or do not exist are skipped with a warning. Afterwards the external file references of @p project hold absolute
 * paths, so that the project can be written elsewhere.
 *
 * @param[in, out] project       The project.
 * @param[in]      projectFile   The file it was read from.
 * @param[in]      extractRoot   Directory for the embedded files.
 *
 * @return The files to load, in the order of the project.
 *
 * @since 3.0.0
 */
std::vector<ProjectFile> resolveProjectFiles(mne::Project& project, const std::filesystem::path& projectFile, const std::filesystem::path& extractRoot);

//=============================================================================================================
/**
 * Builds the project to write to @p projectFile from @p loaded (an opened project, or empty for a new one) and the
 * loaded files: the roles MNE Inspect shows are replaced by @p files, the other files of the first recording are
 * kept. With @p embed the files are embedded, otherwise referenced relative to the directory of the project
 * (embedded foreign files are extracted there).
 *
 * @param[in] loaded        The opened project; empty for a new one.
 * @param[in] files         The loaded files.
 * @param[in] projectFile   The file the project is written to.
 * @param[in] embed         Embed the files (.mnx) or reference them (.mna).
 *
 * @return The project.
 *
 * @since 3.0.0
 */
mne::Project buildExportProject(const mne::Project& loaded,
                                const std::vector<LoadedFile>& files,
                                const std::filesystem::path& projectFile,
                                bool embed);

} // namespace MNEINSPECT

#endif // MNEINSPECT_INSPECT_PROJECT_H
