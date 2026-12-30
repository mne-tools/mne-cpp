// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

//=============================================================================================================
// test_fiff_io_evoked_info.cpp — Tests for FIFF I/O, evoked data sets, and Info operations
//
// Covers: FIFFFile (read/write/setup), EvokedSet (read/pick/compensate/grand average/
//         compute averages/artifact checks/baseline), Info (write/readMegEeg/make_compensator/
//         get_current_comp/pick_info), DigitizerData (construction/pick fiducials),
//         FIFFFileSharer (construction)
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/temporary_directory.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <memory>
#include <mne/base/string_utils.h>

#include <Eigen/Dense>

#include <mne/base/log.h>

#include <mne/io/io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/raw.h>
#include <mne/core/evoked.h>
#include <mne/core/average_description.h>
#include <mne/core/evoked_set.h>
#include <mne/math/math_global.h>
#include <mne/core/covariance.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_file.h>
#include <mne/core/digitizer_data.h>
#include <mne/io/fiff/fiff_file_sharer.h>
#include <mne/core/transform.h>
#include <mne/core/dig_point.h>
#include <mne/io/fiff/fiff_dig_io.h>
#include <mne/io/fiff/fiff_info_io.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

using namespace mne;
using namespace Eigen;

//=============================================================================================================

class TestFiffIoEvokedInfo
{
private:
    std::string m_sTestDataPath;

    std::string rawPath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
    }
    std::string avePath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis-ave.fif";
    }
    std::string covPath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis-cov.fif";
    }

public:
    void initTestCase();
    void cleanupTestCase();

    // ── FIFFFile ──
    void fiffIO_defaultConstruction();
    void fiffIO_readRawFile();
    void fiffIO_readAveFile();
    void fiffIO_writeRawRoundTrip();
    void fiffIO_setupRead();

    // ── EvokedSet ──
    void evokedSet_defaultConstruction();
    void evokedSet_readFromFile();
    void evokedSet_pickChannels();
    void evokedSet_clear();
    void evokedSet_copyConstruction();
    void evokedSet_saveAndReload();
    void evokedSet_subtractBaseline();
    void evokedSet_grandAverage();
    void evoked_combineMatchesMnePython();
    void evoked_cropMatchesMnePython();
    void evokedSet_checkArtifacts();

    // ── Info extended ──
    void fiffInfo_defaultConstruction();
    void fiffInfo_copyConstruction();
    void fiffInfo_clear();
    void fiffInfo_pickInfo();
    void fiffInfo_getCurrentComp();
    void fiffInfo_setCurrentComp();
    void fiffInfo_makeCompensator();
    void fiffInfo_writeToStream();
    void fiffInfo_readMegEegChannels();

    // ── DigitizerData ──
    void digitizerData_defaultConstruction();
    void digitizerData_copyConstruction();
    void digitizerData_assignment();
    void digitizerData_readFromFile();
    void digitizerData_pickCardinalFiducials();

    // ── FIFFFileSharer ──
    void fileSharer_withDirectory();
};

//=============================================================================================================

void TestFiffIoEvokedInfo::initTestCase()
{
    m_sTestDataPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(rawPath())),
                std::format("Test data not found: {}", rawPath()));
}

void TestFiffIoEvokedInfo::cleanupTestCase()
{
}

//=============================================================================================================
// FIFFFile tests
//=============================================================================================================

void TestFiffIoEvokedInfo::fiffIO_defaultConstruction()
{
    FIFFFile fio;
    MNE_VERIFY(fio.raw.empty());
    MNE_VERIFY(fio.evoked.empty());
}

void TestFiffIoEvokedInfo::fiffIO_readRawFile()
{
    FIFFFile fio(mne::path_from_utf8(rawPath()));
    MNE_COMPARE(fio.raw.size(), std::size_t(1));
    MNE_VERIFY(fio.raw.front()->info.nchan > 0);

    // The same file held in memory gives the same raw data
    const Expected<std::vector<std::byte>> contents = read_file_bytes(mne::path_from_utf8(rawPath()));
    MNE_VERIFY(contents.has_value());
    FIFFFile inMemory;
    MNE_VERIFY(inMemory.read(*contents));
    MNE_COMPARE(inMemory.raw.size(), std::size_t(1));
    MNE_COMPARE(inMemory.raw.front()->last_samp, fio.raw.front()->last_samp);
    MNE_VERIFY(!inMemory.read(std::vector<std::byte>(16)));
}

