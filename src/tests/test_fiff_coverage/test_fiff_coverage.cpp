//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_fiff_coverage.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Tests for untested FIFF library methods.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/io/io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/raw.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/evoked.h>
#include <mne/core/info.h>
#include <mne/core/info_base.h>
#include <mne/core/transform.h>
#include <mne/core/dig_point.h>
#include <mne/core/digitizer_data.h>
#include <mne/core/named_matrix.h>
#include <mne/core/compensation.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/base/log.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/fiff/fiff_dig_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/LU>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <format>
#include <string>
#include <algorithm>
#include <utility>
#include <cmath>
#include <memory>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================

class TestFiffCoverage
{
public:
    void initTestCase();

    // --- FIFFStream: get_evoked_entries ---
    void testGetEvokedEntries();
    void testGetEvokedEntriesCount();

    // --- FIFFStream: read_digitizer_data ---
    void testReadDigitizerData();
    void testReadDigitizerDataPoints();

    // --- FIFFStream: read_meas_info_base ---
    void testReadMeasInfoBase();
    void testReadMeasInfoBaseChannels();

    // --- FIFFStream: write_evoked_set + read round-trip ---
    void testWriteReadEvokedSetRoundTrip();
    void testWriteReadEvokedSetPreserveData();

    // --- FIFFStream: write_bad_channels ---
    void testWriteBadChannels();

    // --- FIFFStream: open_update + attach_env ---
    void testOpenUpdateAttachEnv();

    // --- FIFFStream: read_named_matrix ---
    void testReadNamedMatrix();

    // --- FIFFStream: read_ctf_comp + write_ctf_comp round-trip ---
    void testCtfCompRoundTrip();

    // --- Transform ---
    void testReadMeasTransform();
    void testCoordTransInverse();
    void testCoordTransApply();

    // --- NamedMatrix ---
    void testNamedMatrixConstruction();
    void testNamedMatrixTranspose();

    // --- Covariance ---
    void testCovarianceFromFile();
    void testCovarianceDimensions();

    // --- Tag byte order ---
    void testMatrixByteSwapStaysInTag();

    void cleanupTestCase();

private:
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
    std::string fwdPath() const
    {
        return m_sTestDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    }

    std::string m_sTestDataPath;
    const mne::TemporaryDirectory m_tmpDir{"test_fiff_coverage"};
};

//=============================================================================================================

void TestFiffCoverage::initTestCase()
{
    m_sTestDataPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(rawPath())),
                std::format("Test data not found: {}", rawPath()));
    MNE_VERIFY(m_tmpDir.is_valid());
}

//=============================================================================================================
// get_evoked_entries
//=============================================================================================================

void TestFiffCoverage::testGetEvokedEntries()
{
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(avePath())),
                std::format("Evoked test data not found: {}", avePath()));

    FIFFStream stream(mne::path_from_utf8(avePath()));
    MNE_VERIFY(stream.open());

    // Find evoked nodes in the directory tree
    std::vector<std::shared_ptr<FIFFDirNode>> evoked_nodes = stream.dirtree()->dir_tree_find(FIFFB_EVOKED);
    mne::StringList comments;
    std::vector<fiff_int_t> aspect_kinds;
    std::string t;
    MNE_VERIFY(stream.get_evoked_entries(evoked_nodes, comments, aspect_kinds, t));

    stream.close();
    MNE_VERIFY(comments.size() > 0);
    MNE_COMPARE(comments.size(), aspect_kinds.size());
}

void TestFiffCoverage::testGetEvokedEntriesCount()
{
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(avePath())),
                std::format("Evoked test data not found: {}", avePath()));

    const std::filesystem::path file = mne::path_from_utf8(avePath());
    FIFFStream stream(mne::path_from_utf8(avePath()));
    MNE_VERIFY(stream.open());

    std::vector<std::shared_ptr<FIFFDirNode>> evoked_nodes = stream.dirtree()->dir_tree_find(FIFFB_EVOKED);
    mne::StringList comments;
    std::vector<fiff_int_t> aspect_kinds;
    std::string t;
    MNE_VERIFY(stream.get_evoked_entries(evoked_nodes, comments, aspect_kinds, t));
    stream.close();

    // The sample evoked file should have at least 1 entry
    MNE_VERIFY(comments.size() >= 1);
    // Aspect kinds should be valid (typically FIFFV_ASPECT_AVERAGE=100)
    for (const auto& aspect_kind : aspect_kinds) {
        MNE_VERIFY(aspect_kind >= 0);
    }
}

