//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_command_line.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    What MNE Analyze and MNE Inspect open from their command line and from files dropped on their window:
 *           files of any kind and FreeSurfer subject folders, apart from the options of the shared frame and a
 *           session; and the subject a file lies beside.
 */

#ifndef MNE_ANALYZE_COMMAND_LINE_H
#define MNE_ANALYZE_COMMAND_LINE_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A FreeSurfer subject: SUBJECTS_DIR and the subject's folder in it.
 *
 * @since 3.0.0
 */
struct AnalyzeSubjectFolder
{
    std::filesystem::path subjects_dir{}; /**< SUBJECTS_DIR. */
    std::string subject{};                /**< The subject's folder in it, e.g. "sample". */
};

//=============================================================================================================
/**
 * @param[in] folder    A folder.
 *
 * @return The subject if @p folder is a FreeSurfer subject (it has surf/), else nothing.
 *
 * @since 3.0.0
 */
std::optional<AnalyzeSubjectFolder> analyze_subject_folder(const std::filesystem::path& folder);

//=============================================================================================================
/**
 * Finds the subject a file belongs to by where it lies, as MNE lays out its data: a file in a subject's folder
 * (\<SUBJECTS_DIR\>/\<subject\>/bem/sample-oct-6-src.fif, .../surf/lh.white, .../mri/T1.mgz), or a measurement in
 * \<data\>/MEG/\<subject\>/ with \<data\>/subjects/\<subject\> beside it (the MNE sample data), else in
 * @p subjects_dir.
 *
 * @param[in] file          A file.
 * @param[in] subjects_dir  SUBJECTS_DIR to look in last, e.g. the variable's value; empty for none.
 *
 * @return The subject, or nothing if none is found.
 *
 * @since 3.0.0
 */
std::optional<AnalyzeSubjectFolder> analyze_subject_beside(const std::filesystem::path& file, const std::filesystem::path& subjects_dir = {});

//=============================================================================================================
/**
 * Finds the subject a source estimate file (.stc, -stc.h5) belongs to by where it lies and its name, as MNE-Python's
 * examples save them: an estimate morphed to another subject and saved beside the measurement starts with that
 * subject's name ("fsaverage_audvis-meg-lh.stc" in MEG/sample is fsaverage's) when it is a subject of the same
 * SUBJECTS_DIR; else analyze_subject_beside().
 *
 * @param[in] file          An estimate file.
 * @param[in] subjects_dir  SUBJECTS_DIR to look in last; empty for none.
 *
 * @return The subject, or nothing if none is found.
 *
 * @since 3.0.0
 */
std::optional<AnalyzeSubjectFolder> analyze_estimate_subject(const std::filesystem::path& file, const std::filesystem::path& subjects_dir = {});

//=============================================================================================================
/**
 * @brief The command line of MNE Analyze or MNE Inspect split into what the shared frame reads and what the
 * application opens.
 *
 * @since 3.0.0
 */
struct AnalyzeCommandLine
{
    std::vector<std::string> frame_arguments{}; /**< The program, the frame's options with their values and a session (.json). */
    std::vector<std::filesystem::path> paths{}; /**< The files and FreeSurfer subject folders to open, in their order. */

    //=========================================================================================================
    /**
     * @return Pointers to frame_arguments for Application::run(); valid while this command line lives unchanged.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<char*> frame_argv();
};

//=============================================================================================================
/**
 * Splits a command line: options (with the values of --backend, --size and --frames) and a session file (.json)
 * stay for the frame, every other argument is a file or a subject folder to open.
 *
 * @param[in] arguments     The command line, the program first.
 *
 * @return The split command line.
 *
 * @since 3.0.0
 */
AnalyzeCommandLine analyze_command_line(std::span<char* const> arguments);

} // namespace mne

#endif // MNE_ANALYZE_COMMAND_LINE_H
