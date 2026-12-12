//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     freesurfer_stub.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Installs the mne_freesurfer_stub executable as a fake FreeSurfer and reads back the calls it recorded.
 *
 * The stub (common/freesurfer_stub/freesurfer_stub.cpp) is copied into <home>/bin under the name of every FreeSurfer
 * program a tool runs. The test runs the tool with processOptions() (mne::run_process()); afterwards calls() lists each
 * program run, in order, as its name followed by its arguments:
 *
 * @code
 * FreeSurferStub stub(mne::utf8_from_path(m_tempDir.file_path("fs")), DATA_DIR);
 * MNE_VERIFY(stub.install({"mri_watershed"}));
 * const mne::ProcessResult run = mne::run_process(tool, args, stub.processOptions());
 * ...
 * MNE_COMPARE(stub.calls().front().front(), std::string("mri_watershed"));
 * @endcode
 *
 * It links mne_base.
 */

#ifndef MNE_TESTFRAMES_FREESURFER_STUB_H
#define MNE_TESTFRAMES_FREESURFER_STUB_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/process.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

//=============================================================================================================
/**
 * @brief A fake $FREESURFER_HOME whose bin directory holds copies of mne_freesurfer_stub.
 */
class FreeSurferStub
{
public:
    /**
     * @param[in] home       Directory to use as $FREESURFER_HOME (created on install()), a UTF-8 path.
     * @param[in] fixtures   Directory holding the files the stub copies as program outputs.
     */
    FreeSurferStub(std::string home, std::string fixtures)
    : m_home(std::move(home))
    , m_fixtures(std::move(fixtures))
    {
    }

    /** The fake $FREESURFER_HOME. */
    std::string home() const
    {
        return m_home;
    }

    /** The fake $FREESURFER_HOME/bin. */
    std::string binDir() const
    {
        return m_home + "/bin";
    }

    /** The file the stub appends its calls to. */
    std::string logFile() const
    {
        return m_home + "/calls.log";
    }

    /**
     * Copies the stub into binDir() once per program name (also with .exe on Windows, for PATH lookups).
     *
     * @param[in] programs   FreeSurfer program names.
     * @return Whether every copy succeeded.
     */
    bool install(const std::vector<std::string>& programs) const
    {
        std::error_code error;
        std::filesystem::create_directories(mne::path_from_utf8(binDir()), error);
        if (!std::filesystem::is_directory(mne::path_from_utf8(binDir())))
            return false;
        std::vector<std::string> names;
        for (const std::string& program : programs) {
            names.push_back(program);
#ifdef _WIN32
            names.push_back(program + ".exe");
#endif
        }
        for (const std::string& name : names) {
            const std::filesystem::path target = mne::path_from_utf8(binDir() + "/" + name);
            std::filesystem::remove(target, error);
            if (!std::filesystem::copy_file(mne::path_from_utf8(MNE_FREESURFER_STUB), target, error) || error)
                return false;
            std::filesystem::permissions(target, std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec,
                                         std::filesystem::perm_options::add, error);
        }
        return true;
    }

    /**
     * The options of a run of a tool: the test's environment with FREESURFER_HOME, the stub's settings and binDir()
     * first on PATH, without MNE_BIN_DIR and MNE_ROOT.
     *
     * @param[in] fail   Comma-separated program names that exit with code 3.
     * @param[in] omit   Comma-separated output file names the stub does not write.
     */
    mne::ProcessOptions processOptions(const std::string& fail = std::string(), const std::string& omit = std::string()) const
    {
#ifdef _WIN32
        const char separator = ';';
#else
        const char separator = ':';
#endif
        const char* path = std::getenv("PATH");
        mne::ProcessOptions options;
        options.environment = {{"FREESURFER_HOME", m_home},
                               {"FS_STUB_LOG", logFile()},
                               {"FS_STUB_FIXTURES", m_fixtures},
                               {"FS_STUB_FAIL", fail},
                               {"FS_STUB_OMIT", omit},
                               {"PATH", mne::utf8_from_path(mne::path_from_utf8(binDir()).make_preferred()) + separator + (path != nullptr ? path : "")}};
        options.removed_environment = {"MNE_BIN_DIR", "MNE_ROOT"};
        return options;
    }

    /** Each recorded call as the program name followed by its arguments, in call order. */
    std::vector<std::vector<std::string>> calls() const
    {
        std::vector<std::vector<std::string>> result;
        std::ifstream file(mne::path_from_utf8(logFile()));
        std::string line;
        while (std::getline(file, line)) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (!line.empty())
                result.push_back(mne::split(line, '\t'));
        }
        return result;
    }

    /** @return The recorded call @p index, or an empty list if there are fewer calls (QList::value()). */
    std::vector<std::string> call(std::size_t index) const
    {
        const std::vector<std::vector<std::string>> all = calls();
        return index < all.size() ? all[index] : std::vector<std::string>();
    }

    /** Forgets the recorded calls. */
    void clearCalls() const
    {
        std::error_code error;
        std::filesystem::remove(mne::path_from_utf8(logFile()), error);
    }

private:
    std::string m_home;
    std::string m_fixtures;
};

#endif // MNE_TESTFRAMES_FREESURFER_STUB_H