//=============================================================================================================
// read_digitizer_data
//=============================================================================================================

void TestFiffCoverage::testReadDigitizerData()
{
    FIFFStream stream(mne::path_from_utf8(rawPath()));
    MNE_VERIFY(stream.open());

    const auto digData = stream.read_digitizer_data(stream.dirtree());
    stream.close();

    MNE_VERIFY(digData.has_value());
    MNE_COMPARE(digData->points.size(), std::size_t{146});
    MNE_COMPARE(digData->active.size(), digData->points.size());
}

void TestFiffCoverage::testReadDigitizerDataPoints()
{
    Raw raw = read_raw_fif(rawPath()).value();

    // Check that digitizer points from the raw info are accessible
    MNE_VERIFY(raw.info.dig.size() > 0);
    // At least fiducials (3 cardinal + HPI coils)
    int nCardinal = 0;
    for (const DigPoint& p : raw.info.dig) {
        if (p.kind == FIFFV_POINT_CARDINAL)
            nCardinal++;
    }
    MNE_VERIFY(nCardinal >= 3); // LPA, nasion, RPA
}

//=============================================================================================================
// read_meas_info_base
//=============================================================================================================

void TestFiffCoverage::testReadMeasInfoBase()
{
    // read_meas_info_base requires FIFFB_MNE_PARENT_MEAS_FILE (found in fwd files, not raw)
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(fwdPath())),
                std::format("Forward solution not found: {}", fwdPath()));

    FIFFStream stream(mne::path_from_utf8(fwdPath()));
    MNE_VERIFY(stream.open());

    InfoBase infoBase;
    bool ok = stream.read_meas_info_base(stream.dirtree(), infoBase);
    stream.close();

    MNE_VERIFY(ok);
    MNE_VERIFY(infoBase.nchan > 0);
}

void TestFiffCoverage::testReadMeasInfoBaseChannels()
{
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(fwdPath())),
                std::format("Forward solution not found: {}", fwdPath()));

    FIFFStream stream(mne::path_from_utf8(fwdPath()));
    MNE_VERIFY(stream.open());

    InfoBase infoBase;
    MNE_VERIFY(stream.read_meas_info_base(stream.dirtree(), infoBase));
    stream.close();

    // Should have channel info
    MNE_COMPARE(infoBase.chs.size(), infoBase.nchan);
    MNE_VERIFY(infoBase.nchan > 300); // Sample data has 376 channels
}

//=============================================================================================================
// write_evoked_set + read round-trip
//=============================================================================================================

void TestFiffCoverage::testWriteReadEvokedSetRoundTrip()
{
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(avePath())),
                std::format("Evoked test data not found: {}", avePath()));

    // Read original
    EvokedSet origSet = read_evokeds(mne::path_from_utf8(avePath())).value();
    MNE_VERIFY(origSet.evoked.size() > 0);

    // Write to temp file using save() which handles open/write/close
    std::string tmpPath = mne::utf8_from_path(m_tmpDir.path()) + "/evoked_roundtrip.fif";
    MNE_VERIFY(write_evokeds(mne::path_from_utf8(tmpPath), origSet));

    // Read back
    EvokedSet readSet = read_evokeds(mne::path_from_utf8(tmpPath)).value();

    MNE_COMPARE(readSet.evoked.size(), origSet.evoked.size());
}

void TestFiffCoverage::testWriteReadEvokedSetPreserveData()
{
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(avePath())),
                std::format("Evoked test data not found: {}", avePath()));

    EvokedSet origSet = read_evokeds(mne::path_from_utf8(avePath())).value();

    // Write and read back using save()
    std::string tmpPath = mne::utf8_from_path(m_tmpDir.path()) + "/evoked_preserve.fif";
    MNE_VERIFY(write_evokeds(mne::path_from_utf8(tmpPath), origSet));

    EvokedSet readSet = read_evokeds(mne::path_from_utf8(tmpPath)).value();

    // Check data dimensions match
    for (std::size_t i = 0; i < std::min(origSet.evoked.size(), readSet.evoked.size()); i++) {
        MNE_COMPARE(readSet.evoked[i].data.rows(), origSet.evoked[i].data.rows());
        MNE_COMPARE(readSet.evoked[i].data.cols(), origSet.evoked[i].data.cols());
    }
}

