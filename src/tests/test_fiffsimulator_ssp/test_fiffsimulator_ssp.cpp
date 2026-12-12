//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *

 * @file     test_fiffsimulator_ssp.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 *
 * @brief    Smoke test for the FiffSimulator → WriteToFile replay path:
 *           verifies that SSP projectors and the bad-channel list survive a full
 *           in-memory FIFF round trip through FIFFStream::start_writing_raw +
 *           read_raw_fif (the exact APIs WriteToFile drives).
 *           QSKIPped when sample data is not available.
 */

#include "../common/mne_test.h"
#include <mne/core/info.h>
#include <mne/core/projection.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/named_matrix.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

#include <Eigen/Core>

#include <format>
#include <string>
#include <algorithm>
#include <filesystem>
#include <utility>
#include <cstdlib>

using namespace mne;

namespace
{

std::string locateSampleRaw()
{
    mne::StringList candidates;
    const char* env = std::getenv("MNE_SAMPLE_DATA_DIR");
    if (env != nullptr && *env != '\0') {
        candidates.push_back(std::string(env) + "/MEG/sample/sample_audvis_raw.fif");
        candidates.push_back(std::string(env) + "/MNE-sample-data/MEG/sample/sample_audvis_raw.fif");
    }
    candidates.push_back(mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif");

    for (const std::string& c : candidates) {
        if (std::filesystem::exists(mne::path_from_utf8(c))) {
            return c;
        }
    }
    return std::string();
}

} // namespace

class TestFiffSimulatorSsp
{
public:
    void sspAndBadsRoundTripThroughFiffWrite();
};

//=============================================================================================================

void TestFiffSimulatorSsp::sspAndBadsRoundTripThroughFiffWrite()
{
    const std::string src = locateSampleRaw();
    if (src.empty()) {
        MNE_SKIP("MNE-sample-data not found (set MNE_SAMPLE_DATA_DIR or place at ~/mne_data/MNE-sample-data)");
    }

    // ---------------------------------------------------------------------
    // 1. Read source raw + info, ensure it has SSP projectors and bad chans.
    // ---------------------------------------------------------------------
    auto srcRead = read_raw_fif(src);
    MNE_VERIFY2(srcRead.has_value(), srcRead ? "" : srcRead.error().what());
    Raw srcRaw = std::move(*srcRead);

    const Info srcInfo = srcRaw.info;
    MNE_VERIFY2(!srcInfo.projs.empty(),
                "Sample data has no SSP projectors; cannot exercise round-trip.");

    // Inject a couple of bad channels for the round-trip (sample data may have
    // an empty bads list) — pick the first two valid channel names.
    StringList expectedBads = srcInfo.bads;
    if (expectedBads.empty() && srcInfo.ch_names.size() >= 2) {
        expectedBads.push_back(srcInfo.ch_names.at(0));
        expectedBads.push_back(srcInfo.ch_names.at(1));
    }
    Info infoForWrite = srcInfo;
    infoForWrite.bads = expectedBads;

    // ---------------------------------------------------------------------
    // 2. Write a short segment via the same APIs used by WriteToFile.
    // ---------------------------------------------------------------------
    mne::TemporaryDirectory tmp;
    MNE_VERIFY(tmp.is_valid());
    const std::string outPath = mne::utf8_from_path(tmp.file_path("ssp_roundtrip_raw.fif"));

    Eigen::RowVectorXd cals;
    {
        auto pOut = FIFFStream::start_writing_raw(outPath, infoForWrite, cals);
        MNE_VERIFY2(pOut, "start_writing_raw returned null");

        const fiff_int_t firstSamp = srcRaw.first_samp;
        const fiff_int_t lastSamp = std::min<fiff_int_t>(
            srcRaw.last_samp, firstSamp + static_cast<fiff_int_t>(srcInfo.sfreq) - 1);

        Eigen::MatrixXd block;
        Eigen::MatrixXd times;
        MNE_VERIFY(srcRaw.read_raw_segment(block, times, firstSamp, lastSamp));
        MNE_VERIFY(pOut->write_raw_buffer(block, cals));
        pOut->finish_writing_raw();
    }
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(outPath)));

    // ---------------------------------------------------------------------
    // 3. Re-read output and compare projectors + bads byte-by-byte.
    // ---------------------------------------------------------------------
    const Raw outRaw = read_raw_fif(outPath).value();

    const Info& outInfo = outRaw.info;

    // (a) Bad-channel list — exact string equality, same order.
    MNE_COMPARE(outInfo.bads, expectedBads);

    // (b) Projector list — count, then per-projector kind/active/desc/matrix shape + data.
    MNE_COMPARE(outInfo.projs.size(), infoForWrite.projs.size());
    for (int i = 0; i < std::ssize(outInfo.projs); ++i) {
        const Projection& a = infoForWrite.projs.at(i);
        const Projection& b = outInfo.projs.at(i);
        MNE_COMPARE(b.kind, a.kind);
        MNE_COMPARE(b.active, a.active);
        MNE_COMPARE(b.desc, a.desc);
        MNE_VERIFY(!a.data.empty());
        MNE_VERIFY(!b.data.empty());
        MNE_COMPARE(b.data.nrow, a.data.nrow);
        MNE_COMPARE(b.data.ncol, a.data.ncol);
        MNE_COMPARE(b.data.col_names, a.data.col_names);
        MNE_COMPARE(b.data.row_names, a.data.row_names);
        // Byte-equivalent numeric coefficients (FIFF preserves float32 exactly).
        MNE_VERIFY2(b.data.data.isApprox(a.data.data, 0.0),
                    std::format("Projector {} ({}) coefficients differ", i, a.desc));
    }
}

MNE_TEST_MAIN(TestFiffSimulatorSsp, MNE_TEST(sspAndBadsRoundTripThroughFiffWrite))
