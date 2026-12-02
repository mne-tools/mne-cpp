//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2010-2026 MNE-CPP Authors
 *
 * @file     test_mne_extended.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @brief    Comprehensive tests for the MNE-C classes of mne_fwd and mne_inv and the data model of mne_core: FwdNamedMatrix, EpochData,
 *        Epochs, ForwardClusterInfo, SourceSpaces, Forward.
 */
#include <QTest>
#include <memory>
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryFile>
#include <QTemporaryDir>

#include <mne/base/log.h>
#include "../common/fiff_edit.h"
#include "../common/scoped_log_capture.h"
#include <mne/fwd/forward.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/fwd/source_space/source_space_hemisphere.h>
#include <mne/fwd/forward_cluster_info.h>
#include <mne/core/epochs.h>
#include <mne/fwd/fwd_named_matrix.h>
#include <mne/fs/label.h>
#include <mne/io/io.h>

#include <filesystem>

using namespace mne;
using namespace Eigen;

namespace
{

// Edge length of the test tetrahedron (m)
constexpr float kEdge = 0.01f;

// A closed tetrahedron with the corners O, A = (a,0,0), B = (0,a,0), C = (0,0,a) as a source space with every
// vertex in use; the triangles are oriented outwards.
SourceSpaceHemisphere tetrahedron(int id)
{
    SourceSpaceHemisphere h;
    h.type = FIFFV_MNE_SPACE_SURFACE;
    h.id = id;
    h.coord_frame = FIFFV_COORD_MRI;
    h.np = 4;
    h.rr.resize(4, 3);
    h.rr << 0, 0, 0, kEdge, 0, 0, 0, kEdge, 0, 0, 0, kEdge;
    h.nn = h.rr.rowwise() - h.rr.colwise().mean();
    h.nn.rowwise().normalize();
    h.ntri = 4;
    h.itris.resize(4, 3);
    h.itris << 0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3;
    h.nuse = 4;
    h.inuse = VectorXi::Ones(4);
    h.vertno = VectorXi::LinSpaced(4, 0, 3);
    return h;
}

// Writes the hemispheres as a source space file
std::filesystem::path writeSourceSpaces(const QTemporaryDir& dir, const QString& name, const std::vector<SourceSpaceHemisphere>& hemis)
{
    SourceSpaces spaces;
    for (const SourceSpaceHemisphere& h : hemis) {
        spaces.append(h);
    }
    const std::filesystem::path path = dir.filePath(name).toStdU16String();
    return spaces.write(path) ? path : std::filesystem::path();
}

// Writes a FIFFB_MNE block with one named 2 x 3 matrix; negative counts and empty name lists are left out
std::filesystem::path writeNamedMatrix(const QTemporaryDir& dir, const QString& name, int nrow, int ncol, const StringList& rows, const StringList& cols)
{
    std::filesystem::path path = dir.filePath(name).toStdU16String();
    auto stream = FiffStream::start_file(path);
    if (!stream) {
        return {};
    }
    stream->start_block(FIFFB_MNE);
    stream->start_block(FIFFB_MNE_NAMED_MATRIX);
    if (nrow >= 0) {
        stream->write_int(FIFF_MNE_NROW, &nrow);
    }
    if (ncol >= 0) {
        stream->write_int(FIFF_MNE_NCOL, &ncol);
    }
    if (!rows.empty()) {
        stream->write_name_list(FIFF_MNE_ROW_NAMES, rows);
    }
    if (!cols.empty()) {
        stream->write_name_list(FIFF_MNE_COL_NAMES, cols);
    }
    stream->write_float_matrix(FIFF_MNE_FORWARD_SOLUTION, (MatrixXf(2, 3) << 1, 2, 3, 4, 5, 6).finished());
    stream->end_block(FIFFB_MNE_NAMED_MATRIX);
    stream->end_block(FIFFB_MNE);
    stream->end_file();
    return path;
}

// Reads the named matrix from the FIFFB_MNE block or, with fromBlock, from the named-matrix block itself
std::unique_ptr<FwdNamedMatrix> readNamedMatrix(const std::filesystem::path& path, bool fromBlock, int kind = FIFF_MNE_FORWARD_SOLUTION)
{
    FiffStream stream(path);
    if (!stream.open()) {
        return nullptr;
    }
    const auto nodes = stream.dirtree()->dir_tree_find(fromBlock ? FIFFB_MNE_NAMED_MATRIX : FIFFB_MNE);
    return nodes.empty() ? nullptr : FwdNamedMatrix::read(stream, nodes[0], kind);
}

} // namespace