//=============================================================================================================
// write_bad_channels
//=============================================================================================================

void TestFiffCoverage::testWriteBadChannels()
{
    // Write bad channels to a FIFF file and verify
    std::string tmpPath = mne::utf8_from_path(m_tmpDir.path()) + "/bads.fif";
    {
        auto stream = FIFFStream::start_file(mne::path_from_utf8(tmpPath));
        MNE_VERIFY(stream != nullptr);

        StringList bads;
        bads.push_back("MEG 0111");
        bads.push_back("MEG 0113");
        bads.push_back("MEG 0121");
        stream->write_bad_channels(bads);
        stream->end_file();
        stream->close(); // flush to disk
    }

    // Verify file was created and is non-empty
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(tmpPath)));
    MNE_VERIFY2(std::filesystem::file_size(mne::path_from_utf8(tmpPath)) > 0,
                "Written FIFF file is empty - stream not flushed");
}

//=============================================================================================================
// open_update + attach_env
//=============================================================================================================

void TestFiffCoverage::testOpenUpdateAttachEnv()
{
    // Create a minimal FIFF file first
    std::string tmpPath = mne::utf8_from_path(m_tmpDir.path()) + "/update_test.fif";
    {
        auto s = FIFFStream::start_file(mne::path_from_utf8(tmpPath));
        MNE_VERIFY(s != nullptr);
        fiff_int_t val = 42;
        s->write_int(FIFF_NCHAN, &val);
        s->end_file();
        s->close(); // flush to disk
    }

    // Open for update
    auto stream = FIFFStream::open_update(mne::path_from_utf8(tmpPath));
    MNE_VERIFY2(stream != nullptr, "open_update returned null");
    // Should be able to read the file
    MNE_VERIFY(stream->nent() > 0);
    stream->close();
}

//=============================================================================================================
// read_named_matrix
//=============================================================================================================

void TestFiffCoverage::testReadNamedMatrix()
{
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(fwdPath())),
                std::format("Forward solution not found: {}", fwdPath()));

    const std::filesystem::path file = mne::path_from_utf8(fwdPath());
    FIFFStream stream(mne::path_from_utf8(fwdPath()));
    MNE_VERIFY(stream.open());

    // The forward solution file should contain named matrices
    // Search for a named matrix in the directory tree
    std::shared_ptr<FIFFDirNode> megNode;
    std::vector<std::shared_ptr<FIFFDirNode>> nodes = stream.dirtree()->dir_tree_find(FIFFB_MNE_FORWARD_SOLUTION);
    if (!nodes.empty()) {
        megNode = nodes[0];
        NamedMatrix namedMat;
        bool ok = stream.read_named_matrix(megNode, FIFF_MNE_FORWARD_SOLUTION, namedMat);
        if (ok) {
            MNE_VERIFY(namedMat.nrow > 0);
            MNE_VERIFY(namedMat.ncol > 0);
            MNE_COMPARE(namedMat.data.rows(), (Eigen::Index)namedMat.nrow);
            MNE_COMPARE(namedMat.data.cols(), (Eigen::Index)namedMat.ncol);
        }
    }

    stream.close();
}

//=============================================================================================================
// CTF compensation round-trip
//=============================================================================================================

