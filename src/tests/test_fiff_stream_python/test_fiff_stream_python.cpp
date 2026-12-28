//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_fiff_stream_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Round-trips FIFFStream tag writers through the readers and mne-python.
 *
 * The existing writer tests only check that a tag was written. Here every
 * structure is written to one file, read back by MNE-CPP and compared field by
 * field. mne-python's tag reader (mne._fiff.tag.read_tag) read the same file to
 * confirm the on-disk layout, giving the values asserted below:
 *
 *   sparse CCS / RCS 3 x 4 [[1,0,2,0],[0,0,3,4],[5,0,0,6]]   -> scipy csc / csr equal to it
 *   int matrix 2 x 3 [[1,2,3],[4,5,6]]                      -> int32 array equal to it
 *   named matrix 2 x 3 (rows R1 R2, cols C1 C2 C3)          -> _read_named_matrix
 *   projectors (active PCA-1, inactive PCA-2)                -> _read_proj desc / active / data
 *   MEG -> head transform (30 deg about z, move 1, 2, 3 cm)  -> Transform('meg', 'head')
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/annotations.h>
#include <mne/core/channel_info.h>
#include <mne/core/compensation.h>
#include <mne/core/raw.h>
#include <mne/core/covariance.h>
#include <mne/core/digitizer_data.h>
#include <mne/core/info.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/io/fiff/fiff_tag_values_p.h>
#include <mne/io/fiff/fiff_dir_node.h>
#include <mne/io/fiff/fiff_explain.h>
#include <mne/core/projection.h>
#include <mne/core/named_matrix.h>
#include <mne/core/transform.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/dig_point_set.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/fiff/fiff_dig_io.h>
#include <mne/io/fiff/fiff_annotations_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <regex>
#include <string>
#include <vector>
#include <cstdint>
#include <utility>
#include <sstream>
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

Info raw_info()
{
    Info info;
    info.sfreq = 1024.0f;
    info.linefreq = 50.0f;
    info.nchan = 2;
    ChannelInfo channel;
    channel.kind = FIFFV_EEG_CH;
    channel.unit = FIFF_UNIT_V;
    channel.ch_name = "EEG 001";
    channel.range = 2.7f;
    channel.cal = 1e-6f;
    info.chs.push_back(channel);
    channel.ch_name = "EEG 002";
    channel.range = 0.5f;
    channel.cal = 4e-6f;
    info.chs.push_back(channel);
    info.ch_names = {"EEG 001", "EEG 002"};
    return info;
}

MatrixXf sparseReference()
{
    MatrixXf m(3, 4);
    m << 1, 0, 2, 0,
        0, 0, 3, 4,
        5, 0, 0, 6;
    return m;
}

} // namespace

//=============================================================================================================
/**
 * Round-trips FIFFStream tag writers through their readers.
 */
class TestFiffStreamPython
{
public:
    void initTestCase();
    void sparseMatrices_data();
    void sparseMatrices();
    void intMatrix();
    void namedMatrix();
    void compensationCalibration();
    void matrixAcrossChunks();
    void projectors();
    void coordTrans();
    void copiesProcessingHistory();
    void attachesEnvironment();
    void readsFloatCovariance();
    void readsMeasInfo();
    void readsDamagedMeasInfo();
    void readsTagTypes();
    void tagByteOrder();
    void readsSignedShortRaw();
    void writesPhysicalRaw();
    void rejectsDamagedRaw();
    void printsDirectoryTree();
    void refusesUnwritablePath();
    void writesAnnotationsAndDevice();

private:
    std::shared_ptr<FIFFDirNode> findBlock(int kind) const;

    const mne::TemporaryDirectory m_dir{"test_fiff_stream_python"};
    std::string m_path;
    std::unique_ptr<FIFFStream> m_stream;
    Matrix3f m_rot;
    Vector3f m_move;
};

//=============================================================================================================

void TestFiffStreamPython::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
    m_path = utf8_from_path(m_dir.file_path("stream-roundtrip.fif"));

    m_rot = AngleAxisf(static_cast<float>(std::numbers::pi / 6.0), Vector3f::UnitZ()).toRotationMatrix();
    m_move = Vector3f(0.01f, 0.02f, 0.03f);

    {
        auto w = FIFFStream::start_file(mne::path_from_utf8(m_path));
        MNE_VERIFY(w);
        const SparseMatrix<float> sp = sparseReference().sparseView();
        w->write_float_sparse_ccs(FIFF_MNE_FORWARD_SOLUTION, sp);
        w->write_float_sparse_rcs(FIFF_MNE_FORWARD_SOLUTION_GRAD, sp);

        MatrixXi im(2, 3);
        im << 1, 2, 3, 4, 5, 6;
        w->write_int_matrix(FIFF_MNE_SOURCE_SPACE_TRIANGLES, im);

        NamedMatrix named;
        named.nrow = 2;
        named.ncol = 3;
        named.row_names.push_back("R1");
        named.row_names.push_back("R2");
        named.col_names.push_back("C1");
        named.col_names.push_back("C2");
        named.col_names.push_back("C3");
        named.data.resize(2, 3);
        named.data << 0.5, -1.0, 2.0, 3.5, 0.0, -4.25;
        w->write_named_matrix(FIFF_MNE_CTF_COMP_DATA, named);

        std::vector<Projection> projs;
        for (int k = 0; k < 2; ++k) {
            NamedMatrix vec;
            vec.nrow = 1;
            vec.ncol = 3;
            vec.col_names.push_back("MEG 0113");
            vec.col_names.push_back("MEG 0112");
            vec.col_names.push_back("MEG 0111");
            vec.data = RowVector3d(k == 0 ? 0.6 : 0.0, 0.8, k == 0 ? 0.0 : 0.6);
            projs.push_back(Projection(FIFFV_PROJ_ITEM_FIELD, k == 0, std::format("PCA-{}", k + 1), vec));
        }
        w->write_proj(projs);

        w->write_coord_trans(mne::Transform(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, m_rot, m_move));
        w->end_file();
    }

    m_stream = std::make_unique<FIFFStream>(mne::path_from_utf8(m_path));
    MNE_VERIFY(m_stream->open());
}

//=============================================================================================================

std::shared_ptr<FIFFDirNode> TestFiffStreamPython::findBlock(int kind) const
{
    const std::vector<std::shared_ptr<FIFFDirNode>> nodes = m_stream->dirtree()->dir_tree_find(kind);
    return nodes.empty() ? std::shared_ptr<FIFFDirNode>() : nodes.front();
}

//=============================================================================================================

void TestFiffStreamPython::sparseMatrices_data()
{
    mne::test::add_column<int>("kind");
    mne::test::new_row("CCS") << static_cast<int>(FIFF_MNE_FORWARD_SOLUTION);
    mne::test::new_row("RCS") << static_cast<int>(FIFF_MNE_FORWARD_SOLUTION_GRAD);
}

void TestFiffStreamPython::sparseMatrices()
{
    MNE_FETCH(int, kind);
    const std::optional<FIFFTag> tag = m_stream->dirtree()->find_tag(*m_stream, kind);
    MNE_VERIFY(tag);
    MNE_VERIFY(tag->is_matrix());
    const MatrixXd back = MatrixXd(tag->to_sparse_float_matrix());
    MNE_COMPARE(back.rows(), 3);
    MNE_COMPARE(back.cols(), 4);
    MNE_VERIFY2((back - sparseReference().cast<double>()).cwiseAbs().maxCoeff() == 0.0,
                std::string("sparse round trip differs"));
}

//=============================================================================================================

