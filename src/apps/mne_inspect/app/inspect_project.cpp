//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inspect_project.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The MNA projects of MNE Inspect: resolving the files of an opened project, building the project to export.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inspect_project.h"

#include <mne/base/byte_stream.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/mna/project_file_ref.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <set>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEINSPECT;
using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

std::string bidsSubdirForRole(ProjectFileRole role)
{
    switch (role) {
        case ProjectFileRole::Surface:
        case ProjectFileRole::Annotation:
            return "anat";
        case ProjectFileRole::Bem:
        case ProjectFileRole::SourceSpace:
            return "bem";
        case ProjectFileRole::Digitizer:
        case ProjectFileRole::Transform:
        case ProjectFileRole::Evoked:
            return "meg";
        case ProjectFileRole::SourceEstimate:
            return "source";
        default:
            return "other";
    }
}

std::string generic(const std::filesystem::path& path)
{
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

std::string fileNameOf(const std::string& path)
{
    return utf8_from_path(path_from_utf8(path).filename());
}

// The path of @p file relative to @p dir, lexically, as QDir::relativeFilePath()
std::string relativeTo(const std::string& file, const std::filesystem::path& dir)
{
    const std::filesystem::path relative = path_from_utf8(file).lexically_normal().lexically_relative(dir.lexically_normal());
    return relative.empty() ? generic(path_from_utf8(file)) : generic(relative);
}

// The project name in lower case with every run of other characters than a-z and 0-9 as one '_'
std::string slug(const std::string& name)
{
    std::string out;
    bool run = false;
    for (const char c : to_lower(name)) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out.push_back(c);
            run = false;
        } else if (!run) {
            out.push_back('_');
            run = true;
        }
    }
    return out;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

SurfaceKind MNEINSPECT::surfaceKindOf(const std::string& fileName)
{
    SurfaceKind kind;
    kind.hemi = fileName.contains("lh.") ? "lh" : (fileName.contains("rh.") ? "rh" : "lh");
    if (fileName.contains("inflated")) {
        kind.type = "inflated";
    } else if (fileName.contains("white")) {
        kind.type = "white";
    } else if (fileName.contains("orig")) {
        kind.type = "orig";
    } else {
        kind.type = "pial";
    }
    return kind;
}

//=============================================================================================================

std::string MNEINSPECT::bidsRelativePath(const std::string& subjectId, const std::string& sessionId, ProjectFileRole role, const std::string& filePath)
{
    return "sub-" + subjectId + "/ses-" + sessionId + "/" + bidsSubdirForRole(role) + "/" + fileNameOf(filePath);
}

//=============================================================================================================

std::filesystem::path MNEINSPECT::extractionRoot(const Project& project)
{
    return path_from_utf8("/tmp/mna_" + slug(project.name));
}

//=============================================================================================================

std::vector<ProjectFile> MNEINSPECT::resolveProjectFiles(Project& project, const std::filesystem::path& projectFile, const std::filesystem::path& extractRoot)
{
    std::error_code error;
    const std::filesystem::path projectDir = std::filesystem::absolute(projectFile, error).parent_path();

    std::vector<ProjectFile> files;
    for (const Subject& subject : project.subjects) {
        for (const Session& session : subject.sessions) {
            for (const Recording& recording : session.recordings) {
                for (const ProjectFileRef& ref : recording.files) {
                    std::filesystem::path filePath;
                    if (ref.embedded && !ref.data.empty()) {
                        filePath = extractRoot / path_from_utf8(ref.path);
                        std::filesystem::create_directories(filePath.parent_path(), error);
                        if (!write_file_bytes(filePath, ref.data)) {
                            Log::warning("Failed to extract embedded file: {}", ref.path);
                            continue;
                        }
                    } else {
                        // Resolve ".." lexically, as written; the OS would follow symlinks out of the project folder
                        filePath = (projectDir / path_from_utf8(ref.path)).lexically_normal();
                        if (!std::filesystem::exists(filePath, error)) {
                            Log::warning("Referenced file not found: {}", utf8_from_path(filePath));
                            continue;
                        }
                    }
                    files.push_back({generic(filePath), ref.path, subject.id, ref.role});
                }
            }
        }
    }

    // Absolute paths for the external references, so the project can be written to another directory
    for (Subject& subject : project.subjects) {
        for (Session& session : subject.sessions) {
            for (Recording& recording : session.recordings) {
                for (ProjectFileRef& ref : recording.files) {
                    if (!ref.embedded) {
                        ref.path = generic(projectDir / path_from_utf8(ref.path));
                    }
                }
            }
        }
    }
    return files;
}