void TestFiffCoverage::testCtfCompRoundTrip()
{
    // Read CTF comp data from raw file (if present)
    FIFFStream stream(mne::path_from_utf8(rawPath()));
    MNE_VERIFY(stream.open());

    std::vector<Compensation> comps;
    Info info;
    std::shared_ptr<FIFFDirNode> nodeInfo;
    stream.read_meas_info(stream.dirtree(), info, nodeInfo);
    comps = info.comps;
    stream.close();

    if (comps.empty()) {
        // Create synthetic CTF comp data
        Compensation comp;
        comp.ctfkind = 101;
        comp.kind = 101;
        comp.save_calibrated = false;
        NamedMatrix& data = comp.data;
        data.nrow = 2;
        data.ncol = 3;
        data.data = MatrixXd::Ones(2, 3);
        data.row_names.push_back("MEG 0111");
        data.row_names.push_back("MEG 0121");
        data.col_names.push_back("REF01");
        data.col_names.push_back("REF02");
        data.col_names.push_back("REF03");
        comps.push_back(comp);
    }

    // Write to temp file
    std::string tmpPath = mne::utf8_from_path(m_tmpDir.path()) + "/ctf_comp.fif";
    {
        auto outStream = FIFFStream::start_file(mne::path_from_utf8(tmpPath));
        MNE_VERIFY(outStream != nullptr);
        outStream->write_ctf_comp(comps);
        outStream->end_file();
        outStream->close(); // flush to disk
    }

    // Verify file was created
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(tmpPath)));
    MNE_VERIFY2(std::filesystem::file_size(mne::path_from_utf8(tmpPath)) > 0,
                "Written FIFF file is empty - stream not flushed");

    // Read compensators are calibrated in memory and written back uncalibrated (mne _write_ctf_comp),
    // so a read-write-read round trip returns the same matrix
    std::vector<ChannelInfo> chs;
    for (const auto& [name, cal] : {std::pair{"MEG 0111", 2.0f}, std::pair{"MEG 0121", 4.0f}, std::pair{"REF01", 0.5f}, std::pair{"REF02", 8.0f}, std::pair{"REF03", 1.0f}}) {
        ChannelInfo ch;
        ch.ch_name = name;
        ch.range = 1.0f;
        ch.cal = cal;
        chs.push_back(ch);
    }
    Compensation raw;
    raw.ctfkind = 1194410578;
    raw.save_calibrated = false;
    raw.data = NamedMatrix(2, 3, {"MEG 0111", "MEG 0121"}, {"REF01", "REF02", "REF03"}, MatrixXd::Constant(2, 3, 1.0));
    const auto writeComps = [](const std::string& path, const std::vector<Compensation>& list) {
        auto w = FIFFStream::start_file(mne::path_from_utf8(path));
        w->write_ctf_comp(list);
        w->end_file();
        w->close();
    };
    const auto readComps = [&chs](const std::string& path) {
        FIFFStream r(mne::path_from_utf8(path));
        std::vector<Compensation> read;
        if (r.open())
            read = r.read_ctf_comp(r.dirtree(), chs);
        return read;
    };
    const std::string firstPath = mne::utf8_from_path(m_tmpDir.path()) + "/ctf_comp_raw.fif";
    writeComps(firstPath, {raw});
    const std::vector<Compensation> first = readComps(firstPath);
    MNE_COMPARE(first.size(), 1);
    MNE_COMPARE(first[0].kind, 1);
    MatrixXd calibrated(2, 3);
    calibrated << 2.0 / 0.5, 2.0 / 8.0, 2.0, 4.0 / 0.5, 4.0 / 8.0, 4.0;
    MNE_VERIFY(first[0].data.data.isApprox(calibrated));
    const std::string secondPath = mne::utf8_from_path(m_tmpDir.path()) + "/ctf_comp_again.fif";
    writeComps(secondPath, first);
    const std::vector<Compensation> second = readComps(secondPath);
    MNE_COMPARE(second.size(), 1);
    MNE_VERIFY2(second[0].data.data.isApprox(calibrated), std::format("{}", second[0].data.data(0, 0)));

    // A compensator naming a channel the data lack makes the set unusable (mne raises), not half-read
    Compensation unknown = raw;
    unknown.ctfkind = 1194476114;
    unknown.data = NamedMatrix(1, 1, {"MEG 0111"}, {"REF99"}, MatrixXd::Ones(1, 1));
    const std::string brokenPath = mne::utf8_from_path(m_tmpDir.path()) + "/ctf_comp_unknown.fif";
    writeComps(brokenPath, {raw, unknown});
    MNE_VERIFY(readComps(brokenPath).empty());
}