void TestFiffIoEvokedInfo::fiffIO_readAveFile()
{
    FIFFFile fio;
    MNE_VERIFY(fio.read(mne::path_from_utf8(avePath())));
    MNE_COMPARE(fio.evoked.size(), std::size_t(4));
    MNE_VERIFY(fio.raw.empty());

    // Evoked data sets are written to one file, all of them or the one asked for
    const mne::TemporaryDirectory tmpDir{"test_fiff_io_evoked_info"};
    MNE_VERIFY(tmpDir.is_valid());
    const std::string all = mne::utf8_from_path(tmpDir.file_path("all-ave.fif"));
    const std::string second = mne::utf8_from_path(tmpDir.file_path("second-ave.fif"));
    MNE_VERIFY(fio.write(all, FIFFB_EVOKED));
    MNE_VERIFY(fio.write(second, FIFFB_EVOKED, 1));
    MNE_VERIFY(!fio.write(second, FIFFB_EVOKED, 4));
    const FIFFFile back(all);
    MNE_COMPARE(back.evoked.size(), std::size_t(4));
    MNE_COMPARE(back.evoked[2]->comment, fio.evoked[2]->comment);
    MNE_VERIFY(back.evoked[2]->data.isApprox(fio.evoked[2]->data, 1e-6));
    const FIFFFile one(second);
    MNE_COMPARE(one.evoked.size(), std::size_t(1));
    MNE_COMPARE(one.evoked[0]->comment, fio.evoked[1]->comment);
}

void TestFiffIoEvokedInfo::fiffIO_writeRawRoundTrip()
{
    FIFFFile fioIn(mne::path_from_utf8(rawPath()));
    MNE_VERIFY(!fioIn.raw.empty());

    // Write to temporary file
    const mne::TemporaryDirectory tmpDir{"test_fiff_io_evoked_info"};
    MNE_VERIFY(tmpDir.is_valid());
    std::string outPath = mne::utf8_from_path(tmpDir.path()) + "/test_write_raw.fif";
    MNE_VERIFY(fioIn.write_raw(outPath, 0));
    const FIFFFile back(outPath);
    MNE_COMPARE(back.raw.size(), std::size_t(1));
    MNE_COMPARE(back.raw.front()->first_samp, fioIn.raw.front()->first_samp);
    MNE_COMPARE(back.raw.front()->last_samp, fioIn.raw.front()->last_samp);

    // All raw data sets at once go to one file each, named after the given one
    MNE_VERIFY(fioIn.write(outPath, FIFFB_RAW_DATA));
    MNE_VERIFY(std::filesystem::file_size(tmpDir.file_path("test_write_raw_raw-0.fif")) > 0);

    MNE_VERIFY(!fioIn.write_raw(tmpDir.file_path(std::string("no/such/dir/out.fif")), 0));
    MNE_VERIFY(!fioIn.write_raw(outPath, 1));
}

void TestFiffIoEvokedInfo::fiffIO_setupRead()
{
    Info info;
    std::shared_ptr<FIFFDirNode> dirTree;

    bool ok = FIFFFile::setup_read(mne::path_from_utf8(rawPath()), info, dirTree);
    MNE_VERIFY(ok);
    MNE_VERIFY(info.nchan > 0);
    MNE_VERIFY(dirTree != nullptr);
}

//=============================================================================================================
// EvokedSet tests
//=============================================================================================================

void TestFiffIoEvokedInfo::evokedSet_defaultConstruction()
{
    EvokedSet set;
    MNE_VERIFY(set.evoked.empty());
}

