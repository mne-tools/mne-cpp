//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_command_line.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    What MNE Analyze and MNE Inspect open from their command line and from dropped files.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_command_line.h"

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <string_view>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::optional<AnalyzeSubjectFolder> mne::analyze_subject_folder(const std::filesystem::path& folder)
{
    std::error_code error;
    if (folder.empty() || !std::filesystem::is_directory(folder / "surf", error)) {
        return std::nullopt;
    }
    // "subjects/sample/" names the subject by its last element, not by the empty one after the slash
    const std::filesystem::path normal = folder.lexically_normal();
    const std::filesystem::path subject = normal.has_filename() ? normal : normal.parent_path();
    AnalyzeSubjectFolder found;
    found.subjects_dir = subject.parent_path();
    found.subject = utf8_from_path(subject.filename());
    return found;
}

//=============================================================================================================

std::optional<AnalyzeSubjectFolder> mne::analyze_subject_beside(const std::filesystem::path& file, const std::filesystem::path& subjects_dir)
{
    const std::filesystem::path absolute = std::filesystem::absolute(file).lexically_normal();
    // A file of a subject's folder: <SUBJECTS_DIR>/<subject>/{surf,label,bem,mri}/..., at most two folders deeper
    std::filesystem::path folder = absolute.parent_path();
    for (int depth = 0; depth < 3 && folder.has_relative_path(); ++depth, folder = folder.parent_path()) {
        static constexpr std::array<std::string_view, 4> kParts = {"surf", "label", "bem", "mri"};
        const std::string name = utf8_from_path(folder.filename());
        if (std::ranges::find(kParts, name) != kParts.end()) {
            if (std::optional<AnalyzeSubjectFolder> subject = analyze_subject_folder(folder.parent_path())) {
                return subject;
            }
        }
    }
    // A measurement of the MNE layout: <data>/MEG/<subject>/<file> beside <data>/subjects/<subject>
    const std::filesystem::path measurement = absolute.parent_path();
    if (utf8_from_path(measurement.parent_path().filename()) == "MEG") {
        const std::filesystem::path subject = measurement.filename();
        if (std::optional<AnalyzeSubjectFolder> beside = analyze_subject_folder(measurement.parent_path().parent_path() / "subjects" / subject)) {
            return beside;
        }
        if (!subjects_dir.empty()) {
            return analyze_subject_folder(subjects_dir / subject);
        }
    }
    return std::nullopt;
}

//=============================================================================================================

std::optional<AnalyzeSubjectFolder> mne::analyze_estimate_subject(const std::filesystem::path& file, const std::filesystem::path& subjects_dir)
{
    std::optional<AnalyzeSubjectFolder> beside = analyze_subject_beside(file, subjects_dir);
    if (!beside) {
        return std::nullopt;
    }
    const std::string name = utf8_from_path(file.filename());
    if (const std::size_t end = name.find('_'); end != std::string::npos && name.substr(0, end) != beside->subject) {
        if (std::optional<AnalyzeSubjectFolder> named = analyze_subject_folder(beside->subjects_dir / path_from_utf8(name.substr(0, end)))) {
            return named;
        }
    }
    return beside;
}

//=============================================================================================================

AnalyzeCommandLine mne::analyze_command_line(std::span<char* const> arguments)
{
    AnalyzeCommandLine line;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string_view argument(arguments[i]);
        if (i == 0 || argument.starts_with("-") || argument.ends_with(".json")) {
            line.frame_arguments.emplace_back(argument);
            // The frame's options with a value keep it
            if ((argument == "--backend" || argument == "--size" || argument == "--frames") && i + 1 < arguments.size()) {
                line.frame_arguments.emplace_back(arguments[++i]);
            }
            continue;
        }
        line.paths.push_back(path_from_utf8(argument));
    }
    return line;
}

//=============================================================================================================

std::vector<char*> AnalyzeCommandLine::frame_argv()
{
    std::vector<char*> argv;
    argv.reserve(frame_arguments.size());
    for (std::string& argument : frame_arguments) {
        argv.push_back(argument.data());
    }
    return argv;
}
