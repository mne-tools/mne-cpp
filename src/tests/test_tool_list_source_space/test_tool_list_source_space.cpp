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
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cmath>
#include <fstream>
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
    void testHeadCoordinates()
    {
        const auto src = m_sResourcePath + "subjects/sample/bem/sample-oct-6-src.fif";
        const auto trans = m_sResourcePath + "MEG/sample/all-trans.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(src)) || !std::filesystem::exists(mne::path_from_utf8(trans))) {
            MNE_SKIP("Sample source space and transform required");
        }
        mne::TemporaryDirectory dir;
        const auto vert = dir.file_path("sources.vert");
        const auto dip = dir.file_path("sources.dip");
        const auto invoke = [&](const mne::StringList& args) {
            return mne::run_process(mne::path_from_utf8(m_sToolPath), args, {});
        };
        const auto missing = invoke({"--src", src, "--coord", "head", "--vert", mne::utf8_from_path(vert), "--json"});
        MNE_VERIFY(missing.exit_code == 1 && missing.std_out.empty() && missing.std_err.contains("--trans"));
        MNE_VERIFY(!std::filesystem::exists(vert));
        const auto result = invoke({"--src", src, "--coord", "head", "--trans", trans, "--vert", mne::utf8_from_path(vert),
                                    "--dip", mne::utf8_from_path(dip), "--json"});
        MNE_VERIFY2(result.exit_code == 0, result.std_err);
        const auto json = mne::JSONDocument::from_json(result.std_out);
        MNE_VERIFY(json["frame"].to_string() == "head" && json["unit"].to_string() == "mm");
        const auto spaces = json["spaces"].to_array();
        MNE_COMPARE(spaces.size(), 2u);
        MNE_COMPARE(spaces.at(0)["listed"].to_integer(), 4098);
        MNE_COMPARE(spaces.at(1)["listed"].to_integer(), 4098);
        // MNE-Python read_source_spaces and apply_trans on the first active vertex of each hemisphere.
        // A vertex index is local to the hemisphere. The dipole number runs across both.
        std::ifstream vertices(vert);
        std::ifstream dipoles(dip);
        for (int i = 1; i <= 8196; ++i) {
            int vertex = 0, number = 0;
            double x, y, z, dx, dy, dz, nx, ny, nz;
            MNE_VERIFY(vertices >> vertex >> x >> y >> z);
            MNE_VERIFY(dipoles >> number >> dx >> dy >> dz >> nx >> ny >> nz);
            MNE_COMPARE(number, i);
            MNE_VERIFY(std::abs(x - dx) <= 0.0006 && std::abs(y - dy) <= 0.0006 && std::abs(z - dz) <= 0.0006);
            if (i == 1 || i == 4099) {
                const bool left = i == 1;
                MNE_COMPARE(vertex, left ? 14 : 30);
                MNE_VERIFY(std::abs(x - (left ? -24.4344 : 9.9983)) < 0.0002);
                MNE_VERIFY(std::abs(y - (left ? -51.9297 : -50.6788)) < 0.0002);
                MNE_VERIFY(std::abs(z - (left ? 93.7268 : 94.0817)) < 0.0002);
                MNE_VERIFY(std::abs(nx - (left ? 0.5626 : 0.2160)) < 0.0002);
                MNE_VERIFY(std::abs(ny - (left ? -0.7456 : -0.2695)) < 0.0002);
                MNE_VERIFY(std::abs(nz - (left ? 0.3571 : 0.9384)) < 0.0002);
            }
        }
        MNE_VERIFY((vertices >> std::ws).eof() && (dipoles >> std::ws).eof());
    }
};

MNE_TEST_MAIN(TestToolListSourceSpace, MNE_TEST(testHelp), MNE_TEST(testListOct6), MNE_TEST(testHeadCoordinates))