void TestFiffIoEvokedInfo::evokedSet_readFromFile()
{
    EvokedSet set = read_evokeds(mne::path_from_utf8(avePath())).value();
    MNE_VERIFY(!set.evoked.empty());
    MNE_VERIFY(set.info.nchan > 0);

    // Verify evoked data dimensions
    const Evoked& ev = set.evoked.front();
    MNE_VERIFY(ev.data.rows() > 0);
    MNE_VERIFY(ev.data.cols() > 0);
    MNE_COMPARE(ev.data.rows(), (Index)set.info.nchan);
}

void TestFiffIoEvokedInfo::evokedSet_pickChannels()
{
    EvokedSet set = read_evokeds(mne::path_from_utf8(avePath())).value();
    MNE_VERIFY2(!set.evoked.empty(), "No evoked data loaded");

    // Pick first 10 channels by name
    StringList include;
    for (int i = 0; i < std::min(10, set.info.nchan); i++) {
        include.push_back(set.info.chs[i].ch_name);
    }

    EvokedSet pickedSet = set.pick_channels(include);
    MNE_VERIFY(!pickedSet.evoked.empty());
    MNE_COMPARE(pickedSet.info.nchan, include.size());
}

void TestFiffIoEvokedInfo::evokedSet_clear()
{
    EvokedSet set;
    set.clear();
    MNE_VERIFY(set.evoked.empty());
}

void TestFiffIoEvokedInfo::evokedSet_copyConstruction()
{
    const EvokedSet set = read_evokeds(mne::path_from_utf8(avePath())).value();

    const EvokedSet copy(set); // NOLINT(performance-unnecessary-copy-initialization): the copy is under test
    MNE_COMPARE(copy.evoked.size(), set.evoked.size());
    MNE_COMPARE(copy.info.nchan, set.info.nchan);
}

void TestFiffIoEvokedInfo::evokedSet_saveAndReload()
{
    EvokedSet setOrig = read_evokeds(mne::path_from_utf8(avePath())).value();
    MNE_VERIFY2(!setOrig.evoked.empty(), "No evoked data loaded");

    // Save to temp file
    const mne::TemporaryDirectory tmpDir{"test_fiff_io_evoked_info"};
    MNE_VERIFY(tmpDir.is_valid());
    std::string outPath = mne::utf8_from_path(tmpDir.path()) + "/test_evoked.fif";
    MNE_VERIFY(write_evokeds(mne::path_from_utf8(outPath), setOrig));

    // Reload
    EvokedSet setReload = read_evokeds(mne::path_from_utf8(outPath)).value();
    MNE_COMPARE(setReload.evoked.size(), setOrig.evoked.size());
    MNE_COMPARE(setReload.info.nchan, setOrig.info.nchan);

    // Verify data matches (tolerance accounts for double→float→double roundtrip
    // plus SSP projector re-application during reload)
    for (int i = 0; i < std::ssize(setOrig.evoked); i++) {
        double norm = setOrig.evoked[i].data.norm();
        double diff = (setReload.evoked[i].data - setOrig.evoked[i].data).norm();
        double relDiff = (norm > 0) ? diff / norm : diff;
        MNE_VERIFY2(relDiff < 1e-3, std::format("Evoked {} rel diff = {}", i, relDiff));

        // Per channel, so stim channels (cal = 1) cannot mask MEG/EEG channels
        // whose calibration was applied twice.
        for (int c = 0; c < setOrig.info.nchan; ++c) {
            const double chNorm = setOrig.evoked[i].data.row(c).norm();
            if (chNorm == 0.0)
                continue;
            const double chDiff = (setReload.evoked[i].data.row(c) - setOrig.evoked[i].data.row(c)).norm();
            MNE_VERIFY2(chDiff < 1e-3 * chNorm,
                        std::format("Evoked {} channel {} rel diff = {}", i, setOrig.info.ch_names[c], chDiff / chNorm));
        }
    }
}