class TestMneExtended : public QObject
{
    Q_OBJECT

private:
    QString dataPath() const
    {
        return QCoreApplication::applicationDirPath() +
            "/../resources/data/mne-cpp-test-data/";
    }

private slots:
    //=========================================================================
    // FwdNamedMatrix
    //=========================================================================
    void mneNamedMatrix_defaultCtor()
    {
        FwdNamedMatrix m;
        QCOMPARE(m.nrow(), 0);
        QCOMPARE(m.ncol(), 0);
        QVERIFY(m.rowlist.empty());
        QVERIFY(m.collist.empty());
        QCOMPARE(m.data.rows(), 0);
        QCOMPARE(m.data.cols(), 0);
    }

    void mneNamedMatrix_build()
    {
        StringList rows = {"r0", "r1"};
        StringList cols = {"c0", "c1", "c2"};
        MatrixXf data(2, 3);
        data << 1, 2, 3, 4, 5, 6;

        auto mat = FwdNamedMatrix::build(rows, cols, data);
        QVERIFY(mat != nullptr);
        QCOMPARE(mat->nrow(), 2);
        QCOMPARE(mat->ncol(), 3);
        QCOMPARE(mat->rowlist.size(), 2);
        QCOMPARE(mat->collist.size(), 3);
        QVERIFY(mat->data.isApprox(data));
    }

    void mneNamedMatrix_copyConstruct()
    {
        StringList rows = {"r0", "r1"};
        StringList cols = {"c0", "c1"};
        MatrixXf data(2, 2);
        data << 1, 2, 3, 4;

        auto orig = FwdNamedMatrix::build(rows, cols, data);
        FwdNamedMatrix copy(*orig);

        QCOMPARE(copy.nrow(), orig->nrow());
        QCOMPARE(copy.ncol(), orig->ncol());
        QCOMPARE(copy.rowlist, orig->rowlist);
        QCOMPARE(copy.collist, orig->collist);
        QVERIFY(copy.data.isApprox(orig->data));
    }

    void mneNamedMatrix_pickRowsAndCols()
    {
        StringList rows = {"r0", "r1", "r2"};
        StringList cols = {"c0", "c1", "c2", "c3"};
        MatrixXf data(3, 4);
        data << 1, 2, 3, 4,
            5, 6, 7, 8,
            9, 10, 11, 12;

        auto mat = FwdNamedMatrix::build(rows, cols, data);

        // Pick row "r1" and cols "c1", "c3"
        StringList pickRows = {"r1"};
        StringList pickCols = {"c1", "c3"};
        auto sub = mat->pick(pickRows, pickCols);
        QVERIFY(sub != nullptr);
        QCOMPARE(sub->nrow(), 1);
        QCOMPARE(sub->ncol(), 2);
        QCOMPARE(sub->rowlist.size(), 1);
        QCOMPARE(sub->rowlist[0], QString("r1"));
        // row "r1" = [5,6,7,8], cols c1=6, c3=8
        QCOMPARE(sub->data(0, 0), 6.0f);
        QCOMPARE(sub->data(0, 1), 8.0f);
    }

    void mneNamedMatrix_pickAllRows()
    {
        StringList rows = {"r0", "r1"};
        StringList cols = {"c0", "c1"};
        MatrixXf data(2, 2);
        data << 1, 2, 3, 4;

        auto mat = FwdNamedMatrix::build(rows, cols, data);

        // Empty pick list = keep all
        StringList emptyPick;
        StringList pickCols = {"c0"};
        auto sub = mat->pick(emptyPick, pickCols);
        QVERIFY(sub != nullptr);
        QCOMPARE(sub->nrow(), 2);
        QCOMPARE(sub->ncol(), 1);
    }

    void mneNamedMatrix_pickInvalidName()
    {
        StringList rows = {"r0"};
        StringList cols = {"c0"};
        MatrixXf data(1, 1);
        data << 42;

        auto mat = FwdNamedMatrix::build(rows, cols, data);
        StringList pickRows = {"nonexistent"};
        auto sub = mat->pick(pickRows, {});
        // Should return nullptr when name not found
        QVERIFY(sub == nullptr);
    }

    //=========================================================================
    // EpochData
    //=========================================================================
    void epochData_defaultCtor()
    {
        EpochData e;
        QCOMPARE(e.data.rows(), 0);
        QCOMPARE(e.data.cols(), 0);
        QCOMPARE(e.event, -1);
        QCOMPARE(e.tmin, -1.0);
        QCOMPARE(e.tmax, -1.0);
        QCOMPARE(e.bReject, false);
    }