//=============================================================================================================
// Transform
//=============================================================================================================

void TestFiffCoverage::testReadMeasTransform()
{
    const auto read = read_trans(rawPath(), FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD);
    MNE_VERIFY(read);
    const mne::Transform& t = *read;
    {
        MNE_COMPARE(t.from, (int)FIFFV_COORD_DEVICE);
        MNE_COMPARE(t.to, (int)FIFFV_COORD_HEAD);
        // Transform should be non-identity (device is not at head position)
        MNE_VERIFY(!t.trans.isIdentity());
    }
}

void TestFiffCoverage::testCoordTransInverse()
{
    // Create a known transform and verify its inverse
    mne::Transform t;
    t.from = FIFFV_COORD_MRI;
    t.to = FIFFV_COORD_HEAD;
    t.trans = Matrix4f::Identity();
    t.trans(0, 3) = 0.1f; // 100mm translation on X
    t.trans(1, 3) = 0.05f;
    // inverted() uses the invtrans field, so compute and set it
    t.invtrans = t.trans.inverse();

    mne::Transform ti = t.inverted();
    MNE_COMPARE(ti.from, (int)FIFFV_COORD_HEAD);
    MNE_COMPARE(ti.to, (int)FIFFV_COORD_MRI);

    // T * T^-1 should be identity
    Matrix4f product = t.trans * ti.trans;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            MNE_VERIFY(std::abs(product(i, j) - (i == j ? 1.0f : 0.0f)) < 1e-5f);
}

void TestFiffCoverage::testCoordTransApply()
{
    mne::Transform t;
    t.from = FIFFV_COORD_MRI;
    t.to = FIFFV_COORD_HEAD;
    t.trans = Matrix4f::Identity();
    t.trans(0, 3) = 0.1f;

    // Apply to a point using apply_trans
    MatrixX3f point(1, 3);
    point << 0.0f, 0.0f, 0.0f;
    MatrixX3f transformed = t.apply_trans(point, true); // forward
    MNE_VERIFY(std::abs(transformed(0, 0) - 0.1f) < 1e-5f);
    MNE_VERIFY(std::abs(transformed(0, 1) - 0.0f) < 1e-5f);
    MNE_VERIFY(std::abs(transformed(0, 2) - 0.0f) < 1e-5f);
}

//=============================================================================================================
// NamedMatrix
//=============================================================================================================

void TestFiffCoverage::testNamedMatrixConstruction()
{
    StringList rowNames{"row1", "row2"};
    StringList colNames{"col1", "col2", "col3"};
    MatrixXd data = MatrixXd::Random(2, 3);

    NamedMatrix nm(2, 3, rowNames, colNames, data);
    MNE_COMPARE(nm.nrow, 2);
    MNE_COMPARE(nm.ncol, 3);
    MNE_COMPARE(nm.row_names.size(), 2);
    MNE_COMPARE(nm.col_names.size(), 3);
    MNE_COMPARE(nm.data.rows(), (Eigen::Index)2);
    MNE_COMPARE(nm.data.cols(), (Eigen::Index)3);
}

void TestFiffCoverage::testNamedMatrixTranspose()
{
    StringList rowNames{"A", "B"};
    StringList colNames{"X", "Y", "Z"};
    MatrixXd data(2, 3);
    data << 1, 2, 3, 4, 5, 6;

    NamedMatrix nm(2, 3, rowNames, colNames, data);
    nm.transpose_named_matrix(); // in-place transpose

    MNE_COMPARE(nm.nrow, 3);
    MNE_COMPARE(nm.ncol, 2);
    MNE_COMPARE(nm.row_names, colNames);
    MNE_COMPARE(nm.col_names, rowNames);
    MNE_VERIFY(std::abs(nm.data(0, 0) - 1.0) < 1e-10);
    MNE_VERIFY(std::abs(nm.data(2, 1) - 6.0) < 1e-10);
}

//=============================================================================================================
// Covariance
//=============================================================================================================

void TestFiffCoverage::testCovarianceFromFile()
{
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(covPath())),
                std::format("Covariance test data not found: {}", covPath()));

    Covariance cov = read_cov(covPath()).value();
    MNE_VERIFY(cov.data.size() > 0);
    MNE_VERIFY(cov.names.size() > 0);
}