void TestFiffIoEvokedInfo::evokedSet_subtractBaseline()
{
    // Create synthetic epoch data
    int nChan = 5;
    int nSamp = 100;
    MatrixXd epoch = MatrixXd::Ones(nChan, nSamp) * 10.0;

    // Add some variation
    for (int c = 0; c < nChan; c++) {
        for (int s = 0; s < nSamp; s++) {
            epoch(c, s) += static_cast<double>(c) + static_cast<double>(s) * 0.01;
        }
    }

    // Subtract baseline from samples 0 to 20
    EvokedSet::subtractBaseline(epoch, 0, 20);

    // After baseline subtraction, the mean of columns 0..20 should be ~0
    for (int c = 0; c < nChan; c++) {
        double baselineMean = epoch.row(c).segment(0, 21).mean();
        MNE_VERIFY2(std::abs(baselineMean) < 1e-10,
                    std::format("Ch {} baseline mean = {}", c, baselineMean));
    }
}

void TestFiffIoEvokedInfo::evokedSet_grandAverage()
{
    // Reference values produced by mne.grand_average([e0, e1], interpolate_bads=False,
    // drop_bads=True) with MNE-Python 1.11, where e0/e1 are conditions 0 and 1 of
    // sample_audvis-ave.fif read with proj=False.
    EvokedSet set0;
    EvokedSet set1;
    set0.evoked.push_back(read_evoked(mne::path_from_utf8(avePath()), 0, {}, false).value());
    set1.evoked.push_back(read_evoked(mne::path_from_utf8(avePath()), 1, {}, false).value());
    set0.info = set0.evoked.front().info;
    set1.info = set1.evoked.front().info;

    const EvokedSet grandAvg = EvokedSet::computeGrandAverage({set0, set1});
    MNE_COMPARE(grandAvg.evoked.size(), 1);
    const Evoked& g = grandAvg.evoked.front();
    MNE_COMPARE(g.nave, 2);
    MNE_COMPARE(g.comment, std::string("Grand average (n = 2)"));
    MNE_COMPARE(g.info.nchan, 374);
    MNE_COMPARE(grandAvg.info.nchan, 374);
    MNE_VERIFY(g.info.bads.empty());
    MNE_VERIFY(!std::ranges::contains(g.info.ch_names, "MEG 2443"));
    MNE_VERIFY(std::abs(g.data(0, 100) / -9.523296577431598e-12 - 1.0) < 1e-6);
    MNE_VERIFY(std::abs(g.data.norm() / 11.161421411316139 - 1.0) < 1e-6);
}

void TestFiffIoEvokedInfo::evoked_combineMatchesMnePython()
{
    // Reference values produced by mne.combine_evoked([e0, e1], weights) with
    // MNE-Python 1.11, where e0/e1 are conditions 0 and 1 of sample_audvis-ave.fif
    // read with proj=False (nave 55 and 61, bads MEG 2443 and EEG 053 in both).
    const Evoked e0 = read_evoked(mne::path_from_utf8(avePath()), 0, {}, false).value();
    const Evoked e1 = read_evoked(mne::path_from_utf8(avePath()), 1, {}, false).value();
    MNE_COMPARE(e0.nave, 55);
    MNE_COMPARE(e1.nave, 61);

    struct Case
    {
        Evoked combined;
        int nave;
        std::string comment;
        double d0, d1, norm;
    };
    const std::vector<Case> cases = {
        {Evoked::combine({e0, e1}, Evoked::CombineWeights::Nave), 116,
         std::string("0.474 × Left Auditory + 0.526 × Right Auditory"),
         -9.4794355164812276e-12, -9.2243206818032336e-06, 11.208676396587776},
        {Evoked::combine({e0, e1}, Evoked::CombineWeights::Equal), 116,
         std::string("0.500 × Left Auditory + 0.500 × Right Auditory"),
         -9.523296577431598e-12, -9.3156511854427821e-06, 11.161421413674288},
        {Evoked::combine({e0, e1}, Vector2d(1.0, -1.0)), 29,
         std::string("Left Auditory - Right Auditory"),
         -1.6959610234143224e-12, -3.5314461407291546e-06, 20.796793758029278},
    };
    for (const Case& c : cases) {
        MNE_COMPARE(c.combined.nave, c.nave);
        MNE_COMPARE(c.combined.comment, c.comment);
        MNE_COMPARE(c.combined.info.bads.size(), 2);
        MNE_VERIFY(std::ranges::contains(c.combined.info.bads, "MEG 2443"));
        MNE_VERIFY(std::ranges::contains(c.combined.info.bads, "EEG 053"));
        MNE_VERIFY(std::abs(c.combined.data(0, 100) / c.d0 - 1.0) < 1e-6);
        MNE_VERIFY(std::abs(c.combined.data(315, 200) / c.d1 - 1.0) < 1e-6);
        MNE_VERIFY(std::abs(c.combined.data.norm() / c.norm - 1.0) < 1e-6);
    }

    // Mismatched weights are rejected.
    MNE_VERIFY(Evoked::combine({e0, e1}, VectorXd::Ones(3)).empty());
}

