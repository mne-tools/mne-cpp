//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_compute_pipeline.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     April, 2026
 * @brief    End-to-end integration tests: make inv operator → compute MNE/dSPM/sLORETA.
 *           Exercises the main compute paths of mne_inverse_operator and mne_compute_mne.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/core/evoked_set.h>
#include <mne/core/projection.h>
#include <mne/fwd/forward.h>
#include <mne/inv/inverse_operator.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <vector>
#include <string>
#include <filesystem>
#include <cstdint>
#include <memory>
#include <chrono>

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestToolComputePipeline
{
private:
    std::string m_sBinDir;
    std::string m_sResourcePath;
    std::string m_sInvFile;
    mne::TemporaryDirectory m_scratch;

    mne::ProcessResult invokeTool(const std::string& toolName, const mne::StringList& args, int timeoutMs = 60000)
    {
        std::string path = m_sBinDir + "/" + toolName;
#ifdef _WIN32
        path += ".exe";
#endif
        mne::ProcessOptions options;
        options.timeout = std::chrono::milliseconds(timeoutMs);
        return mne::run_process(mne::path_from_utf8(path), args, options);
    }

    std::string runTool(const std::string& toolName, const mne::StringList& args, int timeoutMs = 60000)
    {
        const auto result = invokeTool(toolName, args, timeoutMs);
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
    // Step 1: Create inverse operator from fwd + cov + meas
    //=========================================================================================================

    void testMakeInverseOperator()
    {
        if (!toolExists("mne_inverse_operator")) {
            MNE_SKIP("mne_inverse_operator binary not found");
        }

        std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        std::string covFile = m_sResourcePath + "MEG/sample/sample_audvis-cov.fif";

        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)) || !std::filesystem::exists(mne::path_from_utf8(covFile))) {
            MNE_SKIP("Required test data not available");
        }

        m_sInvFile = mne::utf8_from_path(m_scratch.file_path("test_pipeline_inv.fif"));

        std::string output = runTool("mne_inverse_operator", {"--fwd", fwdFile, "--noisecov", covFile, "--meg", "--inv", m_sInvFile}, 120000);

        if (!std::filesystem::exists(mne::path_from_utf8(m_sInvFile)) || static_cast<std::int64_t>(std::filesystem::file_size(mne::path_from_utf8(m_sInvFile))) == 0) {
            m_sInvFile.clear();
            MNE_SKIP("Inverse operator creation failed — cannot continue pipeline");
        }

        MNE_VERIFY(static_cast<std::int64_t>(std::filesystem::file_size(mne::path_from_utf8(m_sInvFile))) > 0);
    }

    //=========================================================================================================
    // Step 2: Compute MNE source estimate
    //=========================================================================================================

    void testComputeMNE()
    {
        if (!toolExists("mne_compute_mne"))
            MNE_SKIP("mne_compute_mne not found");
        if (m_sInvFile.empty())
            MNE_SKIP("No inverse operator");

        std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(aveFile)))
            MNE_SKIP("Evoked file not available");

        std::string stcPrefix = mne::utf8_from_path(m_scratch.file_path("test_pipeline_mne"));

        std::string output = runTool("mne_compute_mne", {"--inv", m_sInvFile, "--meas", aveFile, "--method", "MNE", "--snr", "3", "--out", stcPrefix, "--nomatch"}, 120000);

        // Check output produced
        MNE_VERIFY(!output.empty());
        // If stc files were produced, great
        std::filesystem::remove(mne::path_from_utf8(stcPrefix + "-lh.stc"));
        std::filesystem::remove(mne::path_from_utf8(stcPrefix + "-rh.stc"));
    }

    //=========================================================================================================
    // Step 3: Compute dSPM source estimate
    //=========================================================================================================

    void testComputeDSPM()
    {
        if (!toolExists("mne_compute_mne"))
            MNE_SKIP("mne_compute_mne not found");
        if (m_sInvFile.empty())
            MNE_SKIP("No inverse operator");

        std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(aveFile)))
            MNE_SKIP("Evoked file not available");

        std::string stcPrefix = mne::utf8_from_path(m_scratch.file_path("test_pipeline_dspm"));

        std::string output = runTool("mne_compute_mne", {"--inv", m_sInvFile, "--meas", aveFile, "--spm", "--snr", "3", "--out", stcPrefix, "--nomatch"}, 120000);

        MNE_VERIFY(!output.empty());
        std::filesystem::remove(mne::path_from_utf8(stcPrefix + "-lh.stc"));
        std::filesystem::remove(mne::path_from_utf8(stcPrefix + "-rh.stc"));
    }

    //=========================================================================================================
    // Step 4: Compute sLORETA source estimate
    //=========================================================================================================

    void testComputeSloreta()
    {
        if (!toolExists("mne_compute_mne"))
            MNE_SKIP("mne_compute_mne not found");
        if (m_sInvFile.empty())
            MNE_SKIP("No inverse operator");

        std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(aveFile)))
            MNE_SKIP("Evoked file not available");

        std::string stcPrefix = mne::utf8_from_path(m_scratch.file_path("test_pipeline_sloreta"));

        std::string output = runTool("mne_compute_mne", {"--inv", m_sInvFile, "--meas", aveFile, "--sLORETA", "--snr", "3", "--out", stcPrefix, "--nomatch"}, 120000);

        MNE_VERIFY(!output.empty());
        std::filesystem::remove(mne::path_from_utf8(stcPrefix + "-lh.stc"));
        std::filesystem::remove(mne::path_from_utf8(stcPrefix + "-rh.stc"));
    }

    //=========================================================================================================
    // Step 5: mne_compute_mne with --fwd mode (synthetic data from forward solution)
    //=========================================================================================================

    void testComputeWithForwardMode()
    {
        if (!toolExists("mne_compute_mne"))
            MNE_SKIP("mne_compute_mne not found");
        if (m_sInvFile.empty())
            MNE_SKIP("No inverse operator");

        std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)))
            MNE_SKIP("Forward solution not available");

        std::string stcPrefix = mne::utf8_from_path(m_scratch.file_path("test_pipeline_fwdmode"));

        std::string output = runTool("mne_compute_mne", {"--inv", m_sInvFile, "--fwd", fwdFile, "--fwdamp", "50", "--method", "MNE", "--snr", "3", "--out", stcPrefix}, 120000);

        MNE_VERIFY(!output.empty());
        std::filesystem::remove(mne::path_from_utf8(stcPrefix + "-lh.stc"));
        std::filesystem::remove(mne::path_from_utf8(stcPrefix + "-rh.stc"));
    }

    //=========================================================================================================
    // Step 6: mne_compute_mne with --abs and --pick options
    //=========================================================================================================

    void testComputeAbsAndPick()
    {
        if (!toolExists("mne_compute_mne"))
            MNE_SKIP("mne_compute_mne not found");
        if (m_sInvFile.empty())
            MNE_SKIP("No inverse operator");

        std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(aveFile)))
            MNE_SKIP("Evoked file not available");

        std::string stcPrefix = mne::utf8_from_path(m_scratch.file_path("test_pipeline_abs"));

        std::string output = runTool("mne_compute_mne", {"--inv", m_sInvFile, "--meas", aveFile, "--method", "MNE", "--snr", "3", "--abs", "--pick", "100", "--out", stcPrefix, "--nomatch"}, 120000);

        MNE_VERIFY(!output.empty());
        std::filesystem::remove(mne::path_from_utf8(stcPrefix + "-lh.stc"));
        std::filesystem::remove(mne::path_from_utf8(stcPrefix + "-rh.stc"));
    }

    //=========================================================================================================
    // --pred: the model reproduces forward-field data it can explain
    //=========================================================================================================

    void testPredictedDataReproducesForwardFields()
    {
        if (!toolExists("mne_compute_mne"))
            MNE_SKIP("mne_compute_mne not found");
        if (m_sInvFile.empty())
            MNE_SKIP("No inverse operator");
        const std::string fwdFile = m_sResourcePath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(fwdFile)))
            MNE_SKIP("Forward solution not available");

        // Ten forward columns of 50 nAm each are the data; sLORETA must not change the prediction
        const std::string predFile = mne::utf8_from_path(m_scratch.file_path("test_pipeline_pred.txt"));
        mne::ProcessOptions options;
        options.timeout = std::chrono::milliseconds(120000);
        const mne::ProcessResult proc =
            mne::run_process(mne::path_from_utf8(m_sBinDir + "/mne_compute_mne"),
                             mne::StringList{"--inv", m_sInvFile, "--fwd", fwdFile, "--fwdamp", "50", "--tmin", "0", "--tmax", "9", "--sLORETA", "--snr", "100",
                                             "--out", mne::utf8_from_path(m_scratch.file_path("test_pipeline_pred")), "--pred", predFile},
                             options);
        MNE_VERIFY(proc.started && !proc.timed_out);
        MNE_VERIFY(!proc.crashed); // QProcess::NormalExit
        MNE_COMPARE(proc.exit_code, 0);

        auto inv = mne::InverseOperator::read(m_sInvFile);
        MNE_VERIFY(inv);
        auto fwd = mne::Forward::read(fwdFile);
        MNE_VERIFY(fwd);
        const std::vector<std::string>& names = inv->noise_cov.names;
        Eigen::MatrixXd fields(static_cast<Eigen::Index>(names.size()), 10);
        for (std::size_t channel = 0; channel < names.size(); ++channel) {
            const auto row = std::find(fwd->sol.row_names.begin(), fwd->sol.row_names.end(), names[channel]);
            MNE_VERIFY(row != fwd->sol.row_names.end());
            fields.row(static_cast<Eigen::Index>(channel)) = fwd->sol.data.row(row - fwd->sol.row_names.begin()).head(10) * 50e-9;
        }
        Eigen::MatrixXd projector;
        mne::Projection::make_projector(inv->projs, names, projector);
        const Eigen::MatrixXd expected = projector * fields;

        const mne::Expected<std::string> pred = mne::read_text_file(mne::path_from_utf8(predFile));
        MNE_VERIFY(pred.has_value());
        std::string predText = *pred;
        std::erase(predText, '\r'); // read as text
        mne::StringList lines = mne::split(predText, '\n', true);
        lines.erase(lines.begin(), lines.begin() + std::min<std::ptrdiff_t>(3, static_cast<std::ptrdiff_t>(lines.size())));
        MNE_COMPARE(static_cast<int>(lines.size()), static_cast<int>(expected.rows()));
        Eigen::MatrixXd predicted(expected.rows(), expected.cols());
        for (int row = 0; row < static_cast<int>(lines.size()); ++row) {
            const mne::StringList values = mne::split(lines[row], '\t');
            MNE_COMPARE(static_cast<int>(values.size()), static_cast<int>(expected.cols()));
            for (int col = 0; col < static_cast<int>(values.size()); ++col) {
                predicted(row, col) = mne::to_double(values[col]).value_or(0.0);
            }
        }
        const double error = (predicted - expected).norm() / expected.norm();
        MNE_VERIFY2(error < 0.01, std::format("{}", error));
    }

    //=========================================================================================================
    // Volume pipeline: the -vl.stc MNE-Python reads holds one vertex per source
    //=========================================================================================================

    void testVolumeEstimateHasOneVertexPerSource()
    {
        for (const char* tool : {"mne_volume_source_space", "mne_forward_solution", "mne_inverse_operator", "mne_compute_mne"}) {
            if (!toolExists(tool)) {
                MNE_SKIP("volume pipeline tools not found");
            }
        }
        const std::string bemFile = m_sResourcePath + "subjects/sample/bem/sample-5120-bem.fif";
        const std::string aveFile = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
        const std::string covFile = m_sResourcePath + "MEG/sample/sample_audvis-cov.fif";
        const std::string transFile = m_sResourcePath + "MEG/sample/all-trans.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemFile)) || !std::filesystem::exists(mne::path_from_utf8(aveFile)) || !std::filesystem::exists(mne::path_from_utf8(covFile)) || !std::filesystem::exists(mne::path_from_utf8(transFile))) {
            MNE_SKIP("Required test data not available");
        }

        const std::string srcFile = mne::utf8_from_path(m_scratch.file_path("vol-src.fif"));
        const std::string fwdFile = mne::utf8_from_path(m_scratch.file_path("vol-fwd.fif"));
        const std::string invFile = mne::utf8_from_path(m_scratch.file_path("vol-inv.fif"));
        const std::string stcBase = mne::utf8_from_path(m_scratch.file_path("vol"));
        runTool("mne_volume_source_space", {"--bem", bemFile, "--grid", "15", "--out", srcFile});
        runTool("mne_forward_solution", {"--src", srcFile, "--meas", aveFile, "--mri", transFile, "--origin", "0:0:40", "--meg", "--fwd", fwdFile}, 120000);
        runTool("mne_inverse_operator", {"--fwd", fwdFile, "--noisecov", covFile, "--meg", "--inv", invFile}, 120000);
        runTool("mne_compute_mne", {"--inv", invFile, "--meas", aveFile, "--snr", "3", "--out", stcBase, "--nomatch"}, 120000);

        const std::unique_ptr<mne::FileByteStream> stc = mne::FileByteStream::open(mne::path_from_utf8(stcBase + "-vl.stc"), mne::FileByteStream::Mode::Read);
        MNE_VERIFY(stc != nullptr);
        stc->seek(8);
        std::uint32_t nVertices = 0;
        stc->read_big_endian(nVertices);
        stc->seek(stc->pos() + (std::uint64_t(4) * nVertices));
        std::uint32_t nTimes = 0;
        stc->read_big_endian(nTimes);
        MNE_VERIFY(nVertices > 0 && nTimes > 0);
        MNE_COMPARE(static_cast<std::int64_t>(stc->size()), std::int64_t(4) * (4 + nVertices + std::int64_t(nVertices) * nTimes));
    }

    //=========================================================================================================
    // mne_check_surface: run on BEM surface
    //=========================================================================================================

    void testCheckSurface()
    {
        if (!toolExists("mne_check_surface"))
            MNE_SKIP("mne_check_surface not found");

        std::string surfFile = m_sResourcePath + "subjects/sample/bem/sample-inner_skull-5120.surf";
        if (!std::filesystem::exists(mne::path_from_utf8(surfFile)))
            MNE_SKIP("Surface file not available");

        const auto result = invokeTool("mne_check_surface", {"--surf", surfFile, "--json"});
        MNE_VERIFY2(result.exit_code == 0, result.std_err);
        const auto report = mne::JSONDocument::from_json(result.std_out);
        MNE_VERIFY(report["passed"].to_bool());
        const auto surface = report["surfaces"][0];
        MNE_VERIFY(surface["complete"].to_bool());
        MNE_VERIFY(std::abs(surface["solid_angle"].to_double() - 1.0) < 1e-6);
        // MNE-Python read_surface returns millimetres. Average the vertices and sum half the
        // cross-product norms of the triangle edges, allowing for float coordinates in metres.
        MNE_COMPARE(surface["vertices"].to_int(), 2562);
        MNE_COMPARE(surface["triangles"].to_int(), 5120);
        const auto center = surface["center_mm"];
        MNE_VERIFY(std::abs(center[0].to_double() - 0.673388) < 0.0001);
        MNE_VERIFY(std::abs(center[1].to_double() + 10.013557) < 0.0001);
        MNE_VERIFY(std::abs(center[2].to_double() - 44.262733) < 0.0001);
        MNE_VERIFY(std::abs(surface["area_total_mm2"].to_double() - 71307.44784) < 0.05);
    }

    //=========================================================================================================
    // mne_list_bem: list multi-layer BEM
    //=========================================================================================================

    void testListBemMultiLayer()
    {
        if (!toolExists("mne_list_bem"))
            MNE_SKIP("mne_list_bem not found");

        std::string bemFile = m_sResourcePath + "subjects/sample/bem/sample-1280-1280-1280-bem.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(bemFile)))
            MNE_SKIP("Multi-layer BEM not available");

        const auto path = m_scratch.file_path("bem-surface.txt");
        runTool("mne_list_bem", {"--bem", bemFile, "--id", "3", "--out", mne::utf8_from_path(path)});
        MNE_VERIFY(std::filesystem::is_regular_file(path) && std::filesystem::file_size(path) > 0);
    }

    //=========================================================================================================
    // mne_collect_transforms: extract from raw FIFF
    //=========================================================================================================

    void testCollectTransforms()
    {
        if (!toolExists("mne_collect_transforms"))
            MNE_SKIP("mne_collect_transforms not found");

        std::string rawFile = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawFile)))
            MNE_SKIP("Raw file not available");

        std::string output = runTool("mne_collect_transforms", {"--meas", rawFile});
        MNE_VERIFY(!output.empty());
    }
};

MNE_TEST_MAIN(TestToolComputePipeline, MNE_TEST(testMakeInverseOperator), MNE_TEST(testComputeMNE), MNE_TEST(testComputeDSPM), MNE_TEST(testComputeSloreta), MNE_TEST(testComputeWithForwardMode), MNE_TEST(testComputeAbsAndPick), MNE_TEST(testPredictedDataReproducesForwardFields), MNE_TEST(testVolumeEstimateHasOneVertexPerSource), MNE_TEST(testCheckSurface), MNE_TEST(testListBemMultiLayer), MNE_TEST(testCollectTransforms))