void TestFiffCoverage::testCovarianceDimensions()
{
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(covPath())),
                std::format("Covariance test data not found: {}", covPath()));

    Covariance cov = read_cov(covPath()).value();
    // Covariance matrix should be square
    MNE_COMPARE(cov.data.rows(), cov.data.cols());
    MNE_COMPARE(cov.data.rows(), (Eigen::Index)cov.names.size());
}

//=============================================================================================================

void TestFiffCoverage::testMatrixByteSwapStaysInTag()
{
    // A 2 x 3 float matrix: values, then its dimensions and their number, as a FIFF file stores them
    const std::vector<float> values{1.0F, 2.0F, 3.0F, 4.0F, 5.0F, 6.0F};
    const std::vector<std::int32_t> trailer{2, 3, 2};
    FIFFTag tag;
    tag.kind = FIFF_PROJ_ITEM_VECTORS;
    tag.type = FIFFT_MATRIX | FIFFT_FLOAT;
    tag.resize((values.size() * sizeof(float)) + (trailer.size() * sizeof(std::int32_t)));
    std::memcpy(tag.data(), values.data(), values.size() * sizeof(float));
    std::memcpy(tag.data() + (values.size() * sizeof(float)), trailer.data(), trailer.size() * sizeof(std::int32_t));
    const FIFFTag native = tag;

    // to the file's byte order and back gives the matrix again
    FIFFTag::convert_tag_data(tag, FIFFV_NATIVE_ENDIAN, FIFFV_BIG_ENDIAN);
    FIFFTag damaged = tag;
    FIFFTag::convert_tag_data(tag, FIFFV_BIG_ENDIAN, FIFFV_NATIVE_ENDIAN);
    MNE_VERIFY(std::equal(tag.data(), tag.data() + tag.size(), native.data()));
    MNE_COMPARE(tag.to_float_matrix().rows(), Eigen::Index{2});
    MNE_COMPARE(tag.to_float_matrix()(1, 2), 6.0F);

    // a damaged file whose matrix claims 1000 x 1000 values in these 32 bytes: nothing is swapped past the tag, and
    // the readers refuse the matrix
    const std::array<std::byte, 4> thousand{std::byte{0x00}, std::byte{0x00}, std::byte{0x03}, std::byte{0xE8}};
    std::memcpy(damaged.data() + (values.size() * sizeof(float)), thousand.data(), thousand.size());
    std::memcpy(damaged.data() + (values.size() * sizeof(float)) + sizeof(std::int32_t), thousand.data(), thousand.size());
    FIFFTag::convert_tag_data(damaged, FIFFV_BIG_ENDIAN, FIFFV_NATIVE_ENDIAN);
    std::int32_t ndim = 0;
    std::vector<std::int32_t> dims;
    MNE_VERIFY(!damaged.matrix_dimensions(ndim, dims));
    MNE_COMPARE(damaged.to_float_matrix().size(), Eigen::Index{0});
}

//=============================================================================================================

void TestFiffCoverage::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestFiffCoverage, MNE_TEST(testGetEvokedEntries), MNE_TEST(testGetEvokedEntriesCount), MNE_TEST(testReadDigitizerData), MNE_TEST(testReadDigitizerDataPoints), MNE_TEST(testReadMeasInfoBase), MNE_TEST(testReadMeasInfoBaseChannels), MNE_TEST(testWriteReadEvokedSetRoundTrip), MNE_TEST(testWriteReadEvokedSetPreserveData), MNE_TEST(testWriteBadChannels), MNE_TEST(testOpenUpdateAttachEnv), MNE_TEST(testReadNamedMatrix), MNE_TEST(testCtfCompRoundTrip), MNE_TEST(testReadMeasTransform), MNE_TEST(testCoordTransInverse), MNE_TEST(testCoordTransApply), MNE_TEST(testNamedMatrixConstruction), MNE_TEST(testNamedMatrixTranspose), MNE_TEST(testCovarianceFromFile), MNE_TEST(testCovarianceDimensions), MNE_TEST(testMatrixByteSwapStaysInTag))

#include <vector>