void TestFiffIoEvokedInfo::evoked_cropMatchesMnePython()
{
    // Reference: mne.Evoked.crop(tmin, tmax) with MNE-Python 1.11 on condition 0 of sample_audvis-ave.fif
    // (first -120, last 300, 421 samples at 600.615 Hz); each bound is rounded to its nearest sample.
    const Evoked e = read_evoked(mne::path_from_utf8(avePath()), 0, {}, false).value();
    struct Case
    {
        double tmin, tmax;
        int first, last;
    };
    for (const Case& c : {Case{0.05, 0.15, 30, 90}, Case{-0.1, 0.0, -60, 0}, Case{0.0501, 0.0502, 30, 30}, Case{0.4, 10.0, 240, 300}}) {
        const auto cropped = e.crop(c.tmin, c.tmax);
        MNE_VERIFY(cropped.has_value());
        MNE_COMPARE(cropped->first, c.first);
        MNE_COMPARE(cropped->last, c.last);
        MNE_COMPARE(cropped->times.size(), c.last - c.first + 1);
        MNE_COMPARE(cropped->data.cols(), c.last - c.first + 1);
        MNE_COMPARE(cropped->times[0], e.times[c.first - e.first]);
        MNE_COMPARE(cropped->data.col(0), e.data.col(c.first - e.first));
        MNE_COMPARE(cropped->data.rows(), e.data.rows());
    }
    MNE_COMPARE(e.crop(0.15, 0.05).error().code, mne::ErrorCode::InvalidArgument);
    MNE_COMPARE(e.crop(1.0, 2.0).error().code, mne::ErrorCode::InvalidArgument);
}

void TestFiffIoEvokedInfo::evokedSet_checkArtifacts()
{
    constexpr int nChan = 3;
    constexpr int nSamp = 5;
    double samples[nChan * nSamp]{};
    MatrixView<double> epoch(samples, nChan, nSamp);
    epoch[0, 0] = -1e-12;
    epoch[0, 1] = 1e-12;

    Info info;
    // Create minimal channel info
    for (int i = 0; i < nChan; i++) {
        ChannelInfo ch;
        ch.ch_name = std::format("MEG{:04}", i + 1);
        ch.kind = FIFFV_MEG_CH;
        ch.chpos.coil_type = FIFFV_COIL_VV_MAG_W;
        ch.unit = FIFF_UNIT_T;
        info.chs.push_back(ch);
        info.ch_names.push_back(ch.ch_name);
    }
    info.nchan = nChan;

    RejectionParams rej;
    rej.megGradReject = 4000e-13f;
    rej.megMagReject = 4e-12f;
    rej.eegReject = 150e-6f;

    std::string reason;
    MNE_VERIFY(EvokedSet::checkArtifacts(epoch, info, {}, rej, reason));

    // Neither extreme alone exceeds the limit, but the last channel spans 5000 fT.
    epoch[2, 1] = 2e-12;
    epoch[2, 4] = -3e-12;
    MNE_VERIFY(!EvokedSet::checkArtifacts(epoch, info, {}, rej, reason));
    MNE_COMPARE(reason, std::string("MEG0003 : 5000.0 fT > 4000.0 fT"));

    const MatrixView<const double> noSamples(samples, nChan, 0);
    MNE_VERIFY(!EvokedSet::checkArtifacts(noSamples, info, {}, rej, reason));
    MNE_COMPARE(reason, std::string("Epoch has no samples."));
    info.chs.pop_back();
    MNE_VERIFY(!EvokedSet::checkArtifacts(epoch, info, {}, rej, reason));
    MNE_COMPARE(reason, std::string("Epoch channel count does not match channel metadata."));
}

