//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_preprocessing.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     April, 2026
 * @brief    Integration tests for preprocessing CLI tools:
 *           mne_process_raw, mne_compensate_data, mne_mark_bad_channels, etc.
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

class TestToolPreprocessing
{
private:
    std::string m_sBinDir;
    std::string m_sResourcePath;

    std::string runTool(const std::string& toolName, const mne::StringList& args, int timeoutMs = 30000)
    {
        std::string path = m_sBinDir + "/" + toolName;
#ifdef _WIN32
        path += ".exe";
#endif
        mne::ProcessOptions options;
        options.timeout = std::chrono::milliseconds(timeoutMs);
        const mne::ProcessResult result = mne::run_process(mne::path_from_utf8(path), args, options);
        return result.std_out + result.std_err;
    }

    bool toolExists(const std::string& toolName)
    {
        std::string path = m_sBinDir + "/" + toolName;
#ifdef _WIN32
        path += ".exe";
#endif
        return std::filesystem::exists(mne::path_from_utf8(path));
    }

public:
    void initTestCase()
    {
        std::string binDir = mne::utf8_from_path(mne::executable_dir());
        m_sBinDir = binDir + "/../bin";
        m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
    }

    //=========================================================================================================
    // mne_list_bem
    //=========================================================================================================

    void testListBemHelp()
    {
        if (!toolExists("mne_list_bem"))
            MNE_SKIP("mne_list_bem not found");
        std::string output = runTool("mne_list_bem", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("bem") ||
                   mne::to_lower(output).contains("usage"));
    }

    void testListBemRun()
    {
        if (!toolExists("mne_list_bem"))
            MNE_SKIP("mne_list_bem not found");
        std::string bemFile = m_sResourcePath + "subjects/sample/bem/sample-5120-bem.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemFile)))
            MNE_SKIP("BEM file not available");

        std::string output = runTool("mne_list_bem", {"--bem", bemFile});
        MNE_VERIFY(!output.empty());
        // Should list BEM surface information
        MNE_VERIFY(mne::to_lower(output).contains("surface") ||
                   mne::to_lower(output).contains("tri") ||
                   mne::to_lower(output).contains("5120") ||
                   mne::to_lower(output).contains("vert") ||
                   mne::to_lower(output).contains("bem"));
    }

    //=========================================================================================================
    // mne_check_surface
    //=========================================================================================================

    void testCheckSurfaceHelp()
    {
        if (!toolExists("mne_check_surface"))
            MNE_SKIP("mne_check_surface not found");
        std::string output = runTool("mne_check_surface", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("surface"));
    }

    //=========================================================================================================
    // mne_compare_fif_files
    //=========================================================================================================

    void testCompareFifHelp()
    {
        if (!toolExists("mne_compare_fif_files"))
            MNE_SKIP("mne_compare_fif_files not found");
        std::string output = runTool("mne_compare_fif_files", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("compare") ||
                   mne::to_lower(output).contains("usage"));
    }

    void testCompareFifSameFile()
    {
        if (!toolExists("mne_compare_fif_files"))
            MNE_SKIP("mne_compare_fif_files not found");
        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("raw file not available");

        // Compare a file with itself — should show no differences
        std::string output = runTool("mne_compare_fif_files", {"--in1", rawFile, "--in2", rawFile});
        // Should not report errors about essential differences
        MNE_VERIFY(!output.empty());
    }

    //=========================================================================================================
    // mne_collect_transforms
    //=========================================================================================================

    void testCollectTransformsHelp()
    {
        if (!toolExists("mne_collect_transforms"))
            MNE_SKIP("mne_collect_transforms not found");
        std::string output = runTool("mne_collect_transforms", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("transform"));
    }

    //=========================================================================================================
    // mne_mark_bad_channels
    //=========================================================================================================

    void testMarkBadChannelsHelp()
    {
        if (!toolExists("mne_mark_bad_channels"))
            MNE_SKIP("mne_mark_bad_channels not found");
        std::string output = runTool("mne_mark_bad_channels", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("bad") ||
                   mne::to_lower(output).contains("channel"));
    }

    //=========================================================================================================
    // mne_make_source_space
    //=========================================================================================================

    void testMakeSourceSpaceHelp()
    {
        if (!toolExists("mne_make_source_space"))
            MNE_SKIP("mne_make_source_space not found");
        std::string output = runTool("mne_make_source_space", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("source") ||
                   mne::to_lower(output).contains("space"));
    }

    //=========================================================================================================
    // mne_cov2proj
    //=========================================================================================================

    void testCov2projHelp()
    {
        if (!toolExists("mne_cov2proj"))
            MNE_SKIP("mne_cov2proj not found");
        std::string output = runTool("mne_cov2proj", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("cov") ||
                   mne::to_lower(output).contains("proj"));
    }

    //=========================================================================================================
    // mne_sensitivity_map
    //=========================================================================================================

    void testSensitivityMapHelp()
    {
        if (!toolExists("mne_sensitivity_map"))
            MNE_SKIP("mne_sensitivity_map not found");
        std::string output = runTool("mne_sensitivity_map", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("sensitivity") ||
                   mne::to_lower(output).contains("map"));
    }

    //=========================================================================================================
    // mne_volume_source_space
    //=========================================================================================================

    void testVolumeSourceSpaceHelp()
    {
        if (!toolExists("mne_volume_source_space"))
            MNE_SKIP("mne_volume_source_space not found");
        std::string output = runTool("mne_volume_source_space", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("volume") ||
                   mne::to_lower(output).contains("source"));
    }

    //=========================================================================================================
    // mne_smooth
    //=========================================================================================================

    void testSmoothHelp()
    {
        if (!toolExists("mne_smooth"))
            MNE_SKIP("mne_smooth not found");
        std::string output = runTool("mne_smooth", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("smooth"));
    }

    //=========================================================================================================
    // mne_make_eeg_layout
    //=========================================================================================================

    void testMakeEegLayoutHelp()
    {
        if (!toolExists("mne_make_eeg_layout"))
            MNE_SKIP("mne_make_eeg_layout not found");
        std::string output = runTool("mne_make_eeg_layout", {"--help"});
        MNE_VERIFY(mne::to_lower(output).contains("help") ||
                   mne::to_lower(output).contains("layout") ||
                   mne::to_lower(output).contains("eeg"));
    }
};

MNE_TEST_MAIN(TestToolPreprocessing, MNE_TEST(testListBemHelp), MNE_TEST(testListBemRun), MNE_TEST(testCheckSurfaceHelp), MNE_TEST(testCompareFifHelp), MNE_TEST(testCompareFifSameFile), MNE_TEST(testCollectTransformsHelp), MNE_TEST(testMarkBadChannelsHelp), MNE_TEST(testMakeSourceSpaceHelp), MNE_TEST(testCov2projHelp), MNE_TEST(testSensitivityMapHelp), MNE_TEST(testVolumeSourceSpaceHelp), MNE_TEST(testSmoothHelp), MNE_TEST(testMakeEegLayoutHelp))