    void epochData_copyCtor()
    {
        EpochData e;
        e.data = MatrixXd::Random(3, 100);
        e.event = 1;
        e.tmin = -0.2f;
        e.tmax = 0.5f;
        e.bReject = true;

        EpochData copy(e);
        QVERIFY(copy == e);
        QVERIFY(copy.data.isApprox(e.data));
        QCOMPARE(copy.bReject, true);
    }

    void epochData_applyBaseline()
    {
        EpochData e;
        // 2 channels, 10 time points
        e.data = MatrixXd::Ones(2, 10) * 5.0;
        e.tmin = 0.0f;
        e.tmax = 0.9f;

        // baseline from 0s to 0.4s => samples 0..4
        QPair<float, float> baseline(0.0f, 0.4f);
        e.applyBaselineCorrection(baseline);

        // After baseline correction, mean of baseline segment should be subtracted
        // Original was all 5s, mean is 5, so result should be ~0
        for (int ch = 0; ch < 2; ++ch) {
            for (int s = 0; s < 10; ++s) {
                QVERIFY(qAbs(e.data(ch, s)) < 1e-10);
            }
        }
    }

    void epochData_pickChannels()
    {
        EpochData e;
        e.data = MatrixXd::Random(5, 20);
        e.event = 2;
        e.tmin = -0.1f;
        e.tmax = 0.3f;

        RowVectorXi sel(2);
        sel << 1, 3;
        e.pick_channels(sel);

        QCOMPARE(e.data.rows(), (Eigen::Index)2);
        QCOMPARE(e.data.cols(), (Eigen::Index)20);
    }

    void epochData_equality()
    {
        EpochData a, b;
        a.data = MatrixXd::Ones(2, 5);
        a.event = 1;
        a.tmin = 0.0f;
        a.tmax = 0.5f;
        a.bReject = false;

        b = a;           // shallow copy
        b.data = a.data; // same data
        QVERIFY(a == b);

        b.event = 2;
        QVERIFY(!(a == b));
    }

    //=========================================================================
    // Epochs
    //=========================================================================
    void epochDataList_defaultCtor()
    {
        Epochs list;
        QCOMPARE(list.size(), 0);
    }

    void epochDataList_applyBaselineCorrection()
    {
        Epochs list;
        for (int i = 0; i < 3; ++i) {
            auto ep = std::make_shared<EpochData>();
            ep->data = MatrixXd::Ones(2, 10) * (i + 1.0);
            ep->tmin = 0.0f;
            ep->tmax = 0.9f;
            ep->event = 1;
            ep->bReject = false;
            list.push_back(ep);
        }

        QPair<float, float> baseline(0.0f, 0.4f);
        list.applyBaselineCorrection(baseline);

        // All epochs should now be zero-mean in baseline window
        for (const auto& ep : list) {
            for (int ch = 0; ch < ep->data.rows(); ++ch) {
                for (int s = 0; s < ep->data.cols(); ++s) {
                    QVERIFY(qAbs(ep->data(ch, s)) < 1e-10);
                }
            }
        }
    }

    void epochDataList_dropRejected()
    {
        Epochs list;
        for (int i = 0; i < 5; ++i) {
            auto ep = std::make_shared<EpochData>();
            ep->data = MatrixXd::Random(2, 10);
            ep->event = 1;
            ep->tmin = 0.0f;
            ep->tmax = 0.5f;
            ep->bReject = (i % 2 == 0); // reject even indices
            list.push_back(ep);
        }

        QCOMPARE(list.size(), 5);
        list.dropRejected();
        QCOMPARE(list.size(), 2); // indices 1 and 3 survive
    }

    void epochDataList_pickChannels()
    {
        Epochs list;
        for (int i = 0; i < 3; ++i) {
            auto ep = std::make_shared<EpochData>();
            ep->data = MatrixXd::Random(5, 10);
            ep->event = 1;
            ep->tmin = 0.0f;
            ep->tmax = 0.5f;
            ep->bReject = false;
            list.push_back(ep);
        }

        RowVectorXi sel(2);
        sel << 0, 4;
        list.pick_channels(sel);

        for (const auto& ep : list) {
            QCOMPARE(ep->data.rows(), (Eigen::Index)2);
        }
    }