//=============================================================================================================
// Info extended tests
//=============================================================================================================

void TestFiffIoEvokedInfo::fiffInfo_defaultConstruction()
{
    Info info;
    MNE_COMPARE(info.nchan, -1);
    MNE_COMPARE(info.sfreq, -1.0f);
    MNE_VERIFY(info.chs.empty());
}

void TestFiffIoEvokedInfo::fiffInfo_copyConstruction()
{
    Raw raw = read_raw_fif(rawPath()).value();
    Info copy(raw.info);

    MNE_COMPARE(copy.nchan, raw.info.nchan);
    MNE_VERIFY(std::abs(copy.sfreq - raw.info.sfreq) < 0.01);
    MNE_COMPARE(copy.chs.size(), raw.info.chs.size());
}

void TestFiffIoEvokedInfo::fiffInfo_clear()
{
    Raw raw = read_raw_fif(rawPath()).value();
    Info info = raw.info;
    MNE_VERIFY(info.nchan > 0);

    info.clear();
    MNE_COMPARE(info.nchan, -1);
    MNE_VERIFY(info.chs.empty());
}

void TestFiffIoEvokedInfo::fiffInfo_pickInfo()
{
    Raw raw = read_raw_fif(rawPath()).value();

    // Pick first 10 channels
    RowVectorXi sel(10);
    for (int i = 0; i < 10; i++)
        sel(i) = i;

    Info picked = raw.info.pick_info(sel);
    MNE_COMPARE(picked.nchan, 10);
    MNE_COMPARE(picked.chs.size(), 10);
    MNE_COMPARE(picked.ch_names.size(), 10);
}

void TestFiffIoEvokedInfo::fiffInfo_getCurrentComp()
{
    Raw raw = read_raw_fif(rawPath()).value();

    std::int32_t comp = raw.info.get_current_comp();
    MNE_VERIFY(comp >= 0); // Neuromag data: grade 0
}

void TestFiffIoEvokedInfo::fiffInfo_setCurrentComp()
{
    Raw raw = read_raw_fif(rawPath()).value();
    Info info = raw.info;

    info.set_current_comp(0);
    MNE_COMPARE(info.get_current_comp(), (std::int32_t)0);
}

void TestFiffIoEvokedInfo::fiffInfo_makeCompensator()
{
    Raw raw = read_raw_fif(rawPath()).value();

    Compensation comp;
    bool ok = raw.info.make_compensator(0, 0, comp);
    // from==to returns false (identity, no transformation needed)
    MNE_VERIFY(!ok);
    // The data should be identity matrix
    MNE_VERIFY(comp.data.data.rows() == raw.info.nchan);
    MNE_VERIFY(comp.data.data.cols() == raw.info.nchan);
}

void TestFiffIoEvokedInfo::fiffInfo_writeToStream()
{
    Raw raw = read_raw_fif(rawPath()).value();

    const mne::TemporaryDirectory tmpDir{"test_fiff_io_evoked_info"};
    MNE_VERIFY(tmpDir.is_valid());
    std::string outPath = mne::utf8_from_path(tmpDir.path()) + "/info_test.fif";
    const std::filesystem::path outFile = mne::path_from_utf8(outPath);
    MNE_VERIFY(std::ofstream(outFile).is_open());

    auto pStream = FIFFStream::start_file(mne::path_from_utf8(outPath));
    pStream->start_block(FIFFB_MEAS);
    write_meas_info(*pStream, raw.info);
    pStream->end_block(FIFFB_MEAS);
    pStream->end_file();

    MNE_VERIFY(std::filesystem::file_size(outFile) > 0);
}

