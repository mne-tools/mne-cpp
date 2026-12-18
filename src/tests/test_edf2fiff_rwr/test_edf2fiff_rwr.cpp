//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2019-2026 MNE-CPP Authors
 *
 * @file     test_edf2fiff_rwr.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Simon Heinke <simon.heinke@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>
 * @date     August, 2019
 * @brief    Runs mne_edf2fiff and compares the FIFF it writes with mne.io.read_raw_edf and mne::EDFReader.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/process.h>
#include "../common/test_files.h"
#include <mne/io/edf/edf_reader.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/raw.h>
#include <mne/base/log.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <string>
#include <cmath>
#include <filesystem>
#include <cstdlib>
#include <chrono>
#include <iostream>
#include <system_error>
#include <string_view>
#include <array>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * @brief Converts test_reduced.edf with mne_edf2fiff and checks the FIFF against MNE-Python and EDFReader.
 */
class TestEDF2FIFFRWR
{
public:
    void initTestCase();
    void convertMatchesPython();
    void refusesBadInput();

private:
    int run(const mne::StringList& arguments);

    std::string m_sTool;
    std::string m_sEdf;
    mne::TemporaryDirectory m_tempDir;
};

//=============================================================================================================

void TestEDF2FIFFRWR::initTestCase()
{
    const std::string appDir = mne::utf8_from_path(mne::executable_dir());
    m_sEdf = appDir + "/../resources/data/mne-cpp-test-data/EEG/test_reduced.edf";
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(m_sEdf)));
    MNE_VERIFY(m_tempDir.is_valid());
#ifdef _WIN32
    const std::string exe = std::string("mne_edf2fiff.exe");
#else
    const std::string exe = std::string("mne_edf2fiff");
#endif
    for (const std::string& dir : {appDir, appDir + "/../bin", appDir + "/../apps"}) {
        const std::filesystem::path candidate = mne::path_from_utf8(dir + "/" + exe);
        std::error_code error;
        if (std::filesystem::is_regular_file(candidate, error)) {
            m_sTool = mne::utf8_from_path(std::filesystem::canonical(candidate, error));
            break;
        }
    }
    MNE_VERIFY2(!m_sTool.empty(), "mne_edf2fiff executable not found");
}

//=============================================================================================================

int TestEDF2FIFFRWR::run(const mne::StringList& arguments)
{
    mne::ProcessOptions options;
#ifdef _WIN32
    // The Windows loader needs the mne-cpp DLL directory on PATH
    const char* path = std::getenv("PATH");
    options.environment = {{"PATH", mne::utf8_from_path(mne::path_from_utf8(m_sTool).parent_path()) + ";" + (path != nullptr ? path : "")}};
#endif
    // The tool's output goes to the test's (QProcess::ForwardedChannels)
    options.on_output = [](mne::ProcessChannel channel, std::string_view data) {
        (channel == mne::ProcessChannel::StdOut ? std::cout : std::cerr) << data;
    };
    options.timeout = std::chrono::milliseconds(60000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sTool), arguments, options);
    if (!proc.started || proc.timed_out || proc.crashed) {
        return -1;
    }
    return proc.exit_code;
}

//=============================================================================================================

void TestEDF2FIFFRWR::convertMatchesPython()
{
    const std::string fif = mne::utf8_from_path(m_tempDir.file_path("test_reduced_raw.fif"));
    MNE_COMPARE(run({"--fileIn", m_sEdf, "--fileOut", fif}), 0);

    Raw raw = read_raw_fif(fif).value();
    MNE_COMPARE(raw.info.sfreq, 512.0f);
    MNE_COMPARE(raw.first_samp, 0);
    MNE_COMPARE(raw.last_samp, 3071);
    MNE_COMPARE(raw.info.nchan, 139);                    // as mne.io.read_raw_edf: the 13 channels sampled lower upsampled to 512 Hz
    MNE_COMPARE(raw.annotations.size(), std::size_t{5}); // the EDF+ annotations: start, type A (3), type B
    MatrixXd data, times;
    MNE_VERIFY(raw.read_raw_segment(data, times, raw.first_samp, raw.last_samp));

    // mne.io.read_raw_edf(test_reduced.edf).get_data(): samples 0, 1000, 3071 and sum |x|
    const std::vector<std::tuple<std::string, int, std::array<double, 4>>> expected{
        {std::string("A10"), FIFFV_EEG_CH, {-1.2e-05, 2.6e-05, -3.6e-05, 0.047375}},
        {std::string("H16"), FIFFV_EEG_CH, {-5e-06, 2.2e-05, -2.3e-05, 0.039064}},
        {std::string("Ergo-Left"), FIFFV_EEG_CH, {1.6e-05, 1.7e-05, 1.7e-05, 0.052226}},
        {std::string("Status"), FIFFV_STIM_CH, {4352.0, 0.0, 0.0, 57624.0}},
    };
    for (const auto& [name, kind, values] : expected) {
        const int k = mne::index_of(raw.info.ch_names, name);
        MNE_VERIFY2(k >= 0, name);
        MNE_COMPARE(raw.info.chs[k].kind, kind);
        const double tol = 1e-6 * std::abs(values[3]);
        MNE_VERIFY2(std::abs(data(k, 0) - values[0]) < tol, name);
        MNE_VERIFY2(std::abs(data(k, 1000) - values[1]) < tol, name);
        MNE_VERIFY2(std::abs(data(k, 3071) - values[2]) < tol, name);
        MNE_VERIFY2(std::abs(data.row(k).cwiseAbs().sum() - values[3]) < 1e-5 * values[3], name);
    }

    // Every channel equals what EDFReader reads (float samples, float FIFF buffers)
    EDFReader reader;
    MNE_VERIFY(reader.open(mne::path_from_utf8(m_sEdf)));
    MNE_VERIFY(data.isApprox(reader.read_raw_segment(0, 3072).cast<double>()));

    // Without --fileOut the output goes next to the input
    const std::string copy = mne::utf8_from_path(m_tempDir.file_path("copy.EDF"));
    MNE_VERIFY(mne::test::copy_file(m_sEdf, copy));
    MNE_COMPARE(run({"--fileIn", copy}), 0);
    MNE_VERIFY(std::filesystem::exists(m_tempDir.file_path("copy.fif")));
}

//=============================================================================================================

void TestEDF2FIFFRWR::refusesBadInput()
{
    MNE_COMPARE(run({}), 1);
    MNE_COMPARE(run({"--fileIn", mne::utf8_from_path(m_tempDir.file_path("missing.edf"))}), 1);
    const std::string text = mne::utf8_from_path(m_tempDir.file_path("notes.txt"));
    MNE_VERIFY(mne::test::write_file(text, ""));
    MNE_COMPARE(run({"--fileIn", text}), 1);
    MNE_COMPARE(run({"--fileIn", m_sEdf, "--fileOut", mne::utf8_from_path(m_tempDir.file_path("no/such/dir/out.fif"))}), 1);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestEDF2FIFFRWR, MNE_TEST(convertMatchesPython), MNE_TEST(refusesBadInput))