void TestFiffStreamPython::intMatrix()
{
    const std::optional<FIFFTag> tag = m_stream->dirtree()->find_tag(*m_stream, FIFF_MNE_SOURCE_SPACE_TRIANGLES);
    MNE_VERIFY(tag);
    MatrixXi expected(2, 3);
    expected << 1, 2, 3, 4, 5, 6;
    // Like the float decoders, toIntMatrix returns the transpose of the
    // stored row-major matrix; callers transpose it back.
    MNE_COMPARE(MatrixXi(tag->to_int_matrix().transpose()), expected);
}

//=============================================================================================================

void TestFiffStreamPython::namedMatrix()
{
    MNE_VERIFY(findBlock(FIFFB_MNE_NAMED_MATRIX));
    NamedMatrix back;
    MNE_VERIFY(m_stream->read_named_matrix(m_stream->dirtree(), FIFF_MNE_CTF_COMP_DATA, back));
    MNE_COMPARE(back.nrow, 2);
    MNE_COMPARE(back.ncol, 3);
    MNE_COMPARE(back.row_names, StringList({"R1", "R2"}));
    MNE_COMPARE(back.col_names, StringList({"C1", "C2", "C3"}));
    MatrixXd expected(2, 3);
    expected << 0.5, -1.0, 2.0, 3.5, 0.0, -4.25;
    MNE_COMPARE(back.data, expected);
}

//=============================================================================================================

void TestFiffStreamPython::compensationCalibration()
{
    std::vector<ChannelInfo> channels;
    const auto addChannel = [&](const char* name, float range, float cal) {
        auto& ch = channels.emplace_back();
        ch.ch_name = name;
        ch.range = range;
        ch.cal = cal;
    };
    addChannel("C2", 2, 4);
    addChannel("R1", 4, 0.5f);
    addChannel("C3", 0.5f, 2);
    addChannel("R2", 2, 2);
    addChannel("C1", 2, 0.25f);

    std::vector<Compensation> comps(2);
    auto& comp = comps.front();
    comp.ctfkind = 1194410578;
    MatrixXd stored(2, 3);
    stored << 0.5, -1, 2, 3.5, 0, -4.25;
    comp.data = NamedMatrix(2, 3, {"R2", "R1"}, {"C3", "C1", "C2"}, stored);
    // Generated with MNE-Python 1.13.2, mne._fiff.ctf_comp._calibrate_comp, in matrix name order.
    MatrixXd expected(2, 3);
    expected << 2, -8, 1, 7, 0, -1.0625;
    MNE_VERIFY(comp.calibrate(channels));
    MNE_COMPARE(comp.data.data, expected);
    MNE_COMPARE(comp.rowcals, std::vector<double>({4, 2}));
    MNE_COMPARE(comp.colcals, std::vector<double>({1, 2, 0.125}));

    auto& calibrated = comps.back();
    calibrated = comp;
    calibrated.ctfkind = 1194476114;
    calibrated.save_calibrated = true;
    const auto path = m_dir.file_path("compensation.fif");
    {
        auto writer = FIFFStream::start_file(path);
        MNE_VERIFY(writer);
        writer->write_ctf_comp(comps);
        writer->end_file();
    }
    MNE_COMPARE(comp.data.data, expected);
    FIFFStream reader(path);
    MNE_VERIFY(reader.open());
    const auto blocks = reader.dirtree()->dir_tree_find(FIFFB_MNE_CTF_COMP_DATA);
    MNE_COMPARE(blocks.size(), 2);
    NamedMatrix disk;
    MNE_VERIFY(reader.read_named_matrix(blocks.front(), FIFF_MNE_CTF_COMP_DATA, disk));
    MNE_COMPARE(disk.data, stored);
    MNE_COMPARE(disk.row_names, comp.data.row_names);
    MNE_COMPARE(disk.col_names, comp.data.col_names);
    const auto back = reader.read_ctf_comp(reader.dirtree(), channels);
    MNE_COMPARE(back.size(), 2);
    MNE_COMPARE(back.front().data.data, expected);
    MNE_VERIFY(back.back().save_calibrated);
    MNE_COMPARE(back.back().data.data, expected);
    MNE_COMPARE(back.back().colcals, std::vector<double>({1, 1, 1}));

    channels.back().range = 0;
    MNE_VERIFY(!comp.calibrate(channels));
    channels.back().range = 2;
    addChannel("C1", 2, 0.25f);
    MNE_VERIFY(!comp.calibrate(channels));
    comp.data.col_names.pop_back();
    MNE_VERIFY(!comp.calibrate(channels));
    MNE_COMPARE(comp.data.data, expected);
    MNE_COMPARE(comp.colcals, std::vector<double>({1, 2, 0.125}));
}

//=============================================================================================================

void TestFiffStreamPython::matrixAcrossChunks()
{
    for (const int columns : {257, 4101}) {
        MatrixXf samples(19, columns);
        for (int row = 0; row < samples.rows(); ++row)
            for (int col = 0; col < columns; ++col)
                samples(row, col) = static_cast<float>(row * 10000 + col);
        const auto path = m_dir.file_path("long-epochs.fif");
        {
            auto writer = FIFFStream::start_file(path);
            MNE_VERIFY(writer);
            writer->write_float_matrix(FIFF_EPOCH, samples);
            writer->end_file();
        }
        FIFFStream reader(path);
        MNE_VERIFY(reader.open());
        const auto tag = reader.dirtree()->find_tag(reader, FIFF_EPOCH);
        MNE_VERIFY(tag);
        MNE_COMPARE(MatrixXf(tag->to_float_matrix().transpose()), samples);
    }
}

//=============================================================================================================

void TestFiffStreamPython::projectors()
{
    const std::vector<Projection> back = m_stream->read_proj(m_stream->dirtree());
    MNE_COMPARE(back.size(), 2);
    MNE_COMPARE(back[0].desc, std::string("PCA-1"));
    MNE_COMPARE(back[1].desc, std::string("PCA-2"));
    MNE_COMPARE(back[0].active, true);
    MNE_COMPARE(back[1].active, false);
    MNE_COMPARE(back[0].kind, static_cast<fiff_int_t>(FIFFV_PROJ_ITEM_FIELD));
    // Channel names are read without spaces (FIFF convention in MNE-CPP).
    MNE_COMPARE(back[0].data.col_names, StringList({"MEG 0113", "MEG 0112", "MEG 0111"}));
    MNE_VERIFY((back[0].data.data - RowVector3d(0.6, 0.8, 0.0)).cwiseAbs().maxCoeff() < 1e-7);
    MNE_VERIFY((back[1].data.data - RowVector3d(0.0, 0.8, 0.6)).cwiseAbs().maxCoeff() < 1e-7);
}

//=============================================================================================================

void TestFiffStreamPython::coordTrans()
{
    const std::optional<FIFFTag> tag = m_stream->dirtree()->find_tag(*m_stream, FIFF_COORD_TRANS);
    MNE_VERIFY(tag);
    const mne::Transform t = tag->to_coord_trans();
    MNE_COMPARE(t.from, static_cast<fiff_int_t>(FIFFV_COORD_DEVICE));
    MNE_COMPARE(t.to, static_cast<fiff_int_t>(FIFFV_COORD_HEAD));
    MNE_VERIFY((t.trans.block<3, 3>(0, 0) - m_rot).cwiseAbs().maxCoeff() < 1e-7f);
    MNE_VERIFY((t.trans.block<3, 1>(0, 3) - m_move).cwiseAbs().maxCoeff() < 1e-7f);
    // The stored inverse must undo the transform.
    MNE_VERIFY((t.trans * t.invtrans - Matrix4f::Identity()).cwiseAbs().maxCoeff() < 1e-6f);

    // A truncated struct payload must yield the default value, not read past the tag data.
    FIFFTag truncated;
    truncated.assign(tag->bytes().first(8));
    truncated.type = FIFFT_COORD_TRANS_STRUCT;
    MNE_COMPARE(truncated.to_coord_trans().from, mne::Transform().from);
    truncated.type = FIFFT_DIG_POINT_STRUCT;
    MNE_COMPARE(truncated.to_dig_point().kind, DigPoint().kind);
    truncated.type = FIFFT_ID_STRUCT;
    MNE_COMPARE(truncated.to_fiff_id().version, FIFFId().version);
    truncated.type = FIFFT_CH_INFO_STRUCT;
    MNE_COMPARE(truncated.to_ch_info().ch_name, ChannelInfo().ch_name);
}