void TestFiffIoEvokedInfo::fiffInfo_readMegEegChannels()
{
    std::vector<ChannelInfo> chsp;
    int nmeg = 0, neeg = 0;

    bool ok = read_meg_eeg_channels(rawPath(), true, true, {},
                                    chsp, nmeg, neeg);
    MNE_VERIFY(ok);
    MNE_VERIFY(nmeg > 0); // Should find MEG channels
    MNE_VERIFY(std::ssize(chsp) == nmeg + neeg);
}

//=============================================================================================================
// DigitizerData tests
//=============================================================================================================

void TestFiffIoEvokedInfo::digitizerData_defaultConstruction()
{
    DigitizerData dd;
    MNE_VERIFY(dd.points.empty());
    MNE_COMPARE(dd.coord_frame, FIFFV_COORD_UNKNOWN);
    MNE_VERIFY(!dd.dist_valid);
}

void TestFiffIoEvokedInfo::digitizerData_copyConstruction()
{
    DigitizerData orig;
    orig.points.push_back(DigPoint());
    orig.coord_frame = FIFFV_COORD_HEAD;
    orig.head_mri_t = mne::Transform(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, Matrix4f::Identity());

    DigitizerData copy(orig);
    MNE_COMPARE(copy.points.size(), std::size_t{1});
    MNE_VERIFY(copy.head_mri_t.has_value());
    MNE_COMPARE(copy.coord_frame, (int)FIFFV_COORD_HEAD);
}

void TestFiffIoEvokedInfo::digitizerData_assignment()
{
    DigitizerData orig;
    orig.filename = "dig.fif";
    orig.coord_frame = FIFFV_COORD_MRI;

    DigitizerData assigned;
    assigned = orig;
    MNE_COMPARE(assigned.filename, std::filesystem::path("dig.fif"));
    MNE_COMPARE(assigned.coord_frame, (int)FIFFV_COORD_MRI);
}

void TestFiffIoEvokedInfo::digitizerData_readFromFile()
{
    const DigitizerData dd = read_digitizer_data(rawPath()).value();
    MNE_COMPARE(dd.points.size(), std::size_t{146});
    MNE_COMPARE(dd.coord_frame, FIFFV_COORD_HEAD);
}

void TestFiffIoEvokedInfo::digitizerData_pickCardinalFiducials()
{
    DigitizerData dd;

    // Add cardinal fiducial points
    DigPoint dp1;
    dp1.kind = FIFFV_POINT_CARDINAL;
    dp1.ident = FIFFV_POINT_LPA;
    dp1.r[0] = -0.07f;
    dp1.r[1] = 0.0f;
    dp1.r[2] = 0.0f;
    dp1.coord_frame = FIFFV_COORD_HEAD;
    dd.points.push_back(dp1);

    DigPoint dp2;
    dp2.kind = FIFFV_POINT_CARDINAL;
    dp2.ident = FIFFV_POINT_RPA;
    dp2.r[0] = 0.07f;
    dp2.r[1] = 0.0f;
    dp2.r[2] = 0.0f;
    dp2.coord_frame = FIFFV_COORD_HEAD;
    dd.points.push_back(dp2);

    DigPoint dp3;
    dp3.kind = FIFFV_POINT_CARDINAL;
    dp3.ident = FIFFV_POINT_NASION;
    dp3.r[0] = 0.0f;
    dp3.r[1] = 0.1f;
    dp3.r[2] = 0.0f;
    dp3.coord_frame = FIFFV_COORD_HEAD;
    dd.points.push_back(dp3);

    dd.coord_frame = FIFFV_COORD_HEAD;

    // Without the adjusted transform there are no MRI fiducials
    dd.pick_cardinal_fiducials();
    MNE_COMPARE(dd.nfids(), 0);

    Matrix4f shift = Matrix4f::Identity();
    shift(2, 3) = 0.01f;
    dd.head_mri_t_adj = mne::Transform(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, shift);
    dd.pick_cardinal_fiducials();
    MNE_COMPARE(dd.nfids(), 3);
    MNE_COMPARE(dd.mri_fids[2].ident, FIFFV_POINT_NASION);
    MNE_COMPARE(dd.mri_fids[2].r[2], 0.01f);
}