    void epochDataList_checkForArtifact()
    {
        // Create a synthetic Info with one MEG channel
        Info info;
        ChannelInfo ch;
        ch.ch_name = "MEG 0001";
        ch.kind = FIFFV_MEG_CH;
        ch.chpos.coil_type = FIFFV_COIL_VV_MAG_T3;
        ch.unit = FIFF_UNIT_T;
        info.chs.push_back(ch);
        info.ch_names.push_back("MEG 0001");
        info.nchan = 1;

        // Data well within threshold (peak-to-peak = 0 since all values the same)
        MatrixXd dataOk = MatrixXd::Ones(1, 100) * 1e-13;
        std::map<std::string, double> mapReject;
        mapReject["mag"] = 5e-12;

        bool hasArtifact = Epochs::checkForArtifact(dataOk, info, mapReject);
        QCOMPARE(hasArtifact, false);

        // Data exceeding threshold (peak-to-peak = 2e-10 >> 5e-12)
        MatrixXd dataBad = MatrixXd::Zero(1, 100);
        dataBad(0, 0) = -1e-10;
        dataBad(0, 99) = 1e-10;
        hasArtifact = Epochs::checkForArtifact(dataBad, info, mapReject);
        QCOMPARE(hasArtifact, true);

        // A limit for gradiometers only leaves the magnetometer unchecked, like mne.Epochs(reject=dict(grad=...))
        ScopedLogCapture capture;
        QCOMPARE(Epochs::checkForArtifact(dataBad, info, {{"grad", 5e-12}}), false);
        QVERIFY2(capture.contains(mne::Log::Level::Warning, "No channels found"), capture.dump().c_str());
    }

    void epochDataList_average()
    {
        // Create synthetic epochs and average
        Info info;
        ChannelInfo ch;
        ch.ch_name = "MEG 0001";
        ch.kind = FIFFV_MEG_CH;
        ch.chpos.coil_type = FIFFV_COIL_VV_MAG_T3;
        ch.unit = FIFF_UNIT_T;
        info.chs.push_back(ch);
        info.ch_names.push_back("MEG 0001");
        info.nchan = 1;
        info.sfreq = 100.0;

        Epochs list;
        for (int i = 0; i < 4; ++i) {
            auto ep = std::make_shared<EpochData>();
            ep->data = MatrixXd::Ones(1, 50) * (i + 1.0);
            ep->event = 1;
            ep->tmin = 0.0f;
            ep->tmax = 0.49f;
            ep->bReject = false;
            list.push_back(ep);
        }

        Evoked avg = list.average(info, 0, 49);
        // Average of 1,2,3,4 = 2.5
        QCOMPARE(avg.data.rows(), (Eigen::Index)1);
        QCOMPARE(avg.data.cols(), (Eigen::Index)50);
        QVERIFY(qAbs(avg.data(0, 0) - 2.5) < 1e-10);
    }

    //=========================================================================
    // ForwardClusterInfo
    //=========================================================================
    void clusterInfo_defaultAndEmpty()
    {
        ForwardClusterInfo ci;
        QVERIFY(ci.empty());
        QCOMPARE(ci.numClust(), 0);
    }

    void clusterInfo_addAndClear()
    {
        ForwardClusterInfo ci;
        ci.clusterLabelNames.push_back("label1");
        ci.clusterLabelIds.push_back(1);
        ci.centroidVertno.push_back(42);
        ci.centroidSource_rr.push_back(Vector3f(0.1f, 0.2f, 0.3f));
        VectorXi verts(3);
        verts << 10, 20, 30;
        ci.clusterVertnos.push_back(verts);
        MatrixX3f rr(3, 3);
        rr.setRandom();
        ci.clusterSource_rr.push_back(rr);
        VectorXd dist(3);
        dist << 0.01, 0.02, 0.03;
        ci.clusterDistances.push_back(dist);

        QVERIFY(!ci.empty());
        QCOMPARE(ci.numClust(), 1);

        ci.clear();
        QVERIFY(ci.empty());
        QCOMPARE(ci.numClust(), 0);
    }

    void clusterInfo_equality()
    {
        ForwardClusterInfo a, b;

        // Add matching data
        a.clusterLabelNames.push_back("L1");
        a.clusterLabelIds.push_back(1);
        a.centroidVertno.push_back(10);
        a.centroidSource_rr.push_back(Vector3f(1.0f, 2.0f, 3.0f));
        VectorXi verts(2);
        verts << 10, 20;
        a.clusterVertnos.push_back(verts);
        MatrixX3f rr(2, 3);
        rr << 1, 2, 3, 4, 5, 6;
        a.clusterSource_rr.push_back(rr);
        VectorXd dist(2);
        dist << 0.1, 0.2;
        a.clusterDistances.push_back(dist);

        b = a;
        QVERIFY(a == b);
    }