//=============================================================================================================

void TestFiffStreamPython::copiesProcessingHistory()
{
    // data/sss_history_raw.fif (make_proc_history_fixture.py) carries three MaxFilter
    // runs; mne-python reads 10th-order SSS info for the first two and cross-talk
    // compensation (5 entries) for the second.
    const std::string src = std::string(MNE_FIFF_STREAM_DATA_DIR "/sss_history_raw.fif");
    auto historyOf = [](const std::string& path, std::vector<std::shared_ptr<FIFFDirNode>>& runs) {
        FIFFStream stream(mne::path_from_utf8(path));
        if (!stream.open())
            return false;
        const std::vector<std::shared_ptr<FIFFDirNode>> hist = stream.dirtree()->dir_tree_find(FIFFB_PROCESSING_HISTORY);
        if (hist.empty())
            return false;
        runs = hist[0]->dir_tree_find(FIFFB_PROCESSING_RECORD);
        stream.close();
        return true;
    };
    std::vector<std::shared_ptr<FIFFDirNode>> srcRuns;
    MNE_VERIFY(historyOf(src, srcRuns));
    MNE_COMPARE(srcRuns.size(), 3);

    const std::string dst = mne::utf8_from_path(m_dir.file_path("history-copy.fif"));
    {
        auto w = FIFFStream::start_file(mne::path_from_utf8(dst));
        MNE_VERIFY(w);
        fiff_int_t nchan = 3;
        w->write_int(FIFF_NCHAN, &nchan);
        w->end_file();
    }
    MNE_VERIFY(FIFFStream::copy_processing_history(mne::path_from_utf8(src), mne::path_from_utf8(dst)));

    std::vector<std::shared_ptr<FIFFDirNode>> dstRuns;
    MNE_VERIFY(historyOf(dst, dstRuns));
    MNE_COMPARE(dstRuns.size(), srcRuns.size());
    for (int k = 0; k < std::ssize(srcRuns); ++k) {
        MNE_COMPARE(dstRuns[k]->nchild(), srcRuns[k]->nchild());
        MNE_COMPARE(dstRuns[k]->dir_tree_find(FIFFB_SSS_INFO).size(), srcRuns[k]->dir_tree_find(FIFFB_SSS_INFO).size());
        MNE_COMPARE(dstRuns[k]->dir_tree_find(FIFFB_SSS_CAL_ADJUST).size(), srcRuns[k]->dir_tree_find(FIFFB_SSS_CAL_ADJUST).size());
        MNE_COMPARE(dstRuns[k]->dir_tree_find(FIFFB_CHANNEL_DECOUPLER).size(), srcRuns[k]->dir_tree_find(FIFFB_CHANNEL_DECOUPLER).size());
    }

    // Nothing is copied from a missing source or one without history, nor into a missing destination
    const auto readAll = [](const std::string& file) {
        std::ifstream in(mne::path_from_utf8(file), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    const std::string before = readAll(dst);
    MNE_VERIFY(!FIFFStream::copy_processing_history(m_dir.file_path("missing.fif"), mne::path_from_utf8(dst)));
    const std::string plain = mne::utf8_from_path(m_dir.file_path("history-none.fif"));
    {
        auto w = FIFFStream::start_file(mne::path_from_utf8(plain));
        MNE_VERIFY(w);
        fiff_int_t nchan = 1;
        w->write_int(FIFF_NCHAN, &nchan);
        w->end_file();
    }
    MNE_VERIFY(!FIFFStream::copy_processing_history(mne::path_from_utf8(plain), mne::path_from_utf8(dst)));
    MNE_VERIFY(!FIFFStream::copy_processing_history(mne::path_from_utf8(src), m_dir.file_path("missing-dst.fif")));
    MNE_VERIFY(!std::filesystem::exists(m_dir.file_path("missing-dst.fif")));
    const std::string after = readAll(dst);
    MNE_VERIFY(!after.empty());
    MNE_COMPARE(after, before);
}

//=============================================================================================================

void TestFiffStreamPython::attachesEnvironment()
{
    const std::string path = mne::utf8_from_path(m_dir.file_path("env.fif"));
    {
        auto w = FIFFStream::start_file(mne::path_from_utf8(path));
        MNE_VERIFY(w);
        w->start_block(FIFFB_MEAS);
        fiff_int_t nchan = 3;
        w->write_int(FIFF_NCHAN, &nchan);
        w->end_block(FIFFB_MEAS);
        w->end_file();
    }
    {
        auto u = FIFFStream::open_update(mne::path_from_utf8(path));
        MNE_VERIFY(u);
        MNE_VERIFY(u->attach_env(std::string("/data/stüdy"), std::string("mne_process --raw a.fif")));
        u->close();
    }

    FIFFStream r(mne::path_from_utf8(path));
    MNE_VERIFY(r.open());
    const std::vector<std::shared_ptr<FIFFDirNode>> env = r.dirtree()->dir_tree_find(FIFFB_MNE_ENV);
    MNE_COMPARE(env.size(), 1);
    const auto workingDir = env[0]->find_tag(r, FIFF_MNE_ENV_WORKING_DIR);
    MNE_VERIFY(workingDir);
    // Strings are written as UTF-8: the tag holds the bytes, not the characters, of a non-ASCII path.
    MNE_COMPARE(workingDir->to_string(), std::string("/data/stüdy"));
    const auto commandLine = env[0]->find_tag(r, FIFF_MNE_ENV_COMMAND_LINE);
    MNE_VERIFY(commandLine);
    MNE_COMPARE(commandLine->to_string(), std::string("mne_process --raw a.fif"));
    // The measurement block written before is still there.
    const std::vector<std::shared_ptr<FIFFDirNode>> meas = r.dirtree()->dir_tree_find(FIFFB_MEAS);
    MNE_COMPARE(meas.size(), 1);
    const auto nchan = meas[0]->find_tag(r, FIFF_NCHAN);
    MNE_VERIFY(nchan);
    MNE_COMPARE(*nchan->to_int(), 3);
    r.close();
}

void TestFiffStreamPython::readsFloatCovariance()
{
    // data/float_cov.fif (make_float_cov_fixture.py): single-precision covariances as MNE-C writes them.
    FIFFStream stream(mne::path_from_utf8(std::string(MNE_FIFF_STREAM_DATA_DIR "/float_cov.fif")));
    MNE_VERIFY(stream.open());

    Covariance noise;
    MNE_VERIFY(stream.read_cov(stream.dirtree(), FIFFV_MNE_NOISE_COV, noise));
    MNE_COMPARE(noise.dim, 3);
    MNE_COMPARE(noise.nfree, 42);
    MNE_VERIFY(!noise.diag);
    MNE_COMPARE(noise.names, StringList({"A", "B", "C"}));
    Matrix3d full;
    full << 1.164402008, 0.134921417, 0.535389721,
        0.134921417, 2.983242273, -0.174825236,
        0.535389721, -0.174825236, 3.042061329;
    MNE_VERIFY((noise.data - full).cwiseAbs().maxCoeff() < 1e-6);
    MNE_VERIFY((noise.eig - Vector3d(1.006871979, 2.928603736, 3.254229896)).cwiseAbs().maxCoeff() < 1e-6);
    // Rows of eigvec are the eigenvectors, as in mne-python (whitener = diag(1/sqrt(eig)) * eigvec).
    MNE_COMPARE(noise.eigvec.rows(), 3);
    MNE_VERIFY((noise.eigvec * full - noise.eig.asDiagonal() * noise.eigvec).cwiseAbs().maxCoeff() < 1e-5);
    MNE_COMPARE(noise.bads, StringList({"B"}));
    MNE_COMPARE(noise.projs.size(), 1);
    MNE_COMPARE(noise.projs[0].desc, std::string("ECG-1"));
    MNE_COMPARE(noise.projs[0].kind, static_cast<fiff_int_t>(FIFFV_PROJ_ITEM_FIELD));
    MNE_VERIFY(!noise.projs[0].active);
    MNE_COMPARE(noise.projs[0].data.col_names, StringList({"A", "B", "C"}));
    MNE_VERIFY((noise.projs[0].data.data - RowVector3d(0.0, 0.6, 0.8)).cwiseAbs().maxCoeff() < 1e-7);

    Covariance source;
    MNE_VERIFY(stream.read_cov(stream.dirtree(), FIFFV_MNE_SOURCE_COV, source));
    MNE_VERIFY(source.diag);
    MNE_COMPARE(source.nfree, -1);
    MNE_COMPARE(source.data.col(0), Vector4d(1.5, 2.5, 3.5, 4.5));

    Covariance missing;
    MNE_VERIFY(!stream.read_cov(stream.dirtree(), FIFFV_MNE_DEPTH_PRIOR_COV, missing));
    stream.close();
}

//=============================================================================================================

void TestFiffStreamPython::readsDamagedMeasInfo()
{
    // Found by reading MNE-Python's testing data under AddressSanitizer (MNE Inspect, IN-001): montage/egi_dig_raw.fif
    // has a FIFF_MEAS_DATE of the seconds alone, which was read as two integers, past the end of the tag. MNE-Python
    // reads such a date as (seconds, 0). A tag of another type than FIFF prescribes (FIFF_NCHAN as a float) makes the
    // measurement info unreadable, never a dereferenced nullptr.
    const auto write = [this](const std::string& name, bool floatChannels) {
        const std::filesystem::path file = m_dir.file_path(name);
        std::unique_ptr<FIFFStream> stream = FIFFStream::start_file(file);
        stream->start_block(FIFFB_MEAS);
        stream->start_block(FIFFB_MEAS_INFO);
        const fiff_int_t nchan = 1;
        const float nchanFloat = 1.0f;
        if (floatChannels) {
            stream->write_float(FIFF_NCHAN, &nchanFloat);
        } else {
            stream->write_int(FIFF_NCHAN, &nchan);
        }
        const float sfreq = 250.0f;
        stream->write_float(FIFF_SFREQ, &sfreq);
        const fiff_int_t seconds = 1200000000;
        stream->write_int(FIFF_MEAS_DATE, &seconds);
        ChannelInfo channel;
        channel.ch_name = "EEG 001";
        channel.kind = FIFFV_EEG_CH;
        channel.cal = 1.0f;
        channel.range = 1.0f;
        channel.unit = FIFF_UNIT_V;
        stream->write_ch_info(channel);
        stream->end_block(FIFFB_MEAS_INFO);
        stream->end_block(FIFFB_MEAS);
        stream->end_file();
        stream->close();
        return file;
    };
    {
        FIFFStream stream(write("seconds-only.fif", false));
        MNE_VERIFY(stream.open());
        Info info;
        std::shared_ptr<FIFFDirNode> meas;
        MNE_VERIFY(stream.read_meas_info(stream.dirtree(), info, meas));
        MNE_COMPARE(info.meas_date[0], 1200000000);
        MNE_COMPARE(info.meas_date[1], 0);
        MNE_COMPARE(info.nchan, 1);
    }
    {
        FIFFStream stream(write("float-nchan.fif", true));
        MNE_VERIFY(stream.open());
        Info info;
        std::shared_ptr<FIFFDirNode> meas;
        MNE_VERIFY(!stream.read_meas_info(stream.dirtree(), info, meas));
    }
    // The checked values of a tag
    FIFFTag integer;
    integer.kind = FIFF_NCHAN;
    integer.type = FIFFT_INT;
    integer.resize(4);
    const fiff_int_t three = 3;
    std::memcpy(integer.data(), &three, sizeof(three));
    MNE_COMPARE(fiff_int_of(integer).value_or(-1), 3);
    MNE_VERIFY(!fiff_float_of(integer).has_value());
    MNE_VERIFY(!fiff_int_of(std::nullopt).has_value());
    integer.resize(2);
    MNE_VERIFY(!fiff_int_of(integer).has_value());
}

//=============================================================================================================

void TestFiffStreamPython::readsMeasInfo()
{
    // data/meas_info.fif (make_meas_info_fixture.py); expected values are mne-python's read_info.
    FIFFStream stream(mne::path_from_utf8(std::string(MNE_FIFF_STREAM_DATA_DIR "/meas_info.fif")));
    MNE_VERIFY(stream.open());
    Info info;
    std::shared_ptr<FIFFDirNode> meas;
    MNE_VERIFY(stream.read_meas_info(stream.dirtree(), info, meas));

    // The Isotrak's own FIFF_MNE_COORD_FRAME overrides the head-frame default.
    const DigitizerData digData = stream.read_digitizer_data(stream.dirtree()).value();
    MNE_COMPARE(digData.coord_frame, FIFFV_COORD_MRI);
    MNE_COMPARE(digData.points.size(), std::size_t{3});
    MNE_COMPARE(digData.points[2].coord_frame, FIFFV_COORD_MRI);
    MNE_COMPARE(digData.points[2].ident, 3);
    stream.close();

    MNE_COMPARE(info.nchan, 2);
    MNE_COMPARE(info.meas_id.version, 65540);
    MNE_COMPARE(info.meas_id.machid[0], 11);
    MNE_COMPARE(info.meas_id.machid[1], 22);
    // Without FIFF_MEAS_DATE the date comes from the measurement id.
    MNE_COMPARE(info.meas_date[0], 1700000000);
    MNE_COMPARE(info.meas_date[1], 250000);
    MNE_COMPARE(info.utc_offset, std::string("+0100"));
    MNE_COMPARE(info.gantry_angle, 68);
    MNE_COMPARE(info.acq_pars, std::string("pars"));
    MNE_COMPARE(info.acq_stim, std::string("stim"));

    // ctf_head_t only in the HPI result block.
    MNE_COMPARE(info.ctf_head_t.from, FIFFV_MNE_COORD_CTF_HEAD);
    Matrix4f devCtf;
    devCtf << 0, 0, -1, 0.022f, -1, 0, 0, -0.006f, 0, 1, 0, 0.03f, 0, 0, 0, 1;
    MNE_VERIFY((info.dev_ctf_t.trans - devCtf).cwiseAbs().maxCoeff() < 1e-6f);

    MNE_COMPARE(info.dig.size(), 3);
    for (const DigPoint& d : info.dig)
        MNE_COMPARE(d.coord_frame, FIFFV_COORD_MRI);
    MNE_VERIFY((Map<const Vector3f>(info.dig[1].r) - Vector3f(0.0f, 0.1f, 0.0f)).norm() < 1e-7f);
    MNE_COMPARE(info.dig_trans.from, FIFFV_COORD_MRI);
    MNE_COMPARE(info.dig_trans.to, FIFFV_COORD_HEAD);
    MNE_VERIFY(std::abs(info.dig_trans.trans(2, 3) - 0.04f) < 1e-7f);
}

//=============================================================================================================

void TestFiffStreamPython::readsTagTypes()
{
    // data/tag_types.fif (make_tag_types_fixture.py): big-endian payloads of every swapped type.
    FIFFStream stream(mne::path_from_utf8(MNE_FIFF_STREAM_DATA_DIR "/tag_types.fif"));
    MNE_VERIFY(stream.open());
    auto tag = [&](int kind) {
        std::optional<FIFFTag> t;
        t = stream.dirtree()->find_tag(stream, kind);
        return t;
    };

    std::optional<FIFFTag> t = tag(901);
    MNE_VERIFY(t);
    MNE_COMPARE(t->to_double()[0], 1.25);
    MNE_COMPARE(t->to_double()[1], -2.5e-12);
    MNE_COMPARE(t->to_double()[2], 3.0e200);
    t = tag(902);
    MNE_COMPARE(t->to_short()[0], std::int16_t(-3));
    MNE_COMPARE(t->to_short()[2], std::int16_t(-32000));
    t = tag(903);
    MNE_COMPARE(t->to_unsigned_short()[1], std::uint16_t(40000));
    MNE_COMPARE(t->to_unsigned_short()[2], std::uint16_t(65535));
    t = tag(904);
    MNE_COMPARE(*t->to_julian(), 2461318); // 2026-10-04
    t = tag(905);
    MNE_COMPARE(t->to_dau_pack16()[0], std::int16_t(-7));
    MNE_COMPARE(t->to_dau_pack16()[1], std::int16_t(12345));
    // Complex and matrix payloads have no typed accessor; read the swapped data directly.
    auto floats = [](const FIFFTag& x) {
        return reinterpret_cast<const float*>(x.data());
    };
    t = tag(906);
    MNE_COMPARE(floats(*t)[0], 1.5f);
    MNE_COMPARE(floats(*t)[1], -2.0f);
    MNE_COMPARE(floats(*t)[3], 4.0f);

    // Dense matrices keep their trailing dimensions (ncol, nrow, ndim) in host order.
    std::int32_t ndim = 0;
    std::vector<std::int32_t> dims;
    t = tag(907);
    MNE_VERIFY(t->matrix_dimensions(ndim, dims));
    MNE_COMPARE(dims, std::vector<std::int32_t>({3, 2}));
    MNE_COMPARE(reinterpret_cast<const double*>(t->data())[5], 6.5);
    t = tag(908);
    MNE_VERIFY(t->matrix_dimensions(ndim, dims));
    MNE_COMPARE(dims, std::vector<std::int32_t>({2, 1}));
    MNE_COMPARE(floats(*t)[3], -4.0f);

    MatrixXd expected(4, 4);
    expected << 1, 0, 2, 0, 0, 0, 3, 4, 5, 0, 0, 6, 0, 7, 0, 0;
    for (int kind : {909, 910}) {
        t = tag(kind);
        MNE_VERIFY(t);
        MNE_COMPARE(MatrixXd(t->to_sparse_float_matrix()), expected);
    }

    // getInfo names the type of each tag as make_tag_types_fixture.py wrote it.
    const std::vector<std::pair<int, std::string>> infos{{901, "Simple type FIFFT_DOUBLE"}, {902, "Simple type FIFFT_SHORT"}, {903, "Simple type FIFFT_USHORT"}, {904, "Simple type FIFFT_JULIAN"}, {905, "Simple type FIFFT_DAU_PACK16"}, {906, "Simple type FIFFT_COMPLEX_FLOAT"}, {907, "Matrix of type FIFFT_DOUBLE"}, {908, "Matrix of type FIFFT_COMPLEX_FLOAT"}, {909, "Matrix of type FIFFT_FLOAT"}};
    for (const auto& [kind, info] : infos)
        MNE_COMPARE(tag(kind)->info(), info);
    FIFFTag unknown;
    unknown.type = 9999;
    MNE_COMPARE(unknown.info(), std::string("Structure unknown"));

    // write_tag must turn every payload back into file byte order.
    const std::string copyPath = mne::utf8_from_path(m_dir.file_path("tag-types-copy.fif"));
    {
        auto w = FIFFStream::start_file(mne::path_from_utf8(copyPath));
        MNE_VERIFY(w);
        for (int kind = 901; kind <= 910; ++kind)
            w->write_tag(*tag(kind));
        w->end_file();
    }
    FIFFStream copy(mne::path_from_utf8(copyPath));
    MNE_VERIFY(copy.open());
    for (int kind = 901; kind <= 910; ++kind) {
        const std::optional<FIFFTag> back = copy.dirtree()->find_tag(copy, kind);
        MNE_VERIFY(back);
        const std::optional<FIFFTag> orig = tag(kind);
        MNE_VERIFY2(back->size() == orig->size() && std::memcmp(back->data(), orig->data(), static_cast<size_t>(orig->size())) == 0,
                    std::format("tag {} changed in write_tag", kind));
    }
    copy.close();
    stream.close();
}

//=============================================================================================================

void TestFiffStreamPython::tagByteOrder()
{
    // A pair of signed 64-bit counters. Check the bytes independently of both decoding paths.
    const std::int64_t counts[] = {0x0102030405060708LL, -258};
    const unsigned char big[] = {0, 0, 1, 44, 0, 0, 0, 11, 0, 0, 0, 16, 0, 0, 0, 0,
                                 1, 2, 3, 4, 5, 6, 7, 8, 255, 255, 255, 255, 255, 255, 254, 254};
    const unsigned char little[] = {44, 1, 0, 0, 11, 0, 0, 0, 16, 0, 0, 0, 0, 0, 0, 0,
                                    8, 7, 6, 5, 4, 3, 2, 1, 254, 254, 255, 255, 255, 255, 255, 255};
    FIFFTag tag;
    tag.kind = FIFF_DATA_BUFFER;
    tag.type = FIFFT_LONG;
    tag.next = FIFFV_NEXT_SEQ;
    tag.resize(sizeof(counts));
    std::memcpy(tag.data(), counts, sizeof(counts));
    for (bool littleEndian : {false, true}) {
        auto memory = std::make_unique<MemoryByteStream>();
        const auto& bytes = memory->data();
        FIFFStream stream(std::move(memory));
        stream.set_little_endian(littleEndian);
        stream.write_tag(tag);
        MNE_COMPARE(bytes.size(), sizeof(big));
        MNE_VERIFY(std::memcmp(bytes.data(), littleEndian ? little : big, sizeof(big)) == 0);
        MNE_VERIFY(std::memcmp(tag.data(), counts, sizeof(counts)) == 0);

        const auto whole = stream.read_tag(0);
        MNE_VERIFY(whole && whole->size() == sizeof(counts));
        MNE_VERIFY(std::memcmp(whole->data(), counts, sizeof(counts)) == 0);
        MNE_VERIFY(stream.byte_stream().seek(0));
        auto header = stream.read_tag_info();
        MNE_VERIFY(header && header->size() == sizeof(counts));
        MNE_COMPARE(header->type, FIFFT_LONG);
        MNE_VERIFY(stream.read_tag_data(*header, 16));
        MNE_VERIFY(std::memcmp(header->data(), counts, sizeof(counts)) == 0);
        MNE_VERIFY(!stream.read_tag_data(*header, 17)); // one byte short
        MNE_VERIFY(!stream.read_tag_info());
    }
}

//=============================================================================================================

void TestFiffStreamPython::readsSignedShortRaw()
{
    // FIFFT_SHORT, not FIFFT_DAU_PACK16. Each pair is one frame. Checked against MNE-Python 1.13.2
    // raw.get_data() and raw.first_time + raw.times, including the zero-filled three-frame gap.
    const auto path = m_dir.file_path("signed_short_raw.fif");
    RowVectorXd cals;
    auto out = FIFFStream::start_writing_raw(path, raw_info(), cals, defaultMatrixXi, false, FIFFT_SHORT);
    MNE_VERIFY(out);
    constexpr int first = 1 << 24; // adjacent sample numbers are no longer distinguishable in float
    constexpr int skip = 1;
    out->write_int(FIFF_FIRST_SAMPLE, &first);
    constexpr std::int16_t frames[] = {-32768, 32767, 258, -259, -7, 31, 0, 0, 0, 0, 0, 0, -3, 4, 99, 301, 12, -21};
    FIFFTag tag;
    tag.kind = FIFF_DATA_BUFFER;
    tag.type = FIFFT_SHORT;
    tag.next = FIFFV_NEXT_SEQ;
    tag.resize(6 * sizeof(std::int16_t));
    std::memcpy(tag.data(), frames, tag.size());
    out->write_tag(tag);
    out->write_int(FIFF_DATA_SKIP, &skip);
    std::memcpy(tag.data(), frames + 12, tag.size());
    out->write_tag(tag);
    out->finish_writing_raw();

    auto raw = read_raw_fif(path);
    MNE_VERIFY(raw);
    MNE_COMPARE(raw->first_samp, first);
    MNE_COMPARE(raw->last_samp, first + 8);
    MatrixXd data, times;
    MNE_VERIFY(raw->read_raw_segment(data, times));
    MNE_COMPARE(data.rows(), 2);
    MNE_COMPARE(data.cols(), 9);
    MNE_COMPARE(times.rows(), 1);
    MNE_COMPARE(times.cols(), 9);
    const double scale0 = static_cast<double>(2.7f) * 1e-6f;
    const double scale1 = 0.5 * 4e-6f;
    for (int s = 0; s < 9; ++s) {
        MNE_COMPARE(data(0, s), frames[2 * s] * scale0);
        MNE_COMPARE(data(1, s), frames[2 * s + 1] * scale1);
        MNE_COMPARE(times(0, s), (first + s) / 1024.0);
    }

    RowVectorXi pick(1);
    pick[0] = 1;
    MatrixXd selected, selectedTimes;
    MNE_VERIFY(raw->read_raw_segment(selected, selectedTimes, first + 1, first + 6, pick, true));
    MNE_COMPARE(selected, data.block(1, 1, 1, 6));
    MNE_COMPARE(selectedTimes, times.middleCols(1, 6));
    MNE_VERIFY(raw->read_raw_segment(selected, selectedTimes, first + 4, first + 4));
    MNE_COMPARE(selected, data.middleCols(4, 1));
    MNE_COMPARE(selectedTimes(0, 0), (first + 4) / 1024.0);

    // Compensate x by subtracting y/4, then remove the two-channel mean. The operators do not commute.
    raw->comp.kind = 1;
    raw->comp.data.data.resize(2, 2);
    raw->comp.data.data << 1, -0.25, 0, 1;
    raw->proj.resize(2, 2);
    raw->proj << 0.5, -0.5, -0.5, 0.5;
    MatrixXd projected;
    MNE_VERIFY(raw->read_raw_segment(projected, times));
    MNE_COMPARE(projected.rows(), 2);
    MNE_COMPARE(projected.cols(), 9);
    for (int s = 0; s < 9; ++s) {
        const double expected = (data(0, s) - 1.25 * data(1, s)) / 2;
        MNE_COMPARE(projected(0, s), expected);
        MNE_COMPARE(projected(1, s), -expected);
    }
    SparseMatrix<double> mult;
    MNE_VERIFY(raw->read_raw_segment(selected, selectedTimes, mult, first + 7, first + 7, pick, true));
    MNE_COMPARE(selected, projected.block(1, 7, 1, 1));
    MNE_COMPARE(selectedTimes(0, 0), (first + 7) / 1024.0);
    MNE_COMPARE(mult.rows(), 1);
    MNE_COMPARE(mult.cols(), 2);
    MNE_COMPARE(mult.coeff(0, 0), -0.5 * scale0);
    MNE_COMPARE(mult.coeff(0, 1), 0.625 * scale1);
}

//=============================================================================================================

void TestFiffStreamPython::writesPhysicalRaw()
{
    // Calibrated volts, with channels written in reverse order. Preserving range must not scale the data twice.
    MatrixXi picks(1, 2);
    picks << 1, 0;
    MatrixXd volts(2, 3);
    volts << 2e-6, -4e-6, 8e-6, -2.7e-6, 5.4e-6, 0;
    for (bool reset : {false, true}) {
        const auto path = m_dir.file_path(reset ? "reset_raw.fif" : "preserved_raw.fif");
        RowVectorXd cals;
        auto out = FIFFStream::start_writing_raw(path, raw_info(), cals, picks, reset);
        MNE_VERIFY(out);
        MNE_VERIFY(!out->write_raw_buffer(volts.topRows(1), cals));
        MNE_VERIFY(out->write_raw_buffer(volts, cals));
        out->finish_writing_raw();
        const auto raw = read_raw_fif(path);
        MNE_VERIFY(raw);
        MNE_COMPARE(raw->info.chs.size(), 2);
        MNE_COMPARE(raw->info.chs[0].ch_name, std::string("EEG 002"));
        MNE_COMPARE(raw->info.chs[0].range, reset ? 1.0f : 0.5f);
        MNE_COMPARE(raw->info.chs[1].range, reset ? 1.0f : 2.7f);
        MatrixXd data, times;
        MNE_VERIFY(raw->read_raw_segment(data, times));
        MNE_COMPARE(data.rows(), 2);
        MNE_COMPARE(data.cols(), 3);
        MNE_VERIFY((data - volts).cwiseAbs().maxCoeff() < 5e-13);
    }
}

//=============================================================================================================

void TestFiffStreamPython::rejectsDamagedRaw()
{
    const auto path = m_dir.file_path("damaged_raw.fif");
    const auto check = [&path](auto write) {
        RowVectorXd cals;
        auto out = FIFFStream::start_writing_raw(path, raw_info(), cals);
        MNE_VERIFY(out);
        write(*out);
        out->finish_writing_raw();
        const auto result = read_raw_fif(path);
        MNE_VERIFY(!result);
        MNE_COMPARE(result.error().code, ErrorCode::Format);
    };
    const float samples[] = {1, 2, 3, 4};
    check([&](FIFFStream& out) { out.write_float(FIFF_DATA_BUFFER, samples, 3); }); // incomplete second frame
    check([&](FIFFStream& out) {
        constexpr int skip = 1 << 30; // two samples per buffer: first sample would exceed int32
        out.write_int(FIFF_DATA_SKIP, &skip);
        out.write_float(FIFF_DATA_BUFFER, samples, 4);
    });
    check([&](FIFFStream& out) {
        constexpr int skip = -1;
        out.write_float(FIFF_DATA_BUFFER, samples, 4);
        out.write_int(FIFF_DATA_SKIP, &skip);
        out.write_float(FIFF_DATA_BUFFER, samples, 4);
    });
    check([&](FIFFStream& out) {
        FIFFTag truncated;
        truncated.kind = FIFF_FIRST_SAMPLE;
        truncated.type = FIFFT_INT;
        truncated.next = FIFFV_NEXT_SEQ;
        truncated.resize(2);
        out.write_tag(truncated);
        out.write_float(FIFF_DATA_BUFFER, samples, 4);
    });
    check([&](FIFFStream& out) {
        out.write_float(FIFF_DATA_SKIP, samples);
        out.write_float(FIFF_DATA_BUFFER, samples, 4);
    });
    check([&](FIFFStream& out) {
        out.write_float(FIFF_DATA_BUFFER, samples, 4);
        out.write_float(FIFF_DATA_SKIP, samples);
        out.write_float(FIFF_DATA_BUFFER, samples, 4);
    });

    // The last sample may still be INT32_MAX. The stream can change between indexing and a lazy read.
    RowVectorXd cals;
    auto out = FIFFStream::start_writing_raw(path, raw_info(), cals);
    MNE_VERIFY(out);
    constexpr int first = std::numeric_limits<std::int32_t>::max() - 1;
    out->write_int(FIFF_FIRST_SAMPLE, &first);
    const auto pos = out->write_float(FIFF_DATA_BUFFER, samples, 4);
    out->finish_writing_raw();
    const auto raw = read_raw_fif(path);
    MNE_VERIFY(raw);
    MNE_COMPARE(raw->last_samp, first + 1);
    MatrixXd data, times;
    MNE_VERIFY(raw->read_raw_segment(data, times));
    MNE_COMPARE(times(0, 1) - times(0, 0), 1.0 / 1024.0);
    std::filesystem::resize_file(path, pos + 16 + sizeof(samples) - 1);
    MNE_VERIFY(!raw->read_raw_segment(data, times));
}

//=============================================================================================================

void TestFiffStreamPython::printsDirectoryTree()
{
    // mne-python fiff_open on test_fwd_ctf_comp_python/data/ctf_grade0_raw.fif: blocks depth-first (its root 0 is
    // MNE-CPP's FIFFB_ROOT), with a run of 36 FIFF_CH_INFO (203) tags in the meas info block.
    FIFFStream stream(mne::path_from_utf8(std::string(MNE_CTF_COMP_DATA_DIR "/ctf_grade0_raw.fif")));
    MNE_VERIFY(stream.open());

    std::ostringstream out;
    stream.dirtree()->print(out);
    const std::string text = out.str();

    // Every line is whole: a block with its id, one run of equal tag kinds, or a closing brace (MNE-C fiff_dir_tree)
    const std::regex blockLine(R"(^( *)(\d+) = (.+?) +\{ (\t\d+\.\d+ 0x[0-9a-f]+ -?\d+ -?\d+ )?$)");
    const std::regex tagLine(R"(^( *)(\d+) = (.+?) *( \[(\d+)\])?$)");
    const std::vector<int> blocks{FIFFB_ROOT, 100, 101, 109, 107, 106, 370, 371, 357, 371, 357, 371, 357, 371, 357, 371, 357, 102};
    std::vector<int> printedBlocks;
    int printedTags = 0;
    int depth = 0;
    const std::vector<std::string> lines = mne::split(text, '\n', true);
    for (const std::string& line : lines) {
        std::smatch block;
        std::smatch tag;
        if (std::regex_match(line, block, blockLine)) {
            MNE_COMPARE(block[1].length(), 5 * depth++);
            MNE_COMPARE(block[3].str(), FIFFExplain::block(std::stoi(block[2].str())));
            printedBlocks.push_back(std::stoi(block[2].str()));
        } else if (std::regex_match(line, tag, tagLine)) {
            MNE_COMPARE(tag[1].length(), 5 * (depth - 1) + 2);
            MNE_COMPARE(tag[3].str(), FIFFExplain::tag(std::stoi(tag[2].str())));
            ++printedTags;
        } else {
            MNE_COMPARE(line, std::string(static_cast<std::size_t>(5 * --depth), ' ') + '}');
        }
    }
    MNE_COMPARE(depth, 0);
    MNE_COMPARE(printedBlocks, blocks);
    const std::regex channelRun(R"(^ +203 = channel +\[36\]$)");
    MNE_VERIFY(std::ranges::count_if(lines, [&channelRun](const std::string& line) { return std::regex_match(line, channelRun); }) == 1);
    // One line per run of equal tag kinds: mne-python's tree has 50; the root's FIFF_FILE_ID entry is its id here.
    MNE_COMPARE(printedTags, 49);

    MNE_COMPARE(FIFFExplain::tag(FIFF_CH_INFO), std::string("channel"));
    MNE_COMPARE(FIFFExplain::block(FIFFB_XFIT_AUX), std::string("xfit aux"));
    MNE_COMPARE(FIFFExplain::tag(FIFF_CH_POS), std::string("channel pos"));
    MNE_COMPARE(FIFFExplain::tag(-5), std::string());
    MNE_COMPARE(FIFFExplain::unit(FIFF_UNIT_T), std::string("T"));
    MNE_COMPARE(FIFFExplain::unit(FIFF_UNIT_T_M), std::string("T/m"));
    MNE_COMPARE(FIFFExplain::unit(FIFF_UNIT_NONE), std::string());
    MNE_COMPARE(FIFFExplain::unitMultiplier(FIFF_UNITM_F), std::string("f"));
    MNE_COMPARE(FIFFExplain::channelKind(FIFFV_EEG_CH), std::string("EEG"));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

void TestFiffStreamPython::refusesUnwritablePath()
{
    const mne::TemporaryDirectory dir{"test_fiff_stream_python"};
    const std::string path = mne::utf8_from_path(dir.file_path(std::string("no/such/dir/out.fif")));
    Info info;
    ChannelInfo ch;
    ch.ch_name = "EEG 001";
    ch.kind = FIFFV_EEG_CH;
    info.chs.push_back(ch);
    info.ch_names.push_back(ch.ch_name);
    info.nchan = 1;
    info.sfreq = 100.0f;
    RowVectorXd cals;
    MNE_VERIFY(!FIFFStream::start_writing_raw(path, info, cals));
    MNE_VERIFY(!write_trans(path, mne::Transform()));
    MNE_VERIFY(!write_dig(path, DigPointSet()));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(path)));

    // The channel list, not the nchan field (-1 when never set), decides what is written.
    // Without a source file, digitizer points, acquisition parameters and the CTF head transform come from info
    // (mne.io.read_raw_fif reads the same three points, both strings and the 4 mm CTF shift).
    info.nchan = -1;
    for (int k = 0; k < 3; ++k) {
        DigPoint point;
        point.kind = FIFFV_POINT_CARDINAL;
        point.ident = k + 1;
        point.coord_frame = FIFFV_COORD_HEAD;
        point.r[0] = 0.01f * (k + 1);
        point.r[1] = point.r[2] = 0.0f;
        info.dig.push_back(point);
    }
    info.acq_pars = "ACQch001 110113";
    info.acq_stim = "STIM 1";
    Matrix4f ctf = Matrix4f::Identity();
    ctf(0, 3) = 0.004f;
    info.ctf_head_t = mne::Transform(FIFFV_MNE_COORD_CTF_HEAD, FIFFV_COORD_HEAD, ctf);
    const std::filesystem::path written = dir.file_path(std::string("one_channel_raw.fif"));
    auto stream = FIFFStream::start_writing_raw(dir.file_path(std::string("one_channel_raw.fif")), info, cals);
    MNE_VERIFY(stream);
    MNE_COMPARE(cals.size(), Eigen::Index(1));
    stream->write_raw_buffer(MatrixXd::Constant(1, 10, 2e-6), cals);
    stream->finish_writing_raw();
    Raw raw1 = read_raw_fif(written).value();
    MNE_COMPARE(raw1.info.nchan, 1);
    MNE_COMPARE(raw1.last_samp, 9);
    MNE_COMPARE(raw1.info.dig.size(), 3);
    MNE_COMPARE(raw1.info.dig[2].ident, 3);
    MNE_COMPARE(raw1.info.dig[2].r[0], 0.03f);
    MNE_COMPARE(raw1.info.acq_pars, info.acq_pars);
    MNE_COMPARE(raw1.info.acq_stim, info.acq_stim);
    MNE_COMPARE(raw1.info.ctf_head_t.trans, ctf);

    // A source file that has gone away only loses the blocks copied from it, not the measurement info.
    info.filename = utf8_from_path(dir.file_path(std::string("deleted_raw.fif")));
    const std::filesystem::path orphan = dir.file_path(std::string("orphan_raw.fif"));
    auto orphanStream = FIFFStream::start_writing_raw(dir.file_path(std::string("orphan_raw.fif")), info, cals);
    MNE_VERIFY(orphanStream);
    orphanStream->write_raw_buffer(MatrixXd::Constant(1, 10, 2e-6), cals);
    orphanStream->finish_writing_raw();
    Raw raw2 = read_raw_fif(orphan).value();
    MNE_COMPARE(raw2.info.nchan, 1);
    MNE_COMPARE(raw2.last_samp, 9);
    MNE_COMPARE(raw2.info.dig.size(), 3);
}

//=============================================================================================================

void TestFiffStreamPython::writesAnnotationsAndDevice()
{
    // mne.io.read_raw_fif reads this file with device_info {type: synthetic, model: Oddball 8, serial: seed=3} and
    // annotations onset [1.5, 2.25, 3.0], duration [0.0, 0.5, 0.25], description
    // ['Stimulus 1', 'a:b', ''], ch_names [(), ('EEG 001',), ()], meas_date 2026-11-03 10:00:00.250000 UTC.
    const mne::TemporaryDirectory dir{"test_fiff_stream_python"};
    MNE_VERIFY(dir.is_valid());
    Info info;
    ChannelInfo ch;
    ch.ch_name = "EEG 001";
    ch.kind = FIFFV_EEG_CH;
    ch.unit = FIFF_UNIT_V;
    ch.cal = 1.0f;
    ch.range = 1.0f;
    info.chs.push_back(ch);
    info.ch_names.push_back(ch.ch_name);
    info.nchan = 1;
    info.sfreq = 100.0f;
    info.linefreq = 50.0f;
    info.meas_date[0] = 1793700000;
    info.meas_date[1] = 250000;
    info.device_info.type = "synthetic";
    info.device_info.model = "Oddball 8";
    info.device_info.serial = "seed=3";

    Annotations annotations;
    annotations.append(1.5, 0.0, "Stimulus 1");
    annotations.append(2.25, 0.5, "a:b", {"EEG 001"});
    annotations.append(3.0, 0.25, "");

    const std::string path = mne::utf8_from_path(dir.file_path(std::string("annotated_raw.fif")));
    RowVectorXd cals;
    auto stream = FIFFStream::start_writing_raw(path, info, cals);
    MNE_VERIFY(stream);
    stream->write_raw_buffer(MatrixXd::Constant(1, 400, 1e-6), cals);
    stream->end_block(FIFFB_RAW_DATA);
    stream->write_annotations(annotations, info.meas_date);
    stream->end_block(FIFFB_MEAS);
    stream->end_file();
    stream->close();

    Raw raw = read_raw_fif(path).value();
    MNE_COMPARE(raw.info.device_info.type, info.device_info.type);
    MNE_COMPARE(raw.info.device_info.model, info.device_info.model);
    MNE_COMPARE(raw.info.device_info.serial, info.device_info.serial);
    MNE_VERIFY(raw.info.device_info.site.empty());
    MNE_COMPARE(raw.info.meas_date[1], 250000);

    FIFFStream reader(mne::path_from_utf8(path));
    MNE_VERIFY(reader.open());
    Annotations back;
    fiff_int_t origTime[2] = {0, 0};
    MNE_VERIFY(reader.read_annotations(reader.dirtree(), back, origTime));
    MNE_COMPARE(origTime[0], info.meas_date[0]);
    MNE_COMPARE(origTime[1], info.meas_date[1]);
    MNE_COMPARE(back.size(), std::size_t{3});
    MNE_COMPARE(back[0].description, std::string("Stimulus 1"));
    MNE_COMPARE(back[1].description, std::string("a:b"));
    MNE_VERIFY(back[2].description.empty());
    MNE_COMPARE(back[1].onset, 2.25);
    MNE_COMPARE(back[1].duration, 0.5);
    MNE_VERIFY(back[0].ch_names.empty());
    MNE_COMPARE(back[1].ch_names, std::vector<std::string>{"EEG 001"});

    // Without devices and orig_time nothing of either is written.
    info.device_info = DeviceInfo();
    FIFFStream plain(std::make_unique<mne::MemoryByteStream>());
    MNE_COMPARE(plain.write_device_info(info.device_info), fiff_long_t(-1));
    MNE_COMPARE(plain.byte_stream().size(), std::uint64_t(0));

    // Writers of native samples declare their packing. An unknown line frequency is not written (mne-python's
    // info["line_freq"] stays None instead of reading -1).
    info.linefreq = -1.0f;
    const std::filesystem::path packedFile = dir.file_path(std::string("packed_raw.fif"));
    auto packed = FIFFStream::start_writing_raw(dir.file_path(std::string("packed_raw.fif")), info, cals, defaultMatrixXi, false,
                                                FIFFT_DAU_PACK16);
    MNE_VERIFY(packed);
    packed->finish_writing_raw();
    FIFFStream packedReader(packedFile);
    MNE_VERIFY(packedReader.open());
    const std::optional<FIFFTag> pack = packedReader.dirtree()->dir_tree_find(FIFFB_MEAS_INFO).front()->find_tag(packedReader, FIFF_DATA_PACK);
    MNE_VERIFY(pack);
    MNE_COMPARE(*pack->to_int(), FIFFT_DAU_PACK16);
    const std::optional<FIFFTag> lineFreq = packedReader.dirtree()->dir_tree_find(FIFFB_MEAS_INFO).front()->find_tag(packedReader, FIFF_LINE_FREQ);
    MNE_VERIFY(!lineFreq);
}

//=============================================================================================================

MNE_TEST_MAIN(TestFiffStreamPython, MNE_TEST_DATA(sparseMatrices), MNE_TEST(intMatrix), MNE_TEST(namedMatrix), MNE_TEST(compensationCalibration), MNE_TEST(matrixAcrossChunks), MNE_TEST(projectors), MNE_TEST(coordTrans), MNE_TEST(copiesProcessingHistory), MNE_TEST(attachesEnvironment), MNE_TEST(readsFloatCovariance), MNE_TEST(readsMeasInfo), MNE_TEST(readsDamagedMeasInfo), MNE_TEST(readsTagTypes), MNE_TEST(tagByteOrder), MNE_TEST(readsSignedShortRaw), MNE_TEST(writesPhysicalRaw), MNE_TEST(rejectsDamagedRaw), MNE_TEST(printsDirectoryTree), MNE_TEST(refusesUnwritablePath), MNE_TEST(writesAnnotationsAndDevice))
