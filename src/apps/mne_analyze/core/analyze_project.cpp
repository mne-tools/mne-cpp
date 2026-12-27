//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_project.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MNA projects in MNE Analyze: resolving and extracting their files, writing a project of opened files.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_project.h"

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <set>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

std::string generic(const std::filesystem::path& path)
{
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

std::string bids_folder(ProjectFileRole role)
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
        case ProjectFileRole::Raw:
        case ProjectFileRole::Covariance:
        case ProjectFileRole::Forward:
        case ProjectFileRole::Inverse:
            return "meg";
        case ProjectFileRole::SourceEstimate:
            return "source";
        default:
            return "other";
    }
}

/** The project name in lower case with every run of other characters than a-z and 0-9 as one '_'. */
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
    return out.empty() ? std::string("project") : out;
}

std::string relative_to(const std::filesystem::path& file, const std::filesystem::path& dir)
{
    const std::filesystem::path relative = file.lexically_normal().lexically_relative(dir.lexically_normal());
    return relative.empty() ? generic(file) : generic(relative);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

AnalyzeFileKind mne::analyze_kind_of_role(ProjectFileRole role) noexcept
{
    switch (role) {
        case ProjectFileRole::Raw:
            return AnalyzeFileKind::Raw;
        case ProjectFileRole::Forward:
            return AnalyzeFileKind::Forward;
        case ProjectFileRole::Inverse:
            return AnalyzeFileKind::Inverse;
        case ProjectFileRole::Covariance:
            return AnalyzeFileKind::Covariance;
        case ProjectFileRole::SourceEstimate:
            return AnalyzeFileKind::SourceEstimate;
        case ProjectFileRole::Surface:
            return AnalyzeFileKind::Surface;
        case ProjectFileRole::Annotation:
            return AnalyzeFileKind::Annotation;
        case ProjectFileRole::Transform:
            return AnalyzeFileKind::Transform;
        case ProjectFileRole::SourceSpace:
            return AnalyzeFileKind::SourceSpace;
        case ProjectFileRole::Evoked:
            return AnalyzeFileKind::Evoked;
        // A BEM role names surfaces or a solution, a digitizer role a measurement or a points file: the file says
        default:
            return AnalyzeFileKind::Unknown;
    }
}

//=============================================================================================================

ProjectFileRole mne::analyze_role_of_kind(AnalyzeFileKind kind) noexcept
{
    switch (kind) {
        case AnalyzeFileKind::Raw:
            return ProjectFileRole::Raw;
        case AnalyzeFileKind::Evoked:
            return ProjectFileRole::Evoked;
        case AnalyzeFileKind::Covariance:
            return ProjectFileRole::Covariance;
        case AnalyzeFileKind::Forward:
            return ProjectFileRole::Forward;
        case AnalyzeFileKind::Inverse:
            return ProjectFileRole::Inverse;
        case AnalyzeFileKind::SourceSpace:
            return ProjectFileRole::SourceSpace;
        case AnalyzeFileKind::SourceEstimate:
            return ProjectFileRole::SourceEstimate;
        case AnalyzeFileKind::Surface:
            return ProjectFileRole::Surface;
        case AnalyzeFileKind::Annotation:
            return ProjectFileRole::Annotation;
        case AnalyzeFileKind::Bem:
        case AnalyzeFileKind::BemSolution:
            return ProjectFileRole::Bem;
        case AnalyzeFileKind::Transform:
            return ProjectFileRole::Transform;
        case AnalyzeFileKind::Digitizer:
            return ProjectFileRole::Digitizer;
        default:
            return ProjectFileRole::Custom;
    }
}

//=============================================================================================================

std::filesystem::path mne::analyze_project_extraction_root(const Project& project)
{
    std::error_code error;
    std::filesystem::path root = std::filesystem::temp_directory_path(error);
    return root / path_from_utf8("mne_analyze_" + slug(project.name));
}

//=============================================================================================================

std::vector<AnalyzeProjectFile> mne::resolve_analyze_project_files(Project& project, const std::filesystem::path& project_file, const std::filesystem::path& extract_root,
                                                                   std::vector<std::string>* missing)
{
    std::error_code error;
    const std::filesystem::path projectDir = std::filesystem::absolute(project_file, error).parent_path();
    std::vector<AnalyzeProjectFile> files;
    for (Subject& subject : project.subjects) {
        for (Session& session : subject.sessions) {
            for (Recording& recording : session.recordings) {
                for (ProjectFileRef& ref : recording.files) {
                    AnalyzeProjectFile file;
                    file.reference = ref.path;
                    file.subject = subject.id;
                    file.role = ref.role;
                    file.embedded = ref.embedded;
                    file.processing = ref.extras["analyze_processing"].to_array();
                    if (ref.embedded && !ref.data.empty()) {
                        file.path = extract_root / path_from_utf8(ref.path);
                        std::filesystem::create_directories(file.path.parent_path(), error);
                        if (!write_file_bytes(file.path, ref.data)) {
                            if (missing != nullptr) {
                                missing->push_back(ref.path);
                            }
                            continue;
                        }
                    } else {
                        // ".." resolves lexically, as written; the system would follow links out of the project's folder
                        file.path = (projectDir / path_from_utf8(ref.path)).lexically_normal();
                        if (!std::filesystem::exists(file.path, error)) {
                            if (missing != nullptr) {
                                missing->push_back(ref.path);
                            }
                            continue;
                        }
                        ref.path = generic(file.path);
                    }
                    files.push_back(std::move(file));
                }
            }
        }
    }
    return files;
}

//=============================================================================================================

Project mne::build_analyze_export_project(const Project& opened, const std::vector<AnalyzeExportFile>& files, const std::filesystem::path& project_file, bool embed,
                                          const std::string& subject)
{
    // The roles MNE Analyze shows and replaces with the files it has open
    static const std::set<ProjectFileRole> owned = {ProjectFileRole::Surface, ProjectFileRole::Annotation, ProjectFileRole::Bem, ProjectFileRole::Digitizer,
                                                    ProjectFileRole::Transform, ProjectFileRole::SourceSpace, ProjectFileRole::Evoked, ProjectFileRole::Raw,
                                                    ProjectFileRole::Covariance, ProjectFileRole::Forward, ProjectFileRole::Inverse, ProjectFileRole::SourceEstimate};
    std::error_code error;
    const std::filesystem::path projectDir = std::filesystem::absolute(project_file, error).parent_path();
    Project project;
    if (!opened.subjects.empty() && !opened.subjects[0].sessions.empty() && !opened.subjects[0].sessions[0].recordings.empty()) {
        project = opened;
        project.modified = std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());
        auto& refs = project.subjects[0].sessions[0].recordings[0].files;
        std::erase_if(refs, [](const ProjectFileRef& ref) { return owned.contains(ref.role); });
        for (ProjectFileRef& ref : refs) {
            const std::filesystem::path source = path_from_utf8(ref.path);
            if (embed && !ref.embedded && ref.embed(source)) {
                ref.path = project.subjects[0].id + "/" + project.subjects[0].sessions[0].id + "/passthrough/" + utf8_from_path(source.filename());
            } else if (!embed && ref.embedded && !ref.data.empty()) {
                const std::filesystem::path out = projectDir / source.filename();
                if (ref.extract(out)) {
                    ref.path = relative_to(out, projectDir);
                }
            } else if (!embed && !ref.embedded) {
                ref.path = relative_to(source, projectDir);
            }
        }
    } else {
        project.name = "MNE Analyze session";
        project.description = "Written by MNE Analyze";
        project.mna_version = std::string(Project::CURRENT_SCHEMA_VERSION);
        Subject newSubject;
        newSubject.id = subject.empty() ? std::string("subject") : subject;
        Session session;
        session.id = "session-01";
        session.recordings.emplace_back().id = "recording-01";
        newSubject.sessions.push_back(std::move(session));
        project.subjects.push_back(std::move(newSubject));
    }
    Recording& recording = project.subjects[0].sessions[0].recordings[0];
    for (const AnalyzeExportFile& file : files) {
        ProjectFileRef ref;
        ref.role = file.role;
        if (!file.processing.empty()) {
            ref.extras.insert("analyze_processing", file.processing);
        }
        const std::string extension = utf8_from_path(file.path.extension());
        ref.format = extension.empty() ? std::string() : extension.substr(1);
        if (embed) {
            ref.path = "sub-" + project.subjects[0].id + "/ses-" + project.subjects[0].sessions[0].id + "/" + bids_folder(ref.role) + "/" + utf8_from_path(file.path.filename());
            if (!ref.embed(file.path)) {
                continue;
            }
        } else {
            ref.path = relative_to(std::filesystem::absolute(file.path, error), projectDir);
            ref.embedded = false;
            const std::uintmax_t size = std::filesystem::file_size(file.path, error);
            ref.size_bytes = error ? 0 : static_cast<std::int64_t>(size);
        }
        recording.files.push_back(std::move(ref));
    }
    return project;
}