    void clusterInfo_writeToFile()
    {
        ForwardClusterInfo ci;
        ci.clusterLabelNames.push_back("TestLabel");
        ci.clusterLabelIds.push_back(42);
        ci.centroidVertno.push_back(7);
        ci.centroidSource_rr.push_back(Vector3f(0.01f, 0.02f, 0.03f));
        VectorXi verts(2);
        verts << 7, 8;
        ci.clusterVertnos.push_back(verts);
        MatrixX3f rr(2, 3);
        rr << 0.01f, 0.02f, 0.03f, 0.04f, 0.05f, 0.06f;
        ci.clusterSource_rr.push_back(rr);
        VectorXd dist(2);
        dist << 0.001, 0.002;
        ci.clusterDistances.push_back(dist);

        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        QString filePath = tmpDir.path() + "/cluster_info.txt";
        QVERIFY(ci.write(filePath.toStdU16String()));

        QFile f(filePath);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), QByteArray("MNE Cluster Info\n"
                                         "\nLabel : TestLabel\nLabel ID : 42\nCentroid Vertno : 7\n"
                                         "Centroid rr : 0.01, 0.02, 0.03\nVertnos :\n7, 8, \n"
                                         "Distances :\n0.001, 0.002, \nrr :\n0.01, 0.02, 0.03\n0.04, 0.05, 0.06\n\n"));
        QFile centroids(tmpDir.path() + "/centroids_cluster_info.txt");
        QVERIFY(centroids.open(QIODevice::ReadOnly));
        QCOMPARE(centroids.readAll(), QByteArray("7, "));

        QVERIFY(!ci.write((tmpDir.path() + "/missing/cluster_info.txt").toStdU16String()));
    }

    //=========================================================================
    // SourceSpaces
    //=========================================================================
    void sourceSpace_defaultCtor()
    {
        SourceSpaces ss;
        QVERIFY(ss.empty());
    }

    void sourceSpace_copyCtor()
    {
        SourceSpaces ss;
        SourceSpaces copy(ss);
        QVERIFY(copy.empty());
    }

    void sourceSpace_clear()
    {
        SourceSpaces ss;
        ss.clear();
        QVERIFY(ss.empty());
    }

    //=========================================================================
    // Forward
    //=========================================================================
    void forwardSolution_defaultCtor()
    {
        Forward fwd;
        QVERIFY(fwd.empty());
        // Note: isClustered() crashes on empty forward solution (accesses empty source space)
    }

    void forwardSolution_clear()
    {
        Forward fwd;
        fwd.clear();
        QVERIFY(fwd.empty());
    }

    void forwardSolution_tripletSelection()
    {
        Forward fwd;
        VectorXi sel(3);
        sel << 0, 1, 2;
        VectorXi tri = fwd.tripletSelection(sel);
        // Should produce [0,1,2, 3,4,5, 6,7,8]
        QCOMPARE(tri.size(), (Eigen::Index)9);
        QCOMPARE(tri(0), 0);
        QCOMPARE(tri(1), 1);
        QCOMPARE(tri(2), 2);
        QCOMPARE(tri(3), 3);
        QCOMPARE(tri(4), 4);
        QCOMPARE(tri(5), 5);
        QCOMPARE(tri(6), 6);
        QCOMPARE(tri(7), 7);
        QCOMPARE(tri(8), 8);
    }

    void forwardSolution_readFromFile()
    {
        QString fwdFile = dataPath() + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        if (!QFile::exists(fwdFile)) {
            QSKIP("Forward solution file not available");
        }

        QVERIFY(!Forward(fwdFile.toStdU16String()).empty());
    }

    //=========================================================================
    // FwdNamedMatrix::read
    //=========================================================================
    void mneNamedMatrix_readFromFile()
    {
        QTemporaryDir dir;
        const StringList rows{"MEG 0113", "MEG 0112"};
        const StringList cols{"s0", "s1", "s2"};
        const MatrixXf expected = (MatrixXf(2, 3) << 1, 2, 3, 4, 5, 6).finished();
        const auto valid = writeNamedMatrix(dir, "valid.fif", 2, 3, rows, cols);

        // From the parent block and from the named-matrix block itself: the matrix as written, with its names
        for (const bool fromBlock : {false, true}) {
            const auto mat = readNamedMatrix(valid, fromBlock);
            QVERIFY(mat);
            QVERIFY(mat->data == expected);
            QCOMPARE(mat->rowlist, rows);
            QCOMPARE(mat->collist, cols);
        }

        // Without dimension tags the dimensions come from the data; the name lists are optional
        const auto bare = readNamedMatrix(writeNamedMatrix(dir, "bare.fif", -1, -1, {}, {}), true);
        QVERIFY(bare);
        QCOMPARE(bare->nrow(), 2);
        QCOMPARE(bare->ncol(), 3);
        QVERIFY(bare->rowlist.empty() && bare->collist.empty());

        // A missing kind, and tags that contradict the data, are rejected
        ScopedLogCapture capture;
        QVERIFY(!readNamedMatrix(valid, true, FIFF_MNE_INVERSE_LEADS));
        QVERIFY(!readNamedMatrix(valid, false, FIFF_MNE_INVERSE_LEADS));
        QVERIFY(!readNamedMatrix(writeNamedMatrix(dir, "nrow.fif", 3, 3, {}, {}), true));
        QVERIFY(capture.contains(Log::Level::Critical, "FIFF_MNE_NROW tag (3) conflicts with matrix data (2)"));
        QVERIFY(!readNamedMatrix(writeNamedMatrix(dir, "ncol.fif", 2, 2, {}, {}), true));
        QVERIFY(capture.contains(Log::Level::Critical, "FIFF_MNE_NCOL tag (2) conflicts with matrix data (3)"));
        QVERIFY(!readNamedMatrix(writeNamedMatrix(dir, "rows.fif", 2, 3, {"MEG 0113"}, cols), true));
        QVERIFY(capture.contains(Log::Level::Critical, "Row name count (1) does not match nrow (2)"));
        QVERIFY(!readNamedMatrix(writeNamedMatrix(dir, "cols.fif", 2, 3, rows, {"s0", "s1"}), true));
        QVERIFY(capture.contains(Log::Level::Critical, "Column name count (2) does not match ncol (3)"));
    }

    //=========================================================================
    // SourceSpaceHemisphere and SourceSpaces on a tetrahedron
    //=========================================================================
    void hemisphere_copyAssign()
    {
        SourceSpaceHemisphere original = tetrahedron(FIFFV_MNE_SURF_LEFT_HEMI);
        QVERIFY(original.complete_source_space_info());
        original.pinfo = {VectorXi::LinSpaced(2, 0, 1), VectorXi::Constant(1, 3)};
        original.patch_inds = VectorXi::LinSpaced(4, 0, 3);

        SourceSpaceHemisphere copy;
        copy = original;
        QVERIFY(copy == original);
        QVERIFY(copy.tri_area.isApprox(original.tri_area));

        // A deep copy: changing it leaves the original alone
        copy.rr(1, 0) = 1.0f;
        copy.pinfo[0](0) = 7;
        QVERIFY(!(copy == original));
        QCOMPARE(original.rr(1, 0), kEdge);
        QCOMPARE(original.pinfo[0](0), 0);

        // Self-assignment keeps the object
        SourceSpaceHemisphere& alias = copy;
        copy = alias;
        QCOMPARE(copy.rr(1, 0), 1.0f);
        QCOMPARE(copy.np, 4);
    }

    void sourceSpaces_readTetrahedron()
    {
        QTemporaryDir dir;
        SourceSpaceHemisphere lh = tetrahedron(FIFFV_MNE_SURF_LEFT_HEMI);
        const auto path = writeSourceSpaces(dir, "tetra-src.fif", {lh});
        QVERIFY(!path.empty());

        // Without the source space type the space is a surface, as in MNE-Python
        const std::filesystem::path untyped = dir.filePath("untyped-src.fif").toStdU16String();
        QVERIFY(copyFiffWithout(path, untyped, [](int, int kind) { return kind == FIFF_MNE_SOURCE_SPACE_TYPE; }));
        for (const auto& file : {path, untyped}) {
            const auto spaces = SourceSpaces::read(file);
            QVERIFY(spaces);
            QCOMPARE(spaces->size(), std::size_t(1));
            const SourceSpaceHemisphere* h = spaces->hemisphereAt(0);
            QVERIFY(h);
            QCOMPARE(h->type, FIFFV_MNE_SPACE_SURFACE);
            QCOMPARE(h->id, FIFFV_MNE_SURF_LEFT_HEMI);
            QVERIFY(h->rr.isApprox(lh.rr));
            QVERIFY(h->itris == lh.itris);
            QVERIFY(h->vertno == lh.vertno);

            // Analytic triangle geometry: three right triangles with the area a^2/2 on the coordinate planes,
            // one equilateral face with the area sqrt(3)/2 a^2 and the normal (1,1,1)/sqrt(3)
            const double a2 = static_cast<double>(kEdge) * static_cast<double>(kEdge);
            QVERIFY((h->tri_area - Vector4d(a2 / 2, a2 / 2, a2 / 2, std::sqrt(3.0) / 2 * a2)).cwiseAbs().maxCoeff() < 1e-12);
            QVERIFY(h->tri_nn.row(0).isApprox(RowVector3d(0, 0, -1), 1e-6));
            QVERIFY(h->tri_nn.row(1).isApprox(RowVector3d(0, -1, 0), 1e-6));
            QVERIFY(h->tri_nn.row(2).isApprox(RowVector3d(-1, 0, 0), 1e-6));
            QVERIFY(h->tri_nn.row(3).isApprox(RowVector3d::Constant(1.0 / std::sqrt(3.0)), 1e-6));
            QVERIFY(h->tri_cent.row(3).isApprox(RowVector3d(1, 1, 1) * static_cast<double>(kEdge) / 3.0, 1e-6));
        }
    }

    void sourceSpaces_readRejects()
    {
        QTemporaryDir dir;
        const auto valid = writeSourceSpaces(dir, "tetra-src.fif", {tetrahedron(FIFFV_MNE_SURF_LEFT_HEMI)});
        QVERIFY(!valid.empty());

        // Each required tag left out gives a format error that names it
        const std::vector<std::pair<int, const char*>> required{{FIFF_MNE_SOURCE_SPACE_NPOINTS, "has no vertex count"},
                                                                {FIFF_MNE_COORD_FRAME, "has no coordinate frame"},
                                                                {FIFF_MNE_SOURCE_SPACE_POINTS, "has no vertices"},
                                                                {FIFF_MNE_SOURCE_SPACE_NORMALS, "has no vertex normals"},
                                                                {FIFF_MNE_SOURCE_SPACE_TRIANGLES, "has no triangles"},
                                                                {FIFF_MNE_SOURCE_SPACE_SELECTION, "has no source selection"}};
        for (const auto& [kind, message] : required) {
            const std::filesystem::path broken = dir.filePath(QString("missing-%1-src.fif").arg(kind)).toStdU16String();
            QVERIFY(copyFiffWithout(valid, broken, [kind](int block, int tag) { return block == FIFFB_MNE_SOURCE_SPACE && tag == kind; }));
            const auto spaces = SourceSpaces::read(broken);
            QVERIFY(!spaces);
            QVERIFY(spaces.error().code == ErrorCode::Format);
            QVERIFY2(std::string(spaces.error().what()).find(message) != std::string::npos, spaces.error().what());
        }

        // Counts that do not fit the arrays
        const auto mismatch = [&dir](const QString& name, const std::function<void(SourceSpaceHemisphere&)>& edit) {
            SourceSpaceHemisphere h = tetrahedron(FIFFV_MNE_SURF_LEFT_HEMI);
            edit(h);
            const auto spaces = SourceSpaces::read(writeSourceSpaces(dir, name, {h}));
            return spaces ? std::string() : std::string(spaces.error().what());
        };
        QVERIFY(mismatch("np.fif", [](SourceSpaceHemisphere& h) { h.np = 5; }).find("vertex count that does not match its vertices") != std::string::npos);
        QVERIFY(mismatch("nn.fif", [](SourceSpaceHemisphere& h) { h.nn.conservativeResize(3, 3); }).find("normal count that does not match") != std::string::npos);
        QVERIFY(mismatch("ntri.fif", [](SourceSpaceHemisphere& h) { h.ntri = 3; }).find("triangle count that does not match") != std::string::npos);
        QVERIFY(mismatch("inuse.fif", [](SourceSpaceHemisphere& h) { h.inuse = VectorXi::Ones(3); }).find("selection that does not match") != std::string::npos);

        // A file without source spaces, one that cannot be opened and one that cannot be written
        const std::filesystem::path empty = dir.filePath("empty.fif").toStdU16String();
        QVERIFY(copyFiffWithout(valid, empty, {}, [](int block) { return block == FIFFB_MNE_SOURCE_SPACE; }));
        const auto none = SourceSpaces::read(empty);
        QVERIFY(!none && none.error().code == ErrorCode::NotFound);
        FiffStream missing(std::filesystem::path(dir.filePath("missing-src.fif").toStdU16String()));
        const auto unopened = SourceSpaces::read(missing);
        QVERIFY(!unopened && unopened.error().code == ErrorCode::Io);
        SourceSpaces spaces;
        spaces.append(tetrahedron(FIFFV_MNE_SURF_LEFT_HEMI));
        const auto written = spaces.write(dir.filePath("no/such/dir-src.fif").toStdU16String());
        QVERIFY(!written && written.error().code == ErrorCode::Io);

        // A source space of unknown type is written with a warning
        SourceSpaceHemisphere odd = tetrahedron(FIFFV_MNE_SURF_LEFT_HEMI);
        odd.type = 7;
        ScopedLogCapture capture;
        QVERIFY(!writeSourceSpaces(dir, "odd-src.fif", {odd}).empty());
        QVERIFY(capture.contains(Log::Level::Warning, "Unknown source space type (7)"));
    }

    void sourceSpaces_indexingAndTransform()
    {
        SourceSpaces spaces;
        spaces.append(tetrahedron(FIFFV_MNE_SURF_LEFT_HEMI));
        spaces.append(tetrahedron(FIFFV_MNE_SURF_RIGHT_HEMI));
        const SourceSpaces& constSpaces = spaces;

        // By hemisphere name; anything else falls back to the left hemisphere with a warning
        ScopedLogCapture capture;
        QCOMPARE(spaces["lh"].id, FIFFV_MNE_SURF_LEFT_HEMI);
        QCOMPARE(spaces["rh"].id, FIFFV_MNE_SURF_RIGHT_HEMI);
        QCOMPARE(constSpaces["lh"].id, FIFFV_MNE_SURF_LEFT_HEMI);
        QCOMPARE(constSpaces["rh"].id, FIFFV_MNE_SURF_RIGHT_HEMI);
        QCOMPARE(spaces["both"].id, FIFFV_MNE_SURF_LEFT_HEMI);
        QCOMPARE(constSpaces["both"].id, FIFFV_MNE_SURF_LEFT_HEMI);
        QCOMPARE(capture.count(Log::Level::Warning, "Identifier is not 'lh' or 'rh'"), 2);

        // By index; an index past the end, or a negative one, gives the last space with a warning
        QCOMPARE(spaces[0].id, FIFFV_MNE_SURF_LEFT_HEMI);
        QCOMPARE(spaces[5].id, FIFFV_MNE_SURF_RIGHT_HEMI);
        QCOMPARE(constSpaces[5].id, FIFFV_MNE_SURF_RIGHT_HEMI);
        QCOMPARE(spaces[-1].id, FIFFV_MNE_SURF_RIGHT_HEMI);
        QCOMPARE(constSpaces[-1].id, FIFFV_MNE_SURF_RIGHT_HEMI);
        QCOMPARE(capture.count(Log::Level::Warning, "Index out of bound"), 4);
        QCOMPARE(spaces.at(1).get(), static_cast<SourceSpace*>(spaces.hemisphereAt(1)));
        QCOMPARE(constSpaces.at(0).get(), static_cast<const SourceSpace*>(constSpaces.hemisphereAt(0)));
        QVERIFY(!spaces.hemisphereAt(2) && !constSpaces.hemisphereAt(-1));

        // A label of neither hemisphere selects nothing
        Label label;
        label.hemi = 2;
        label.vertices = VectorXi::LinSpaced(4, 0, 3);
        VectorXi sel;
        const auto vertno = spaces.label_src_vertno_sel(label, sel);
        QCOMPARE(vertno.size(), std::size_t(2));
        QVERIFY(vertno[0].size() == 0 && vertno[1].size() == 0);
        QVERIFY(capture.contains(Log::Level::Warning, "Unknown hemisphere type"));

        // MRI -> head by a translation of (10, 20, 30) mm; the same transform maps back, inverted
        mne::Transform mriHead(FIFFV_COORD_MRI, FIFFV_COORD_HEAD, Matrix3f::Identity(), Vector3f(0.01f, 0.02f, 0.03f));
        const SourceSpaceHemisphere::PointsT rr = spaces.hemisphereAt(1)->rr;
        QVERIFY(spaces.transform_source_space_to(FIFFV_COORD_HEAD, mriHead));
        QVERIFY(spaces.hemisphereAt(1)->rr.isApprox(rr.rowwise() + RowVector3f(0.01f, 0.02f, 0.03f)));
        QCOMPARE(spaces.hemisphereAt(1)->coord_frame, FIFFV_COORD_HEAD);
        QVERIFY(spaces.transform_source_space_to(FIFFV_COORD_MRI, mriHead));
        QVERIFY((spaces.hemisphereAt(1)->rr - rr).cwiseAbs().maxCoeff() < 1e-7f);

        // A transform between other frames is refused
        mne::Transform devHead(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Matrix3f::Identity(), Vector3f::Zero());
        QVERIFY(!spaces.transform_source_space_to(FIFFV_COORD_HEAD, devHead));
        QVERIFY(capture.contains(Log::Level::Warning, "Cannot transform the source space using this coordinate transformation"));
        QVERIFY(capture.contains(Log::Level::Warning, "Could not transform source space."));
    }
};

QTEST_GUILESS_MAIN(TestMneExtended)

#include "test_mne_extended.moc"