//=============================================================================================================

Project MNEINSPECT::buildExportProject(const Project& loaded,
                                       const std::vector<LoadedFile>& files,
                                       const std::filesystem::path& projectFile,
                                       bool embed)
{
    // The roles MNE Inspect shows and replaces with its current state
    static const std::set<ProjectFileRole> ownedRoles = {
        ProjectFileRole::Surface,
        ProjectFileRole::Annotation,
        ProjectFileRole::Bem,
        ProjectFileRole::Digitizer,
        ProjectFileRole::Transform,
        ProjectFileRole::SourceSpace,
        ProjectFileRole::SourceEstimate,
        ProjectFileRole::Evoked};

    std::error_code error;
    const std::filesystem::path projectDir = std::filesystem::absolute(projectFile, error).parent_path();
    Project project;
    if (!loaded.subjects.empty()) {
        // Keep the metadata, pipeline and subjects of the opened project
        project = loaded;
        project.modified = std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());

        // Replace only the owned roles of the first recording; keep the foreign files, in the target format
        if (!project.subjects[0].sessions.empty() && !project.subjects[0].sessions[0].recordings.empty()) {
            auto& refs = project.subjects[0].sessions[0].recordings[0].files;
            std::erase_if(refs, [](const ProjectFileRef& r) { return ownedRoles.contains(r.role); });
            for (ProjectFileRef& ref : refs) {
                const std::string refPath = ref.path;
                if (embed) {
                    if (!ref.embedded && !ref.path.empty() && ref.embed(path_from_utf8(refPath))) {
                        ref.path = project.subjects[0].id + "/" + project.subjects[0].sessions[0].id + "/passthrough/" + fileNameOf(refPath);
                    }
                } else if (ref.embedded && !ref.data.empty()) {
                    const std::filesystem::path outPath = projectDir / path_from_utf8(fileNameOf(refPath));
                    if (ref.extract(outPath)) {
                        ref.path = relativeTo(utf8_from_path(outPath), projectDir);
                    }
                } else if (!ref.embedded) {
                    ref.path = relativeTo(refPath, projectDir);
                }
            }
        }
    } else {
        // A new project with one subject, session and recording
        project.name = "MNE Inspect Export";
        project.description = "Exported from MNE Inspect";

        Subject subject;
        subject.id = "User";
        Session session;
        session.id = "session-01";
        session.recordings.emplace_back().id = "recording-01";
        subject.sessions.push_back(std::move(session));
        project.subjects.push_back(std::move(subject));
    }

    Recording& recording = project.subjects[0].sessions[0].recordings[0];
    for (const LoadedFile& file : files) {
        ProjectFileRef ref;
        ref.role = file.role;
        const std::string extension = utf8_from_path(path_from_utf8(file.path).extension());
        ref.format = extension.empty() ? std::string() : extension.substr(1);
        if (embed) {
            ref.path = bidsRelativePath(project.subjects[0].id, project.subjects[0].sessions[0].id, ref.role, file.path);
            if (const Expected<void> embedded = ref.embed(path_from_utf8(file.path)); !embedded) {
                Log::warning("Cannot embed {} {}", file.path, embedded.error().what());
                continue;
            }
        } else {
            ref.path = relativeTo(file.path, projectDir);
            ref.embedded = false;
            const std::uintmax_t size = std::filesystem::file_size(path_from_utf8(file.path), error);
            ref.size_bytes = error ? 0 : static_cast<decltype(ref.size_bytes)>(size);
        }
        recording.files.push_back(std::move(ref));
    }
    return project;
}