//=============================================================================================================
// FIFFFileSharer tests
//=============================================================================================================

void TestFiffIoEvokedInfo::fileSharer_withDirectory()
{
    // A producer copies two recordings into the shared directory; the consumer gets both, in order, each
    // complete (it reads back with all samples), and nothing twice.
    const mne::TemporaryDirectory tmpDir{"test_fiff_io_evoked_info"};
    MNE_VERIFY(tmpDir.is_valid());
    const std::filesystem::path shared = tmpDir.path() / "shared";
    FIFFFileSharer consumer(shared);
    MNE_VERIFY(consumer.clear());
    MNE_COMPARE(consumer.directory(), shared);
    FIFFFileSharer producer(shared);
    MNE_VERIFY(producer.copy_realtime_file(mne::path_from_utf8(rawPath())));
    const auto second = producer.copy_realtime_file(mne::path_from_utf8(rawPath()));
    MNE_VERIFY(second);
    MNE_COMPARE(second->filename().string(), std::string("realtime_file1_raw.fif"));

    const std::vector<std::filesystem::path> arrived = consumer.new_files();
    MNE_COMPARE(arrived.size(), std::size_t(2));
    MNE_COMPARE(arrived[0].filename().string(), std::string("realtime_file0_raw.fif"));
    MNE_COMPARE(arrived[1], *second);
    for (const std::filesystem::path& path : arrived) {
        const Raw raw = read_raw_fif(path).value();
        MNE_COMPARE(raw.last_samp - raw.first_samp + 1, 6007);
    }
    MNE_VERIFY(consumer.new_files().empty());

    // A source that is missing leaves nothing behind; clear() empties the directory and starts over
    MNE_COMPARE(producer.copy_realtime_file(shared / "missing.fif").error().code, mne::ErrorCode::Io);
    MNE_VERIFY(consumer.new_files().empty());
    MNE_VERIFY(consumer.clear());
    MNE_VERIFY(std::filesystem::is_empty(shared));
}

//=============================================================================================================

MNE_TEST_MAIN(TestFiffIoEvokedInfo, MNE_TEST(fiffIO_defaultConstruction), MNE_TEST(fiffIO_readRawFile), MNE_TEST(fiffIO_readAveFile), MNE_TEST(fiffIO_writeRawRoundTrip), MNE_TEST(fiffIO_setupRead), MNE_TEST(evokedSet_defaultConstruction), MNE_TEST(evokedSet_readFromFile), MNE_TEST(evokedSet_pickChannels), MNE_TEST(evokedSet_clear), MNE_TEST(evokedSet_copyConstruction), MNE_TEST(evokedSet_saveAndReload), MNE_TEST(evokedSet_subtractBaseline), MNE_TEST(evokedSet_grandAverage), MNE_TEST(evoked_combineMatchesMnePython), MNE_TEST(evoked_cropMatchesMnePython), MNE_TEST(evokedSet_checkArtifacts), MNE_TEST(fiffInfo_defaultConstruction), MNE_TEST(fiffInfo_copyConstruction), MNE_TEST(fiffInfo_clear), MNE_TEST(fiffInfo_pickInfo), MNE_TEST(fiffInfo_getCurrentComp), MNE_TEST(fiffInfo_setCurrentComp), MNE_TEST(fiffInfo_makeCompensator), MNE_TEST(fiffInfo_writeToStream), MNE_TEST(fiffInfo_readMegEegChannels), MNE_TEST(digitizerData_defaultConstruction), MNE_TEST(digitizerData_copyConstruction), MNE_TEST(digitizerData_assignment), MNE_TEST(digitizerData_readFromFile), MNE_TEST(digitizerData_pickCardinalFiducials), MNE_TEST(fileSharer_withDirectory))


#include <vector>
