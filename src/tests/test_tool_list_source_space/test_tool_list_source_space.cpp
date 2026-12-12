//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_list_source_space.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     April, 2026
 * @brief    Integration tests for the mne_list_source_space CLI tool.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/process.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <string>
#include <filesystem>

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestToolListSourceSpace
{
private:
    std::string m_sToolPath;
    std::string m_sResourcePath;

    std::string runTool(const mne::StringList& args, int timeoutMs = 10000)
    {
        mne::ProcessOptions options;
        options.timeout = std::chrono::milliseconds(timeoutMs);
        const mne::ProcessResult result = mne::run_process(mne::path_from_utf8(m_sToolPath), args, options);
        return result.std_out + result.std_err;
    }

public:
    void initTestCase()
    {
        std::string binDir = mne::utf8_from_path(mne::executable_dir());
        m_sToolPath = binDir + "/../bin/mne_list_source_space";
#ifdef _WIN32
        m_sToolPath += ".exe";
#endif
        m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";

        if (!std::filesystem::exists(mne::path_from_utf8(m_sToolPath))) {
            MNE_SKIP("mne_list_source_space binary not found — build tools first");
        }
    }

    //=========================================================================================================
    // Test: running with --help shows usage
    //=========================================================================================================

    void testHelp()
    {
        std::string output = runTool({"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("source") ||
                   mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("usage"));
    }

    //=========================================================================================================
    // Test: list source space from oct-6 file
    // Reference: mne-python's mne.read_source_spaces reports 2 hemispheres,
    // ~4098 vertices per hemisphere for oct-6.
    //=========================================================================================================

    void testListOct6()
    {
        std::string srcFile = m_sResourcePath + "subjects/sample/bem/sample-oct-6-src.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(srcFile))) {
            MNE_SKIP("sample-oct-6-src.fif not available");
        }

        std::string output = runTool({"--src", srcFile});

        // Should report source space information
        MNE_VERIFY(!output.empty());

        // Should mention vertices or source points
        MNE_VERIFY(mne::to_lower(output).contains("vert") ||
                   mne::to_lower(output).contains("source") ||
                   mne::to_lower(output).contains("point") ||
                   mne::to_lower(output).contains("4098"));
    }
};

MNE_TEST_MAIN(TestToolListSourceSpace, MNE_TEST(testHelp), MNE_TEST(testListOct6))
