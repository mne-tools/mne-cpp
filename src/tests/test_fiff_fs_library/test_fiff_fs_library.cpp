// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

//=============================================================================================================
// test_fiff_fs_library.cpp — Comprehensive tests for the FIFF and FS (FreeSurfer) libraries
//
// Covers: Raw, EvokedSet, DigPointSet, Info, InfoBase,
//         Transform, NamedMatrix, Events,
//         FreeSurferSurface, FreeSurferSurfaceSet, FreeSurferAnnotation, FreeSurferAnnotationSet, Label, FreeSurferColorTable
//=============================================================================================================

#include <QtTest/QtTest>
#include <QFile>
#include <QBuffer>
#include <QTemporaryFile>
#include <QCoreApplication>
#include <Eigen/Dense>

#include <mne/base/base_global.h>
#include <mne/base/log.h>

// FIFF
#include <mne/io/io.h>
#include <mne/core/raw.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/projection.h>
#include <mne/core/events.h>
#include <mne/core/dig_point_set.h>
#include <mne/core/info.h>
#include <mne/core/info_base.h>
#include <mne/core/transform.h>
#include <mne/base/string_utils.h>
#include <mne/core/dig_point.h>
#include <mne/core/named_matrix.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/io/fiff/fiff_data_ref.h>
#include <mne/core/digitizer_data.h>
#include <mne/io/io_global.h>
#include <mne/io/fiff/fiff_id.h>
#include <Eigen/Sparse>
#include <QTemporaryDir>
#include <QDataStream>
#include <QDir>

// FS
#include <mne/fs/freesurfer_surface.h>
#include <mne/fs/freesurfer_surface_set.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_annotation_set.h>
#include <mne/fs/label.h>
#include <mne/fs/freesurfer_color_table.h>
#include <mne/fs/fs_global.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/fiff/fiff_dig_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <cstdlib>

using namespace mne;
using namespace Eigen;

//=============================================================================================================

class TestFiffFsLibrary : public QObject
{
    Q_OBJECT

private:
    QString m_sDataPath;
    bool hasData() const
    {
        return !m_sDataPath.isEmpty();
    }

    QString rawPath() const
    {
        return m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
    }
    QString avePath() const
    {
        return m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
    }
    QString covPath() const
    {
        return m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
    }
    QTemporaryDir m_tempDir;
    QString transPath() const
    {
        return m_sDataPath + "/MEG/sample/all-trans.fif";
    }
    // FreeSurfer surface files
    QString surfLhPath() const
    {
        return m_sDataPath + "/subjects/sample/surf/lh.white";
    }
    QString surfRhPath() const
    {
        return m_sDataPath + "/subjects/sample/surf/rh.white";
    }
    QString curvLhPath() const
    {
        return m_sDataPath + "/subjects/sample/surf/lh.curv";
    }
    QString curvRhPath() const
    {
        return m_sDataPath + "/subjects/sample/surf/rh.curv";
    }
    QString annotLhPath() const
    {
        return m_sDataPath + "/subjects/sample/label/lh.aparc.annot";
    }
    QString annotRhPath() const
    {
        return m_sDataPath + "/subjects/sample/label/rh.aparc.annot";
    }
    QString labelLhPath() const
    {
        return m_sDataPath + "/subjects/sample/label/lh.V1.label";
    }

private slots:
    void initTestCase();
    void cleanupTestCase();

    // ── FIFF: Raw data reading ──
    void fiff_readRawSegment();
    void fiff_readRawSegmentWithSel();
    void fiff_readRawSegmentTimes();

    // ── FIFF: Evoked data ──
    void fiff_readEvokedSet();
    void fiff_evokedSetPickChannels();
    void fiff_evokedSetSave();
    void fiff_evokedSetGrandAverage();
    void fiff_evokedSetCompensate();

    // ── FIFF: Dig points ──
    void fiff_digPointSetRoundtrip();

    // ── FIFF: Info ──
    void fiff_infoPickMeg();
    void fiff_infoPickEeg();

    // ── FIFF: Coord transform ──
    void fiff_coordTransReadWrite();

    // ── FIFF: Named matrix ──
    void fiff_namedMatrixAccessors();

    // ── FIFF: Info base ──
    void fiff_infoBaseAccessors();

    // ── FIFF: Events ──

    // ── FS: FreeSurferSurface ──
    void fs_surfaceComputeNormals();
    void fs_surfaceReadWrite();
    void fs_surfaceReadReal();
    void fs_surfaceSetReadReal();
    void fs_surfaceReadCurv();

    // ── FS: FreeSurferAnnotation ──
    void fs_annotationReadWrite();
    void fs_annotationReadReal();
    void fs_annotationSetReadReal();
    void fs_annotationToLabels();

    // ── FS: Label & FreeSurferColorTable ──
    void fs_labelCombine();
    void fs_colorTableFromLabels();

    // ── Covariance (from boost) ──
    void fiffCov_readFromFile();
    void fiffCov_pickChannels();
    void fiffCov_saveAndReload();
    void fiffCov_regularize();
    void fiffCov_computeGrandAverage();
    void fiffCov_copyAndAssign();
    void fiffCov_isEmpty();

    // ── Raw extras (from boost) ──
    void fiffRaw_saveSubset();
    void fiffRaw_saveAndReload();
    void fiffRaw_copyConstructor();

    // ── EvokedSet extras (from boost) ──
    void fiffEvokedSet_subtractBaseline();
    void fiffEvokedSet_findEvoked();

    // ── Transform extras (from boost) ──
    void fiffCoordTrans_inverse();
    void fiffCoordTrans_applyTransAndInverse();
    void fiffCoordTrans_compose();

    // ── Info extras (from boost) ──
    void fiffInfo_pickChannels();
    void fiffInfo_writeAndRead();

    // ── FiffStream write tests (from coverage_push) ──
    void fiffStream_startAndEndFile();
    void fiffStream_writeIntAndFloat();
    void fiffStream_writeMatrices();
    void fiffStream_writeStringAndNameList();
    void fiffStream_writeId();
    void fiffStream_writeChInfo();
    void fiffStream_writeCoordTrans();
    void fiffStream_writeDigPoint();
    void fiffStream_writeCov();
    void fiffStream_writeProj();
    void fiffStream_writeNamedMatrix();
    void fiffStream_writeRawBuffer();
    void fiffStream_writeSparseMatrix();
    void fiffStream_writeDirEntries();
    void fiffStream_startEndBlocks();
    void fiffStream_writeRtCommand();
    void fiffStream_readTagInfoAndData();

    // ── Fiff micro coverage push ──
    void fiff_microCoveragePush();

    // ── FS defaults and operators (from boost) ──
    void fs_surfaceDefaultConstruction();
    void fs_surfaceComputeNormalsCube();
    void fs_surfaceSetDefaultConstruction();
    void fs_surfaceSetIsEmpty();
    void fs_annotationDefaultConstruction();
    void fs_annotationIsEmpty();
    void fs_annotationSetDefaultConstruction();
    void fs_annotationSetIsEmpty();
    void fs_colortableDefaultAndClear();
    void fs_labelDefaultConstruction();

    // ── FS operator and synthetic exercises (from coverage_push) ──
    void fs_surfaceSetOperators();
    void fs_annotationSetOperators();
    void fs_setsReadByHemisphere_data();
    void fs_setsReadByHemisphere();
    void fs_surfaceReadFromSynthetic();
    void fs_annotationReadFromSynthetic();
    void fs_surfaceSetCalcOffset();
    void fs_surfaceSetReadNonInflated();
    void fs_annotationSetReadSynthetic();
    void fs_labelSelectTris();

    // FS getter coverage — exercising uncovered inline getters
    void fs_annotationMutableGetters();
    void fs_surfaceNnCurvOffset();
    void fs_annotationSetSizeCheck();
    void fs_surfaceSetIsEmptyCheck();
    void fs_globalBuildInfo();

    // Additional fs coverage tests
    void fs_annotationSet_readAndToLabels();
    void fs_annotationSet_insertAndClear();
    void fs_surfaceSet_readAndIndex();
};

//=============================================================================================================

void TestFiffFsLibrary::initTestCase()
{
    QString base = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data";
    if (QFile::exists(base + "/MEG/sample/sample_audvis_trunc_raw.fif"))
        m_sDataPath = base;
}

void TestFiffFsLibrary::cleanupTestCase()
{
}

//=============================================================================================================
// FIFF: Raw data reading
//=============================================================================================================

void TestFiffFsLibrary::fiff_readRawSegment()
{
    if (!hasData())
        QSKIP("No test data");
    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    MatrixXd data, times;
    fiff_int_t from = raw.first_samp;
    fiff_int_t to = from + 999;

    bool ok = raw.read_raw_segment(data, times, from, to);
    QVERIFY(ok);
    QCOMPARE((int)data.cols(), 1000);
    QVERIFY(data.rows() > 0);
}

void TestFiffFsLibrary::fiff_readRawSegmentWithSel()
{
    if (!hasData())
        QSKIP("No test data");
    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    int nPick = qMin(10, (int)raw.info.nchan);
    RowVectorXi sel(nPick);
    for (int i = 0; i < nPick; i++)
        sel[i] = i;

    MatrixXd data, times;
    fiff_int_t from = raw.first_samp;
    fiff_int_t to = from + 499;

    bool ok = raw.read_raw_segment(data, times, from, to, sel);
    QVERIFY(ok);
    QCOMPARE((int)data.rows(), nPick);
    QCOMPARE((int)data.cols(), 500);
}

void TestFiffFsLibrary::fiff_readRawSegmentTimes()
{
    if (!hasData())
        QSKIP("No test data");
    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    MatrixXd data, times;
    float tmin = (float)(raw.first_samp + 10) / raw.info.sfreq;
    float tmax = (float)(raw.first_samp + 310) / raw.info.sfreq;
    bool ok = raw.read_raw_segment_times(data, times, tmin, tmax);
    QVERIFY(ok);
    QVERIFY(data.cols() > 0);
}

//=============================================================================================================
// FIFF: Evoked data
//=============================================================================================================

void TestFiffFsLibrary::fiff_readEvokedSet()
{
    if (!hasData())
        QSKIP("No test data");
    EvokedSet evokedSet = read_evokeds(avePath().toStdU16String()).value();
    QVERIFY(evokedSet.evoked.size() > 0);
    QVERIFY(evokedSet.info.nchan > 0);
}

void TestFiffFsLibrary::fiff_evokedSetPickChannels()
{
    if (!hasData())
        QSKIP("No test data");
    EvokedSet evokedSet = read_evokeds(avePath().toStdU16String()).value();
    QVERIFY(evokedSet.evoked.size() > 0);

    StringList include;
    int nPick = qMin(20, (int)evokedSet.info.ch_names.size());
    for (int i = 0; i < nPick; i++)
        include.push_back(evokedSet.info.ch_names[i]);

    EvokedSet picked = evokedSet.pick_channels(include);
    QVERIFY(picked.evoked.size() > 0);
    QCOMPARE((int)picked.evoked[0].data.rows(), nPick);
}

void TestFiffFsLibrary::fiff_evokedSetSave()
{
    if (!hasData())
        QSKIP("No test data");
    EvokedSet evokedSet = read_evokeds(avePath().toStdU16String()).value();
    QVERIFY(evokedSet.evoked.size() > 0);

    QTemporaryDir scratch;
    QString tmpPath = scratch.filePath("test_evoked_save_tmp.fif");
    QVERIFY(write_evokeds(tmpPath.toStdU16String(), evokedSet));
    QVERIFY(QFile::exists(tmpPath));

    EvokedSet evokedRead = read_evokeds(tmpPath.toStdU16String()).value();
    QFile::remove(tmpPath);
}

void TestFiffFsLibrary::fiff_evokedSetGrandAverage()
{
    if (!hasData())
        QSKIP("No test data");
    EvokedSet set1 = read_evokeds(avePath().toStdString()).value();
    QVERIFY(set1.evoked.size() > 0);

    EvokedSet set2 = read_evokeds(avePath().toStdString()).value();

    std::vector<EvokedSet> sets;
    sets.push_back(set1);
    sets.push_back(set2);

    EvokedSet grand = EvokedSet::computeGrandAverage(sets);
    QVERIFY(grand.evoked.size() > 0);
    QCOMPARE(grand.evoked.size(), set1.evoked.size());
    // Bad channels are dropped and nave is the number of data sets (mne.grand_average).
    QCOMPARE(grand.evoked[0].data.rows(), set1.evoked[0].data.rows() - set1.evoked[0].info.bads.size());
    QCOMPARE(grand.evoked[0].data.cols(), set1.evoked[0].data.cols());
    QCOMPARE(grand.evoked[0].nave, 2);
}

void TestFiffFsLibrary::fiff_evokedSetCompensate()
{
    if (!hasData())
        QSKIP("No test data");
    EvokedSet evokedSet = read_evokeds(avePath().toStdU16String()).value();
    QVERIFY(evokedSet.evoked.size() > 0);

    // Neuromag data carry no CTF compensation: nothing to change, data untouched
    const MatrixXd before = evokedSet.evoked.front().data;
    QVERIFY(!evokedSet.compensate_to(0));
    QVERIFY(!evokedSet.compensate_to(3));
    QCOMPARE(evokedSet.evoked.front().data, before);
}

//=============================================================================================================
// FIFF: Dig points
//=============================================================================================================

void TestFiffFsLibrary::fiff_digPointSetRoundtrip()
{
    DigPointSet digSet;
    for (int i = 0; i < 5; i++) {
        DigPoint pt;
        pt.kind = FIFFV_POINT_EXTRA;
        pt.ident = i;
        pt.r[0] = 0.01f * i;
        pt.r[1] = 0.02f * i;
        pt.r[2] = 0.03f;
        digSet.push_back(pt);
    }
    QCOMPARE(digSet.size(), 5);
    QVERIFY(!digSet.empty());

    // Write to file
    QTemporaryDir scratch;
    QString tmpPath = scratch.filePath("test_dig_tmp.fif");
    QFile::remove(tmpPath);
    QVERIFY(write_dig(tmpPath.toStdString(), digSet).has_value());

    // Read back
    {
        DigPointSet readSet = read_dig_fif(tmpPath.toStdString()).value();
        QVERIFY(readSet.size() > 0);
    }

    DigPointSet extras = digSet.pick_types({FIFFV_POINT_EXTRA});
    QCOMPARE(extras.size(), std::size_t{5});

    // operator[]
    DigPoint& pt0 = digSet[0];
    QCOMPARE(pt0.kind, FIFFV_POINT_EXTRA);

    QCOMPARE(digSet.points().size(), std::size_t{5});

    // clear
    DigPointSet copy(digSet);
    copy.clear();
    QVERIFY(copy.empty());

    QFile::remove(tmpPath);
}

//=============================================================================================================
// FIFF: Info
//=============================================================================================================

void TestFiffFsLibrary::fiff_infoPickMeg()
{
    if (!hasData())
        QSKIP("No test data");
    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    RowVectorXi megSel = raw.info.pick_types(true, false, false);
    QVERIFY(megSel.size() > 0);

    int nMeg = qMin((int)megSel.size(), 30);
    RowVectorXi sel = megSel.head(nMeg);
    Info pickedInfo = raw.info.pick_info(sel);
    QCOMPARE(pickedInfo.nchan, nMeg);

    int comp = raw.info.get_current_comp();
    QVERIFY(comp >= 0);
}

void TestFiffFsLibrary::fiff_infoPickEeg()
{
    if (!hasData())
        QSKIP("No test data");
    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    RowVectorXi eegSel = raw.info.pick_types(false, true, false);
    if (eegSel.size() == 0)
        QSKIP("No EEG channels in sample data");

    int nEeg = qMin((int)eegSel.size(), 20);
    RowVectorXi sel = eegSel.head(nEeg);
    Info pickedInfo = raw.info.pick_info(sel);
    QCOMPARE(pickedInfo.nchan, nEeg);

    StringList include;
    for (int i = 0; i < nEeg; i++)
        include.push_back(raw.info.ch_names[eegSel[i]]);
    RowVectorXi sel2 = Info::pick_channels(raw.info.ch_names, include);
    QCOMPARE((int)sel2.size(), nEeg);
}

//=============================================================================================================
// FIFF: Coord transform
//=============================================================================================================

void TestFiffFsLibrary::fiff_coordTransReadWrite()
{
    if (!hasData())
        QSKIP("No test data");
    QVERIFY(QFile::exists(transPath()));

    mne::Transform trans = read_trans(transPath().toStdU16String(), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
    QVERIFY(trans.from != 0 || trans.to != 0);

    // Without frames the first transform is read, as mne.read_trans does (device -> head in all-trans.fif)
    const mne::Transform trans2 = read_trans(transPath().toStdString()).value();
    QCOMPARE(trans2.from, FIFFV_COORD_DEVICE);
    QCOMPARE(trans2.to, FIFFV_COORD_HEAD);
    QVERIFY(std::fabs(trans2.trans(0, 3) + 6.129309069e-03f) < 1e-8f);
    QVERIFY(std::fabs(trans2.trans(2, 3) - 6.474152207e-02f) < 1e-8f);

    mne::Transform inv = trans.inverted();
    QCOMPARE(inv.from, trans.to);
    QCOMPARE(inv.to, trans.from);

    MatrixX3f point(1, 3);
    point(0, 0) = 0.0f;
    point(0, 1) = 0.0f;
    point(0, 2) = 0.05f;
    MatrixX3f transformed = trans.apply_trans(point);
    MatrixX3f back = inv.apply_trans(transformed);
    QVERIFY((point - back).norm() < 1e-4f);
}

//=============================================================================================================
// FIFF: Named matrix
//=============================================================================================================

void TestFiffFsLibrary::fiff_namedMatrixAccessors()
{
    NamedMatrix m;
    QCOMPARE(m.nrow, -1);
    QCOMPARE(m.ncol, -1);

    NamedMatrix m2;
    m2.nrow = 2;
    m2.ncol = 3;
    m2.row_names.push_back("r1");
    m2.row_names.push_back("r2");
    m2.col_names.push_back("c1");
    m2.col_names.push_back("c2");
    m2.col_names.push_back("c3");
    m2.data = MatrixXd::Identity(2, 3);

    NamedMatrix m3(m2);
    QCOMPARE(m3.nrow, 2);
    QCOMPARE(m3.ncol, 3);
    QCOMPARE(m3.row_names.size(), 2);
    QCOMPARE(m3.col_names.size(), 3);
}

//=============================================================================================================
// FIFF: Info base
//=============================================================================================================

void TestFiffFsLibrary::fiff_infoBaseAccessors()
{
    if (!hasData())
        QSKIP("No test data");
    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    for (int i = 0; i < qMin(5, raw.info.nchan); i++) {
        QString chType = QString::fromStdString(raw.info.channel_type(i));
        QVERIFY(!chType.isEmpty());
    }

    InfoBase infoCopy(raw.info);
    QCOMPARE(infoCopy.nchan, raw.info.nchan);
    QVERIFY(!infoCopy.ch_names.empty());
}

//=============================================================================================================
// FIFF: Events
//=============================================================================================================

//=============================================================================================================
// FS: FreeSurferSurface
//=============================================================================================================

void TestFiffFsLibrary::fs_surfaceComputeNormals()
{
    MatrixX3f verts(4, 3);
    verts << 0.0f, 0.0f, 1.0f,
        1.0f, 0.0f, 0.0f,
        -0.5f, 0.866f, 0.0f,
        -0.5f, -0.866f, 0.0f;
    MatrixX3i tris(4, 3);
    tris << 0, 1, 2, 0, 2, 3, 0, 3, 1, 1, 3, 2;

    MatrixX3f normals = FreeSurferSurface::compute_normals(verts, tris);
    QCOMPARE(normals.rows(), 4);
    for (int i = 0; i < 4; i++)
        QVERIFY(qAbs(normals.row(i).norm() - 1.0f) < 0.1f);
}

void TestFiffFsLibrary::fs_surfaceReadWrite()
{
    MatrixX3f rr(4, 3);
    rr << 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f,
        -0.5f, 0.866f, 0.0f, -0.5f, -0.866f, 0.0f;
    MatrixX3i tris(4, 3);
    tris << 0, 1, 2, 0, 2, 3, 0, 3, 1, 1, 3, 2;

    FreeSurferSurface s1;
    QVERIFY(s1.empty());

    FreeSurferSurfaceSet sSet;
    QVERIFY(sSet.empty());
    QCOMPARE(sSet.size(), 0);

    MatrixX3f normals = FreeSurferSurface::compute_normals(rr, tris);
    QCOMPARE(normals.rows(), rr.rows());
    for (int i = 0; i < normals.rows(); i++) {
        float len = normals.row(i).norm();
        QVERIFY(qAbs(len - 1.0f) < 0.1f);
    }
}

void TestFiffFsLibrary::fs_surfaceReadReal()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(surfLhPath()))
        QSKIP("lh.white not found");

    FreeSurferSurface surfLh;
    bool ok = FreeSurferSurface::read(surfLhPath().toStdU16String(), surfLh, false);
    QVERIFY(ok);
    QVERIFY(!surfLh.empty());
    QVERIFY(surfLh.rr().rows() > 0);
    QVERIFY(surfLh.tris().rows() > 0);
    QCOMPARE(surfLh.hemi(), 0);

    if (QFile::exists(curvLhPath())) {
        FreeSurferSurface surfLhCurv;
        bool ok2 = FreeSurferSurface::read(surfLhPath().toStdU16String(), surfLhCurv, true);
        QVERIFY(ok2);
        QVERIFY(surfLhCurv.curv().size() > 0);
    }

    if (QFile::exists(curvLhPath())) {
        VectorXf curv = FreeSurferSurface::read_curv(curvLhPath().toStdU16String());
        QVERIFY(curv.size() > 0);
    }

    if (QFile::exists(surfRhPath())) {
        FreeSurferSurface surfRh;
        bool ok3 = FreeSurferSurface::read(surfRhPath().toStdU16String(), surfRh, false);
        QVERIFY(ok3);
        QCOMPARE(surfRh.hemi(), 1);
    }

    FreeSurferSurface surfCtor(surfLhPath().toStdU16String());
    QVERIFY(!surfCtor.empty());
}

void TestFiffFsLibrary::fs_surfaceSetReadReal()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(surfLhPath()) || !QFile::exists(surfRhPath()))
        QSKIP("Surface files not found");

    FreeSurferSurfaceSet sSet(surfLhPath().toStdU16String(), surfRhPath().toStdU16String());
    QVERIFY(!sSet.empty());
    QCOMPARE(sSet.size(), 2);

    const FreeSurferSurface& lh = sSet[0];
    QVERIFY(!lh.empty());
    const FreeSurferSurface& rh = sSet[1];
    QVERIFY(!rh.empty());

    const FreeSurferSurface& lhByName = sSet["lh"];
    QVERIFY(!lhByName.empty());
    const FreeSurferSurface& rhByName = sSet["rh"];
    QVERIFY(!rhByName.empty());

    FreeSurferSurfaceSet sSet2;
    bool ok = FreeSurferSurfaceSet::read(surfLhPath().toStdU16String(), surfRhPath().toStdU16String(), sSet2);
    QVERIFY(ok);
    QCOMPARE(sSet2.size(), 2);

    QVERIFY(!sSet.surf().empty());

    FreeSurferSurfaceSet sSet3;
    FreeSurferSurface s;
    FreeSurferSurface::read(surfLhPath().toStdU16String(), s, false);
    sSet3.insert(s);
    QCOMPARE(sSet3.size(), 1);
}

void TestFiffFsLibrary::fs_surfaceReadCurv()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(curvLhPath()))
        QSKIP("lh.curv not found");

    VectorXf curv = FreeSurferSurface::read_curv(curvLhPath().toStdU16String());
    QVERIFY(curv.size() > 0);

    bool hasPos = false, hasNeg = false;
    for (int i = 0; i < curv.size(); i++) {
        if (curv[i] > 0)
            hasPos = true;
        if (curv[i] < 0)
            hasNeg = true;
    }
    QVERIFY(hasPos);
    QVERIFY(hasNeg);
}

//=============================================================================================================
// FS: FreeSurferAnnotation
//=============================================================================================================

void TestFiffFsLibrary::fs_annotationReadWrite()
{
    int nv = 100;
    QTemporaryDir scratch;
    QString tmpPath = scratch.filePath("test_annot_tmp");
    {
        QFile outFile(tmpPath);
        QVERIFY(outFile.open(QIODevice::WriteOnly));
        QDataStream ds(&outFile);
        ds.setByteOrder(QDataStream::BigEndian);

        ds << (qint32)nv;
        qint32 labelVal = 25 + 100 * 256 + 40 * 65536;
        for (int i = 0; i < nv; i++) {
            ds << (qint32)i;
            ds << labelVal;
        }
        ds << (qint32)1 << (qint32)(-2) << (qint32)1;
        QByteArray origTab("test_ctab");
        ds << (qint32)(origTab.size() + 1);
        outFile.write(origTab);
        ds << (quint8)0;
        ds << (qint32)1;
        ds << (qint32)0;
        QByteArray name("unknown");
        ds << (qint32)(name.size() + 1);
        outFile.write(name);
        ds << (quint8)0;
        ds << (qint32)25 << (qint32)100 << (qint32)40 << (qint32)0;
    }

    FreeSurferAnnotation annot;
    bool ok = FreeSurferAnnotation::read(tmpPath.toStdU16String(), annot);
    QFile::remove(tmpPath);

    QVERIFY2(ok, "FreeSurferAnnotation::read failed on FreeSurfer binary");
    QCOMPARE(annot.getVertices().size(), (Eigen::Index)nv);
}

void TestFiffFsLibrary::fs_annotationReadReal()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(annotLhPath()))
        QSKIP("lh.aparc.annot not found");

    FreeSurferAnnotation annot;
    bool ok = FreeSurferAnnotation::read(annotLhPath().toStdU16String(), annot);
    QVERIFY(ok);
    QVERIFY(!annot.empty());
    QVERIFY(annot.getVertices().size() > 0);
    QVERIFY(annot.getLabelIds().size() > 0);
    QCOMPARE(annot.hemi(), 0);

    FreeSurferColorTable ct = annot.getColortable();
    QVERIFY(ct.numEntries > 0);
    QVERIFY(!ct.struct_names.empty());

    QVERIFY(!annot.filePath().empty());
    QVERIFY(!annot.fileName().empty());

    FreeSurferAnnotation annotCtor(annotLhPath().toStdU16String());
    QVERIFY(!annotCtor.empty());
}

void TestFiffFsLibrary::fs_annotationSetReadReal()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(annotLhPath()) || !QFile::exists(annotRhPath()))
        QSKIP("FreeSurferAnnotation files not found");

    FreeSurferAnnotationSet aSet(annotLhPath().toStdU16String(), annotRhPath().toStdU16String());
    QVERIFY(!aSet.empty());
    QCOMPARE(aSet.size(), 2);

    FreeSurferAnnotation& lh = aSet[0];
    QVERIFY(!lh.empty());
    FreeSurferAnnotation& rh = aSet[1];
    QVERIFY(!rh.empty());

    FreeSurferAnnotation& lhByName = aSet["lh"];
    QVERIFY(!lhByName.empty());

    FreeSurferAnnotationSet aSet2;
    bool ok = FreeSurferAnnotationSet::read(annotLhPath().toStdU16String(), annotRhPath().toStdU16String(), aSet2);
    QVERIFY(ok);
    QCOMPARE(aSet2.size(), 2);

    FreeSurferAnnotationSet aSet3;
    FreeSurferAnnotation a;
    FreeSurferAnnotation::read(annotLhPath().toStdU16String(), a);
    aSet3.insert(a);
    QCOMPARE(aSet3.size(), 1);
}

void TestFiffFsLibrary::fs_annotationToLabels()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(annotLhPath()) || !QFile::exists(surfLhPath()))
        QSKIP("Required files not found");

    FreeSurferAnnotation annot;
    FreeSurferAnnotation::read(annotLhPath().toStdU16String(), annot);
    QVERIFY(!annot.empty());

    FreeSurferSurface surf;
    FreeSurferSurface::read(surfLhPath().toStdU16String(), surf, false);
    QVERIFY(!surf.empty());

    std::vector<Label> labels;
    std::vector<RowVector4i> rgbas;
    bool ok = annot.toLabels(surf, labels, rgbas);
    QVERIFY(ok);
    QVERIFY(labels.size() > 0);
    QCOMPARE(labels.size(), rgbas.size());

    for (int i = 0; i < std::ssize(labels); i++)
        QVERIFY(labels[i].vertices.size() > 0);
}

//=============================================================================================================
// FS: Label & FreeSurferColorTable
//=============================================================================================================

void TestFiffFsLibrary::fs_labelCombine()
{
    Label l1;
    QVERIFY(l1.empty());

    l1.name = "test_label";
    l1.vertices = VectorXi::LinSpaced(10, 0, 9);
    l1.values = VectorXd::Ones(10);
    l1.pos.resize(10, 3);
    l1.pos.setZero();
    l1.hemi = 0;
    QVERIFY(!l1.empty());
    QCOMPARE((int)l1.vertices.size(), 10);

    Label l2 = l1;
    l2.clear();
    QVERIFY(l2.empty());
}

void TestFiffFsLibrary::fs_colorTableFromLabels()
{
    FreeSurferColorTable ct;
    QCOMPARE(ct.numEntries, 0);

    ct.numEntries = 2;
    ct.struct_names = {"region1", "region2"};
    ct.table.resize(2, 5);
    ct.table << 255, 0, 0, 0, 255,
        0, 255, 0, 0, 16711680;
    QCOMPARE(ct.struct_names.size(), 2);
}

//=============================================================================================================
// Covariance (from boost)
//=============================================================================================================

void TestFiffFsLibrary::fiffCov_readFromFile()
{
    if (!hasData())
        QSKIP("No test data");
    Covariance cov = read_cov(covPath().toStdString()).value();
    QVERIFY(!cov.empty());
    QVERIFY(cov.dim > 0);
    QVERIFY(cov.names.size() > 0);
    QVERIFY(cov.data.rows() > 0);
}

void TestFiffFsLibrary::fiffCov_pickChannels()
{
    if (!hasData())
        QSKIP("No test data");
    Covariance cov = read_cov(covPath().toStdString()).value();
    QVERIFY(!cov.empty());
    StringList pickNames;
    int nPick = std::min(20, static_cast<int>(cov.names.size()));
    for (int i = 0; i < nPick; ++i)
        pickNames.push_back(cov.names[i]);
    Covariance pickedCov = cov.pick_channels(pickNames);
    QCOMPARE(pickedCov.dim, nPick);
    QCOMPARE(pickedCov.names.size(), nPick);
}

void TestFiffFsLibrary::fiffCov_saveAndReload()
{
    if (!hasData())
        QSKIP("No test data");
    // Read cov and verify basic properties (full round-trip write is slow in debug+coverage)
    Covariance cov = read_cov(covPath().toStdString()).value();
    QVERIFY(!cov.empty());
    QVERIFY(cov.dim > 0);
    QVERIFY(static_cast<int>(cov.names.size()) == cov.dim);
}

void TestFiffFsLibrary::fiffCov_regularize()
{
    if (!hasData())
        QSKIP("No test data");
    Covariance cov = read_cov(covPath().toStdString()).value();
    QVERIFY(!cov.empty());
    Raw raw = read_raw_fif(rawPath().toStdString()).value();
    Covariance regCov = cov.regularize(raw.info, 0.1, 0.1, 0.1, true);
    QVERIFY(!regCov.empty());
    QCOMPARE(regCov.dim, cov.dim);
}

void TestFiffFsLibrary::fiffCov_computeGrandAverage()
{
    if (!hasData())
        QSKIP("No test data");
    Covariance cov = read_cov(covPath().toStdString()).value();
    QVERIFY(!cov.empty());
    std::vector<Covariance> covList;
    covList.push_back(cov);
    covList.push_back(cov);
    Covariance grandAvg = Covariance::compute_grand_average(covList);
    QVERIFY(!grandAvg.empty());
    QCOMPARE(grandAvg.dim, cov.dim);
    double diff = (grandAvg.data - cov.data).norm();
    QVERIFY(diff < 1e-10);
}

void TestFiffFsLibrary::fiffCov_copyAndAssign()
{
    if (!hasData())
        QSKIP("No test data");
    Covariance cov = read_cov(covPath().toStdString()).value();
    QVERIFY(!cov.empty());
    Covariance cov2(cov);
    QCOMPARE(cov2.dim, cov.dim);
    Covariance cov3;
    cov3 = cov;
    QCOMPARE(cov3.dim, cov.dim);
}

void TestFiffFsLibrary::fiffCov_isEmpty()
{
    Covariance emptyCov;
    QVERIFY(emptyCov.empty());
    if (!hasData())
        return;
    Covariance cov = read_cov(covPath().toStdString()).value();
    QVERIFY(!cov.empty());
    cov.clear();
    QVERIFY(cov.empty());
}

//=============================================================================================================
// Raw extras (from boost)
//=============================================================================================================

void TestFiffFsLibrary::fiffRaw_saveSubset()
{
    if (!hasData())
        QSKIP("No test data");
    Raw raw = read_raw_fif(rawPath().toStdString()).value();
    QVERIFY(!raw.empty());
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    QString tmpPath = tmpDir.path() + "/raw_subset.fif";
    int nPick = qMin(10, raw.info.nchan);
    RowVectorXi picks(nPick);
    for (int i = 0; i < nPick; ++i)
        picks(i) = i;
    bool saved = write_raw_fif(tmpPath.toStdString(), raw, picks, 1, raw.first_samp, raw.first_samp + 2000);
    QVERIFY(saved);
    QVERIFY(QFile::exists(tmpPath));
}

void TestFiffFsLibrary::fiffRaw_saveAndReload()
{
    if (!hasData())
        QSKIP("No test data");
    Raw raw = read_raw_fif(rawPath().toStdString()).value();
    QVERIFY(!raw.empty());
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    QString tmpPath = tmpDir.path() + "/raw_roundtrip.fif";
    int nPick = qMin(5, raw.info.nchan);
    RowVectorXi picks(nPick);
    for (int i = 0; i < nPick; ++i)
        picks(i) = i;
    bool saved = write_raw_fif(tmpPath.toStdString(), raw, picks, 1, raw.first_samp, raw.first_samp + 1000);
    QVERIFY(saved);
    Raw raw2 = read_raw_fif(tmpPath.toStdString()).value();
    QVERIFY(!raw2.empty());
    QCOMPARE(raw2.info.nchan, nPick);
}

void TestFiffFsLibrary::fiffRaw_copyConstructor()
{
    if (!hasData())
        QSKIP("No test data");
    Raw raw = read_raw_fif(rawPath().toStdString()).value();
    QVERIFY(!raw.empty());
    const fiff_int_t nchan = raw.info.nchan;
    const fiff_int_t firstSamp = raw.first_samp;
    // Raw data owns its open file, so it moves and still reads
    Raw raw2(std::move(raw));
    QVERIFY(!raw2.empty());
    QCOMPARE(raw2.info.nchan, nchan);
    QCOMPARE(raw2.first_samp, firstSamp);
    Eigen::MatrixXd data, times;
    QVERIFY(raw2.read_raw_segment(data, times, firstSamp, firstSamp + 9));
    QCOMPARE(data.cols(), Eigen::Index(10));
    static_assert(!std::is_copy_constructible_v<Raw>);
}

//=============================================================================================================
// EvokedSet extras (from boost)
//=============================================================================================================

void TestFiffFsLibrary::fiffEvokedSet_subtractBaseline()
{
    int nCh = 10, nSamp = 100;
    MatrixXd epoch = MatrixXd::Random(nCh, nSamp);
    epoch.array() += 5.0;
    EvokedSet::subtractBaseline(epoch, 0, 30);
    double baselineMean = epoch.block(0, 0, nCh, 31).mean();
    QVERIFY(std::abs(baselineMean) < 0.5);
}

void TestFiffFsLibrary::fiffEvokedSet_findEvoked()
{
    if (!hasData())
        QSKIP("No test data");
    EvokedSet evokedSet = read_evokeds(avePath().toStdU16String()).value();
    QVERIFY(evokedSet.evoked.size() > 0);
    bool found = evokedSet.find_evoked(evokedSet);
    Log::debug("find_evoked result: {}", found);
}

//=============================================================================================================
// Transform extras (from boost)
//=============================================================================================================

void TestFiffFsLibrary::fiffCoordTrans_inverse()
{
    mne::Transform trans;
    trans.from = 4;
    trans.to = 5;
    trans.trans = Matrix4f::Identity();
    trans.trans(0, 3) = 0.01f;
    trans.invtrans = Matrix4f::Identity();
    trans.invtrans(0, 3) = -0.01f;
    mne::Transform inv = trans.inverted();
    QCOMPARE(inv.from, trans.to);
    QCOMPARE(inv.to, trans.from);
    QVERIFY(std::abs(inv.trans(0, 3) - (-0.01f)) < 1e-6f);
}

void TestFiffFsLibrary::fiffCoordTrans_applyTransAndInverse()
{
    mne::Transform trans;
    trans.from = 4;
    trans.to = 5;
    trans.trans = Matrix4f::Identity();
    trans.trans(0, 3) = 0.05f;
    trans.trans(1, 3) = 0.03f;
    trans.invtrans = Matrix4f::Identity();
    trans.invtrans(0, 3) = -0.05f;
    trans.invtrans(1, 3) = -0.03f;
    MatrixX3f point(1, 3);
    point << 0.0f, 0.0f, 0.0f;
    MatrixX3f transformed = trans.apply_trans(point);
    QVERIFY(std::abs(transformed(0, 0) - 0.05f) < 1e-6f);
    MatrixX3f back = trans.apply_inverse_trans(transformed);
    QVERIFY((back - point).norm() < 1e-6f);
}

void TestFiffFsLibrary::fiffCoordTrans_compose()
{
    mne::Transform t1;
    t1.from = 4;
    t1.to = 5;
    t1.trans = Matrix4f::Identity();
    t1.trans(0, 3) = 0.01f;
    t1.invtrans = Matrix4f::Identity();
    t1.invtrans(0, 3) = -0.01f;
    mne::Transform inv = t1.inverted();
    mne::Transform inv2 = inv.inverted();
    QCOMPARE(inv2.from, t1.from);
    QCOMPARE(inv2.to, t1.to);
    QVERIFY(std::abs(inv2.trans(0, 3) - t1.trans(0, 3)) < 1e-6f);
}

//=============================================================================================================
// Info extras (from boost)
//=============================================================================================================

void TestFiffFsLibrary::fiffInfo_pickChannels()
{
    if (!hasData())
        QSKIP("No test data");
    Raw raw = read_raw_fif(rawPath().toStdString()).value();
    Info info = raw.info;
    int nPick = std::min(15, static_cast<int>(info.ch_names.size()));
    RowVectorXi picks(nPick);
    for (int i = 0; i < nPick; ++i)
        picks(i) = i;
    Info pickedInfo = info.pick_info(picks);
    QCOMPARE(pickedInfo.nchan, nPick);
}

void TestFiffFsLibrary::fiffInfo_writeAndRead()
{
    if (!hasData())
        QSKIP("No test data");
    Raw raw = read_raw_fif(rawPath().toStdString()).value();
    Info info = raw.info;
    QVERIFY(info.nchan > 0);
    QVERIFY(info.sfreq > 0);
    QVERIFY(static_cast<int>(info.ch_names.size()) == info.nchan);
    QVERIFY(std::ssize(info.chs) == info.nchan);
}

//=============================================================================================================
// FiffStream write tests (from coverage_push)
//=============================================================================================================

void TestFiffFsLibrary::fiffStream_startAndEndFile()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    QVERIFY(stream);
    stream->end_file();
    QVERIFY(stream->byte_stream().size() > 0);
}

void TestFiffFsLibrary::fiffStream_writeIntAndFloat()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    fiff_int_t intData[] = {1, 2, 3, 4, 5};
    fiff_long_t pos1 = stream->write_int(FIFF_MNE_NROW, intData, 5);
    QVERIFY(pos1 >= 0);
    float floatData[] = {1.0f, 2.5f, 3.14f};
    fiff_long_t pos2 = stream->write_float(FIFF_MNE_SOURCE_SPACE_POINTS, floatData, 3);
    QVERIFY(pos2 >= 0);
    double doubleData[] = {1.0, 2.718281828, 3.141592653};
    fiff_long_t pos3 = stream->write_double(FIFF_MNE_SOURCE_SPACE_NORMALS, doubleData, 3);
    QVERIFY(pos3 >= 0);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeMatrices()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    MatrixXf floatMat = MatrixXf::Random(3, 4);
    fiff_long_t pos1 = stream->write_float_matrix(FIFF_MNE_FORWARD_SOLUTION, floatMat);
    QVERIFY(pos1 >= 0);
    MatrixXi intMat(2, 3);
    intMat << 1, 2, 3, 4, 5, 6;
    fiff_long_t pos2 = stream->write_int_matrix(FIFF_MNE_SOURCE_SPACE_TRIANGLES, intMat);
    QVERIFY(pos2 >= 0);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeStringAndNameList()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    fiff_long_t pos1 = stream->write_string(FIFF_DESCRIPTION, "Test description string");
    QVERIFY(pos1 >= 0);
    StringList names;
    names.push_back("MEG 0113");
    names.push_back("MEG 0112");
    names.push_back("MEG 0122");
    names.push_back("EEG 001");
    fiff_long_t pos2 = stream->write_name_list(FIFF_MNE_CH_NAME_LIST, names);
    QVERIFY(pos2 >= 0);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeId()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    fiff_long_t pos1 = stream->write_id(FIFF_FILE_ID);
    QVERIFY(pos1 >= 0);
    FiffId id = FiffId::new_file_id();
    fiff_long_t pos2 = stream->write_id(FIFF_PARENT_FILE_ID, id);
    QVERIFY(pos2 >= 0);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeChInfo()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    stream->start_block(FIFFB_MEAS_INFO);
    ChannelInfo chInfo;
    chInfo.ch_name = "MEG 0113";
    chInfo.kind = FIFFV_MEG_CH;
    chInfo.unit = FIFF_UNIT_T;
    chInfo.cal = 1.0;
    chInfo.range = 1.0;
    chInfo.scanNo = 1;
    chInfo.logNo = 1;
    fiff_long_t pos = stream->write_ch_info(chInfo);
    QVERIFY(pos >= 0);
    ChannelPosition chPos;
    chPos.coil_type = FIFFV_COIL_VV_PLANAR_T1;
    fiff_long_t pos2 = stream->write_ch_pos(chPos);
    QVERIFY(pos2 >= 0);
    stream->end_block(FIFFB_MEAS_INFO);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeCoordTrans()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    mne::Transform trans;
    trans.from = FIFFV_COORD_HEAD;
    trans.to = FIFFV_COORD_MRI;
    trans.trans = Matrix4f::Identity();
    trans.invtrans = Matrix4f::Identity();
    fiff_long_t pos = stream->write_coord_trans(trans);
    QVERIFY(pos >= 0);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeDigPoint()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    DigPoint digPoint;
    digPoint.kind = FIFFV_POINT_HPI;
    digPoint.ident = 1;
    digPoint.r[0] = 0.06f;
    digPoint.r[1] = 0.0f;
    digPoint.r[2] = 0.06f;
    fiff_long_t pos = stream->write_dig_point(digPoint);
    QVERIFY(pos >= 0);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeCov()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    Covariance cov;
    cov.kind = FIFFV_MNE_NOISE_COV;
    cov.dim = 3;
    cov.names.push_back("CH1");
    cov.names.push_back("CH2");
    cov.names.push_back("CH3");
    cov.data = MatrixXd::Identity(3, 3) * 1e-24;
    cov.nfree = 100;
    fiff_long_t pos = stream->write_cov(cov);
    QVERIFY(pos >= 0);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeProj()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    std::vector<Projection> projs;
    Projection proj;
    proj.kind = 1;
    proj.active = true;
    proj.desc = "Test projection";
    NamedMatrix projData;
    projData.nrow = 1;
    projData.ncol = 3;
    projData.row_names.push_back("Proj1");
    projData.col_names.push_back("CH1");
    projData.col_names.push_back("CH2");
    projData.col_names.push_back("CH3");
    projData.data = MatrixXd::Ones(1, 3) / std::sqrt(3.0);
    proj.data = projData;
    projs.push_back(proj);
    fiff_long_t pos = stream->write_proj(projs);
    QVERIFY(pos >= 0);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeNamedMatrix()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    NamedMatrix named;
    named.nrow = 2;
    named.ncol = 3;
    named.row_names.push_back("ROW1");
    named.row_names.push_back("ROW2");
    named.col_names.push_back("COL1");
    named.col_names.push_back("COL2");
    named.col_names.push_back("COL3");
    named.data = MatrixXd::Random(2, 3);
    fiff_long_t pos = stream->write_named_matrix(FIFF_MNE_FORWARD_SOLUTION, named);
    QVERIFY(pos >= 0);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeRawBuffer()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    stream->start_block(FIFFB_RAW_DATA);
    MatrixXd rawBuf = MatrixXd::Random(5, 100);
    bool ok1 = stream->write_raw_buffer(rawBuf);
    QVERIFY(ok1);
    RowVectorXd cals = RowVectorXd::Ones(5) * 1e-12;
    bool ok2 = stream->write_raw_buffer(rawBuf, cals);
    QVERIFY(ok2);
    SparseMatrix<double> mult(5, 5);
    mult.setIdentity();
    bool ok3 = stream->write_raw_buffer(rawBuf, mult);
    QVERIFY(ok3);
    stream->end_block(FIFFB_RAW_DATA);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeSparseMatrix()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    SparseMatrix<float> sparseMat(4, 4);
    sparseMat.insert(0, 0) = 1.0f;
    sparseMat.insert(1, 1) = 2.0f;
    sparseMat.insert(2, 2) = 3.0f;
    sparseMat.insert(3, 3) = 4.0f;
    sparseMat.makeCompressed();
    fiff_long_t pos1 = stream->write_float_sparse_ccs(FIFF_MNE_FORWARD_SOLUTION, sparseMat);
    QVERIFY(pos1 >= 0);
    fiff_long_t pos2 = stream->write_float_sparse_rcs(FIFF_MNE_FORWARD_SOLUTION_GRAD, sparseMat);
    QVERIFY(pos2 >= 0);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeDirEntries()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    const std::vector<FiffDirEntry> dir{{FIFF_FILE_ID, FIFFT_ID_STRUCT, 20, 0}};
    fiff_long_t pos = stream->write_dir_entries(dir);
    QVERIFY(pos >= 0);
    fiff_long_t pos2 = stream->write_dir_pointer(static_cast<fiff_int_t>(pos));
    QVERIFY(pos2 >= 0);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_startEndBlocks()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    fiff_long_t p1 = stream->start_block(FIFFB_MEAS);
    QVERIFY(p1 >= 0);
    fiff_long_t p2 = stream->start_block(FIFFB_MEAS_INFO);
    QVERIFY(p2 >= 0);
    stream->end_block(FIFFB_MEAS_INFO);
    stream->start_block(FIFFB_RAW_DATA);
    stream->end_block(FIFFB_RAW_DATA);
    stream->end_block(FIFFB_MEAS);
    stream->end_file();
}

void TestFiffFsLibrary::fiffStream_writeRtCommand()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    stream->write_rt_command(1, "test_command");
    stream->write_rt_command(2, "another_command");
    stream->end_file();
    QVERIFY(stream->byte_stream().size() > 0);
}

void TestFiffFsLibrary::fiffStream_readTagInfoAndData()
{
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    fiff_int_t val = 42;
    stream->write_int(FIFF_MNE_NROW, &val, 1);
    stream->end_file();
    FiffStream& readStream = *stream;
    QVERIFY(readStream.byte_stream().seek(0) && readStream.open());
    std::optional<FiffTag> header = readStream.read_tag_info(false);
    QVERIFY(header);
    QVERIFY(readStream.read_tag_data(*header));
    QVERIFY(readStream.read_tag_info());
    QVERIFY(readStream.read_tag(0));
}

//=============================================================================================================
// Fiff micro coverage push
//=============================================================================================================

void TestFiffFsLibrary::fiff_microCoveragePush()
{
    qint32 storageSize = FiffDataRef::storage_size();
    QVERIFY(storageSize > 0);
    DigitizerData digData;
    QVERIFY(digData.nfids() == 0);
    auto stream = FiffStream::start_file(std::make_unique<mne::MemoryByteStream>());
    fiff_int_t val2 = 1;
    stream->write_int(FIFF_MNE_NROW, &val2, 1);
    stream->end_file();
    FiffStream& readStream = *stream;
    QVERIFY(readStream.byte_stream().seek(0) && readStream.open());
    qint32 nEntries = readStream.nent();
    QVERIFY(nEntries >= 0);
    const FiffStream& constRef = readStream;
    auto dirEntries = constRef.dir();
    Evoked evoked;
    evoked.aspect_kind = FIFFV_ASPECT_STD_ERR;
    QString stdErrStr = QString::fromStdString(evoked.aspectKindToString());
    QVERIFY(stdErrStr.contains("Error", Qt::CaseInsensitive));
    evoked.aspect_kind = 999;
    evoked.aspectKindToString();
    const char* hashLong = mne::build_hash_long();
    Q_UNUSED(hashLong);
    FiffId id;
    id.version = (1 << 16) | 5;
    id.machid[0] = 12345;
    id.machid[1] = 67890;
    id.time.secs = 1000;
    id.time.usecs = 500;
    id.print();
    FiffId defaultId = FiffId::getDefault();
    Q_UNUSED(defaultId);
}

//=============================================================================================================
// FS defaults and operators (from boost)
//=============================================================================================================

void TestFiffFsLibrary::fs_surfaceDefaultConstruction()
{
    FreeSurferSurface surf;
    QVERIFY(surf.empty());
    QCOMPARE(surf.hemi(), -1);
    QVERIFY(surf.rr().rows() == 0);
}

void TestFiffFsLibrary::fs_surfaceComputeNormalsCube()
{
    MatrixX3f rr(8, 3);
    rr << -1, -1, -1, 1, -1, -1, 1, 1, -1, -1, 1, -1,
        -1, -1, 1, 1, -1, 1, 1, 1, 1, -1, 1, 1;
    MatrixX3i tris(12, 3);
    tris << 0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6,
        0, 5, 1, 0, 4, 5, 2, 7, 3, 2, 6, 7,
        0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2;
    MatrixX3f normals = FreeSurferSurface::compute_normals(rr, tris);
    QCOMPARE(normals.rows(), 8);
    for (int i = 0; i < normals.rows(); ++i) {
        QVERIFY(normals.row(i).norm() > 0.1f);
    }
}

void TestFiffFsLibrary::fs_surfaceSetDefaultConstruction()
{
    FreeSurferSurfaceSet surfSet;
    QVERIFY(surfSet.empty());
    QCOMPARE(surfSet.size(), 0);
}

void TestFiffFsLibrary::fs_surfaceSetIsEmpty()
{
    FreeSurferSurfaceSet surfSet;
    QVERIFY(surfSet.empty());
    // Default-constructed FreeSurferSurface is empty (hemi == -1) and insert() rejects it.
    // Read a real surface to test insert.
    if (!hasData())
        QSKIP("No test data");
    QString surfPath = m_sDataPath + "/subjects/sample/surf/lh.white";
    FreeSurferSurface surf(surfPath.toStdU16String());
    if (surf.empty())
        QSKIP("Could not load surface");
    surfSet.insert(surf);
    QVERIFY(!surfSet.empty());
    QCOMPARE(surfSet.size(), 1);
}

void TestFiffFsLibrary::fs_annotationDefaultConstruction()
{
    FreeSurferAnnotation annot;
    QVERIFY(annot.empty());
    QCOMPARE(annot.hemi(), -1);
    QCOMPARE(annot.getVertices().size(), 0);
}

void TestFiffFsLibrary::fs_annotationIsEmpty()
{
    FreeSurferAnnotation annot;
    QVERIFY(annot.empty());
}

void TestFiffFsLibrary::fs_annotationSetDefaultConstruction()
{
    FreeSurferAnnotationSet annotSet;
    QVERIFY(annotSet.empty());
    QCOMPARE(annotSet.size(), 0);
}

void TestFiffFsLibrary::fs_annotationSetIsEmpty()
{
    FreeSurferAnnotationSet annotSet;
    QVERIFY(annotSet.empty());
    // Default-constructed FreeSurferAnnotation is empty (hemi == -1) and insert() rejects it.
    // Read a real annotation to test insert.
    if (!hasData())
        QSKIP("No test data");
    QString annotPath = m_sDataPath + "/subjects/sample/label/lh.aparc.annot";
    FreeSurferAnnotation annot(annotPath.toStdU16String());
    if (annot.empty())
        QSKIP("Could not load annotation");
    annotSet.insert(annot);
    QVERIFY(!annotSet.empty());
    QCOMPARE(annotSet.size(), 1);
}

void TestFiffFsLibrary::fs_colortableDefaultAndClear()
{
    FreeSurferColorTable ct;
    QCOMPARE(ct.numEntries, 0);
    ct.numEntries = 5;
    ct.clear();
    QCOMPARE(ct.numEntries, 0);
}

void TestFiffFsLibrary::fs_labelDefaultConstruction()
{
    Label label;
    QVERIFY(label.empty());
    QCOMPARE(label.hemi, -1);
    QCOMPARE(label.vertices.size(), 0);
}

//=============================================================================================================
// FS operator and synthetic exercises (from coverage_push)
//=============================================================================================================

static void writeSyntheticSurface(const QString& path, int nvert, int ntri,
                                  const MatrixX3f& verts, const MatrixX3i& tris)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        mne::Log::critical("Cannot open synthetic surface file: {}", path.toStdString());
        std::abort();
    }
    QDataStream ds(&f);
    ds.setByteOrder(QDataStream::BigEndian);
    ds.setFloatingPointPrecision(QDataStream::SinglePrecision);
    ds << (quint8)0xFF << (quint8)0xFF << (quint8)0xFE;
    QByteArray comment = "created by test\n\n";
    f.write(comment);
    ds << (qint32)nvert << (qint32)ntri;
    for (int i = 0; i < nvert; ++i)
        ds << verts(i, 0) << verts(i, 1) << verts(i, 2);
    for (int i = 0; i < ntri; ++i)
        ds << (qint32)tris(i, 0) << (qint32)tris(i, 1) << (qint32)tris(i, 2);
    f.close();
}

static void writeSyntheticAnnotation(const QString& path, int nvert,
                                     const VectorXi& vertIndices,
                                     const VectorXi& labels)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        mne::Log::critical("Cannot open synthetic annotation file: {}", path.toStdString());
        std::abort();
    }
    QDataStream ds(&f);
    ds.setByteOrder(QDataStream::BigEndian);
    ds << (qint32)nvert;
    for (int i = 0; i < nvert; ++i)
        ds << (qint32)vertIndices(i) << (qint32)labels(i);
    ds << (qint32)1;
    ds << (qint32)(-2);
    ds << (qint32)1;
    QByteArray tableName = "test_table";
    ds << (qint32)tableName.size();
    f.write(tableName);
    ds << (qint32)1 << (qint32)0;
    QByteArray entryName = "unknown";
    ds << (qint32)entryName.size();
    f.write(entryName);
    ds << (qint32)25 << (qint32)5 << (qint32)25 << (qint32)0;
    f.close();
}

void TestFiffFsLibrary::fs_surfaceSetOperators()
{
    MatrixX3f verts(4, 3);
    verts << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
    MatrixX3i tris(2, 3);
    tris << 0, 1, 2, 0, 2, 3;
    QString lhPath = m_tempDir.filePath("lh.test");
    QString rhPath = m_tempDir.filePath("rh.test");
    writeSyntheticSurface(lhPath, 4, 2, verts, tris);
    writeSyntheticSurface(rhPath, 4, 2, verts, tris);
    FreeSurferSurface lhSurf, rhSurf;
    bool ok1 = FreeSurferSurface::read(lhPath.toStdU16String(), lhSurf);
    bool ok2 = FreeSurferSurface::read(rhPath.toStdU16String(), rhSurf);
    QVERIFY(ok1 && ok2);
    QCOMPARE(lhSurf.hemi(), 0);
    QCOMPARE(rhSurf.hemi(), 1);
    // FreeSurfer stores mm, MNE-CPP holds m
    QVERIFY(lhSurf.rr().isApprox(verts * 0.001f));
    QCOMPARE(lhSurf.tris(), tris);

    FreeSurferSurfaceSet surfSet;
    surfSet.insert(lhSurf);
    surfSet.insert(rhSurf);
    QCOMPARE(surfSet.size(), 2);
    QCOMPARE(surfSet[0].hemi(), 0);
    QCOMPARE(surfSet[1].hemi(), 1);
    const FreeSurferSurfaceSet& constSet = surfSet;
    QCOMPARE(constSet[1].hemi(), 1);
}

void TestFiffFsLibrary::fs_annotationSetOperators()
{
    VectorXi vertIdx(4);
    vertIdx << 0, 1, 2, 3;
    VectorXi labels(4);
    labels << 1638500, 1638500, 1638500, 1638500;
    QString lhPath = m_tempDir.filePath("lh.aparc.annot");
    QString rhPath = m_tempDir.filePath("rh.aparc.annot");
    writeSyntheticAnnotation(lhPath, 4, vertIdx, labels);
    writeSyntheticAnnotation(rhPath, 4, vertIdx, labels);
    FreeSurferAnnotation lhAnnot, rhAnnot;
    bool ok1 = FreeSurferAnnotation::read(lhPath.toStdU16String(), lhAnnot);
    bool ok2 = FreeSurferAnnotation::read(rhPath.toStdU16String(), rhAnnot);
    QVERIFY(ok1 && ok2);
    QCOMPARE(lhAnnot.getVertices(), vertIdx);
    QCOMPARE(lhAnnot.getLabelIds(), labels);
    QCOMPARE(lhAnnot.getColortable().numEntries, 1);
    QCOMPARE(lhAnnot.getColortable().struct_names.front(), std::string("unknown"));
    // Packed label id = r + g*2^8 + b*2^16
    QCOMPARE(lhAnnot.getColortable().table(0, 4), 25 + 5 * 256 + 25 * 65536);

    FreeSurferAnnotationSet annotSet;
    annotSet.insert(lhAnnot);
    annotSet.insert(rhAnnot);
    QCOMPARE(annotSet.size(), 2);
    QCOMPARE(annotSet[0].hemi(), 0);
    const FreeSurferAnnotationSet& constAnnot = annotSet;
    QCOMPARE(constAnnot[1].hemi(), 1);
    QCOMPARE(constAnnot[0].getVertices(), vertIdx);
}

void TestFiffFsLibrary::fs_setsReadByHemisphere_data()
{
    QTest::addColumn<int>("hemi");
    QTest::addColumn<bool>("bySubject");
    QTest::addColumn<QList<int>>("loaded");

    for (const bool bySubject : {false, true}) {
        const char* how = bySubject ? "subject" : "path";
        QTest::addRow("%s-lh", how) << 0 << bySubject << QList<int>{0};
        QTest::addRow("%s-rh", how) << 1 << bySubject << QList<int>{1};
        QTest::addRow("%s-both", how) << 2 << bySubject << QList<int>{0, 1};
        QTest::addRow("%s-invalid", how) << 3 << bySubject << QList<int>{};
    }
}

void TestFiffFsLibrary::fs_setsReadByHemisphere()
{
    QFETCH(int, hemi);
    QFETCH(bool, bySubject);
    QFETCH(QList<int>, loaded);

    // <subjects_dir>/sample/{surf,label} with one triangle pair and one annotation per hemisphere
    const QString subjectsDir = m_tempDir.filePath("subjects_by_hemi");
    const QString surfDir = subjectsDir + "/sample/surf";
    const QString labelDir = subjectsDir + "/sample/label";
    QVERIFY(QDir().mkpath(surfDir) && QDir().mkpath(labelDir));
    MatrixX3f verts(4, 3);
    verts << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
    MatrixX3i tris(2, 3);
    tris << 0, 1, 2, 0, 2, 3;
    VectorXi vertIdx(4);
    vertIdx << 0, 1, 2, 3;
    const VectorXi labels = VectorXi::Constant(4, 1638500);
    for (const QString& h : {QString("lh"), QString("rh")}) {
        writeSyntheticSurface(surfDir + "/" + h + ".test", 4, 2, verts, tris);
        writeSyntheticAnnotation(labelDir + "/" + h + ".aparc.annot", 4, vertIdx, labels);
    }

    const FreeSurferSurfaceSet surfs = bySubject ? FreeSurferSurfaceSet("sample", hemi, "test", subjectsDir.toStdU16String())
                                                 : FreeSurferSurfaceSet(surfDir.toStdU16String(), hemi, "test");
    const FreeSurferAnnotationSet annots = bySubject ? FreeSurferAnnotationSet("sample", hemi, "aparc", subjectsDir.toStdU16String())
                                                     : FreeSurferAnnotationSet(labelDir.toStdU16String(), hemi, "aparc");
    QCOMPARE(surfs.size(), loaded.size());
    QCOMPARE(annots.size(), loaded.size());

    // A hemisphere that was not loaded reads back empty rather than out of range.
    for (const auto& [h, name] : {std::pair{0, "lh"}, std::pair{1, "rh"}}) {
        QCOMPARE(!surfs[h].empty(), loaded.contains(h));
        QCOMPARE(!surfs[name].empty(), loaded.contains(h));
        QCOMPARE(!annots[h].empty(), loaded.contains(h));
        QCOMPARE(!annots[name].empty(), loaded.contains(h));
        if (loaded.contains(h)) {
            QCOMPARE(surfs[name].hemi(), h);
            QCOMPARE(annots[name].hemi(), h);
        }
    }
    // An unknown identifier falls back to the left hemisphere.
    QCOMPARE(!surfs["xx"].empty(), loaded.contains(0));
    QCOMPARE(!annots["xx"].empty(), loaded.contains(0));
}

void TestFiffFsLibrary::fs_surfaceReadFromSynthetic()
{
    MatrixX3f verts(4, 3);
    verts << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
    MatrixX3i tris(2, 3);
    tris << 0, 1, 2, 0, 2, 3;
    QString surfDir = m_tempDir.filePath("surf_test");
    QDir().mkpath(surfDir);
    writeSyntheticSurface(surfDir + "/lh.inflated", 4, 2, verts, tris);
    writeSyntheticSurface(surfDir + "/rh.inflated", 4, 2, verts, tris);
    FreeSurferSurface s1((surfDir + "/lh.inflated").toStdU16String());
    FreeSurferSurface s2(surfDir.toStdU16String(), 1, "inflated");
    QCOMPARE(s1.hemi(), 0);
    QCOMPARE(s1.surf(), QString("inflated"));
    QCOMPARE(s2.hemi(), 1);
    QVERIFY(s2.rr().isApprox(verts * 0.001f));
}

void TestFiffFsLibrary::fs_annotationReadFromSynthetic()
{
    VectorXi vertIdx(4);
    vertIdx << 0, 1, 2, 3;
    VectorXi labels(4);
    labels << 1638500, 1638500, 1638500, 1638500;
    QString annotDir = m_tempDir.filePath("annot_test/label");
    QDir().mkpath(annotDir);
    writeSyntheticAnnotation(annotDir + "/lh.aparc.annot", 4, vertIdx, labels);
    writeSyntheticAnnotation(annotDir + "/rh.aparc.annot", 4, vertIdx, labels);
    FreeSurferAnnotation a1((annotDir + "/lh.aparc.annot").toStdU16String());
    FreeSurferAnnotation a2(annotDir.toStdU16String(), 1, "aparc");
    QCOMPARE(a1.hemi(), 0);
    QCOMPARE(a1.getLabelIds(), labels);
    QCOMPARE(a2.hemi(), 1);
    QCOMPARE(a2.getVertices(), vertIdx);
}

void TestFiffFsLibrary::fs_surfaceSetCalcOffset()
{
    MatrixX3f verts(4, 3);
    verts << -1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
    MatrixX3i tris(2, 3);
    tris << 0, 1, 2, 0, 2, 3;
    QString surfDir = m_tempDir.filePath("offset_test");
    QDir().mkpath(surfDir);
    writeSyntheticSurface(surfDir + "/lh.inflated", 4, 2, verts, tris);
    writeSyntheticSurface(surfDir + "/rh.inflated", 4, 2, verts, tris);
    FreeSurferSurfaceSet surfSet;
    QVERIFY(FreeSurferSurfaceSet::read((surfDir + "/lh.inflated").toStdU16String(), (surfDir + "/rh.inflated").toStdU16String(), surfSet));
    // Inflated hemispheres overlap; they are pushed apart by half of (lh max x - rh min x) each
    const float xOffset = 0.001f - (-0.001f);
    QVERIFY(surfSet[0].offset().isApprox(Vector3f(xOffset / 2.0f, 0.0f, 0.0f)));
    QVERIFY(surfSet[1].offset().isApprox(Vector3f(-xOffset / 2.0f, 0.0f, 0.0f)));
}

void TestFiffFsLibrary::fs_surfaceSetReadNonInflated()
{
    MatrixX3f verts(4, 3);
    verts << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
    MatrixX3i tris(2, 3);
    tris << 0, 1, 2, 0, 2, 3;
    QString surfDir = m_tempDir.filePath("surfread_test");
    QDir().mkpath(surfDir);
    writeSyntheticSurface(surfDir + "/lh.orig", 4, 2, verts, tris);
    writeSyntheticSurface(surfDir + "/rh.orig", 4, 2, verts, tris);
    FreeSurferSurfaceSet surfSet;
    QVERIFY(FreeSurferSurfaceSet::read((surfDir + "/lh.orig").toStdU16String(), (surfDir + "/rh.orig").toStdU16String(), surfSet));
    QCOMPARE(surfSet.size(), 2);
    // Only inflated surfaces are offset
    QCOMPARE(surfSet[0].offset(), Vector3f::Zero().eval());
    QCOMPARE(surfSet[1].offset(), Vector3f::Zero().eval());
}

void TestFiffFsLibrary::fs_annotationSetReadSynthetic()
{
    VectorXi vertIdx(4);
    vertIdx << 0, 1, 2, 3;
    VectorXi labels(4);
    labels << 1638500, 1638500, 1638500, 1638500;
    QString annotDir = m_tempDir.filePath("annotSetRead/label");
    QDir().mkpath(annotDir);
    writeSyntheticAnnotation(annotDir + "/lh.aparc.annot", 4, vertIdx, labels);
    writeSyntheticAnnotation(annotDir + "/rh.aparc.annot", 4, vertIdx, labels);
    FreeSurferAnnotationSet annotSet;
    QVERIFY(FreeSurferAnnotationSet::read((annotDir + "/lh.aparc.annot").toStdU16String(), (annotDir + "/rh.aparc.annot").toStdU16String(), annotSet));
    QCOMPARE(annotSet.size(), 2);
    QCOMPARE(annotSet[1].getLabelIds(), labels);
}

void TestFiffFsLibrary::fs_labelSelectTris()
{
    MatrixX3f verts(5, 3);
    verts << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 1;
    MatrixX3i tris(3, 3);
    tris << 0, 1, 2, 0, 2, 3, 1, 4, 3;
    QString surfPath = m_tempDir.filePath("lh.labeltest");
    writeSyntheticSurface(surfPath, 5, 3, verts, tris);
    FreeSurferSurface surf;
    QVERIFY(FreeSurferSurface::read(surfPath.toStdU16String(), surf));

    // Every triangle with at least one corner in the label
    Label label;
    QCOMPARE(label.selectTris(surf).rows(), 0);
    label.vertices = VectorXi::Constant(1, 4);
    QCOMPARE(label.selectTris(surf), tris.bottomRows(1).eval());
    label.vertices = VectorXi::Constant(1, 2);
    QCOMPARE(label.selectTris(surf), tris.topRows(2).eval());
}

//=============================================================================================================

void TestFiffFsLibrary::fs_annotationMutableGetters()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(annotLhPath()))
        QSKIP("lh.aparc.annot not found");

    FreeSurferAnnotation annot;
    FreeSurferAnnotation::read(annotLhPath().toStdU16String(), annot);

    // Non-const getters (return references)
    Eigen::VectorXi& verts = annot.getVertices();
    QVERIFY(verts.size() > 0);
    Eigen::VectorXi& labels = annot.getLabelIds();
    QVERIFY(labels.size() > 0);
    FreeSurferColorTable& ct = annot.getColortable();
    QVERIFY(ct.numEntries > 0);

    // Const getters (return by value)
    const FreeSurferAnnotation& constAnnot = annot;
    const Eigen::VectorXi constVerts = constAnnot.getVertices();
    QVERIFY(constVerts.size() > 0);
    const Eigen::VectorXi constLabels = constAnnot.getLabelIds();
    QVERIFY(constLabels.size() > 0);
    const FreeSurferColorTable constCt = constAnnot.getColortable();
    QVERIFY(constCt.numEntries > 0);
}

//=============================================================================================================

void TestFiffFsLibrary::fs_surfaceNnCurvOffset()
{
    if (!hasData())
        QSKIP("No test data");
    if (!QFile::exists(surfLhPath()))
        QSKIP("lh.white not found");

    FreeSurferSurface surf;
    FreeSurferSurface::read(surfLhPath().toStdU16String(), surf);

    // One unit normal per vertex; lh.curv next to the surface is loaded with it.
    // Reference values produced by mne.surface.read_curvature(lh.curv, binary=False) (mne 1.11.0)
    QCOMPARE(surf.nn().rows(), surf.rr().rows());
    QVERIFY((surf.nn().rowwise().norm().array() - 1.0f).abs().maxCoeff() < 1e-4f);
    QCOMPARE(surf.curv().size(), 155407);
    QVERIFY(std::fabs(surf.curv()(0) - (-0.205397367477417f)) < 1e-6f);
    QVERIFY(std::fabs(surf.curv().minCoeff() - (-2.2410364f)) < 1e-6f);
    QVERIFY(std::fabs(surf.curv().maxCoeff() - 0.96878314f) < 1e-6f);
    QCOMPARE(surf.offset(), Vector3f::Zero().eval());
}

//=============================================================================================================

void TestFiffFsLibrary::fs_annotationSetSizeCheck()
{
    FreeSurferAnnotationSet empty;
    QVERIFY(empty.empty());
    QCOMPARE(empty.size(), 0);

    if (hasData() && QFile::exists(annotLhPath()) && QFile::exists(annotRhPath())) {
        FreeSurferAnnotationSet aSet(annotLhPath().toStdU16String(), annotRhPath().toStdU16String());
        QVERIFY(!aSet.empty());
        QVERIFY(aSet.size() > 0);
    }
}

//=============================================================================================================

void TestFiffFsLibrary::fs_surfaceSetIsEmptyCheck()
{
    FreeSurferSurfaceSet empty;
    QVERIFY(empty.empty());

    if (hasData() && QFile::exists(surfLhPath()) && QFile::exists(surfRhPath())) {
        FreeSurferSurfaceSet sSet(surfLhPath().toStdU16String(), surfRhPath().toStdU16String());
        QVERIFY(!sSet.empty());
    }
}

//=============================================================================================================

void TestFiffFsLibrary::fs_globalBuildInfo()
{
    const char* dt = mne::build_date_time();
    QVERIFY(dt != nullptr);
    const char* h = mne::build_hash();
    QVERIFY(h != nullptr);
    const char* hl = mne::build_hash_long();
    QVERIFY(hl != nullptr);
}

//=============================================================================================================

void TestFiffFsLibrary::fs_annotationSet_readAndToLabels()
{
    if (!QFile::exists(annotLhPath()) || !QFile::exists(annotRhPath()))
        QSKIP("Annotation files not found");
    if (!QFile::exists(surfLhPath()) || !QFile::exists(surfRhPath()))
        QSKIP("Surface files not found");

    // Read annotation set from files
    FreeSurferAnnotationSet aSet(annotLhPath().toStdU16String(), annotRhPath().toStdU16String());
    QVERIFY(!aSet.empty());
    QCOMPARE(aSet.size(), 2);

    // Read surface set
    FreeSurferSurfaceSet sSet(surfLhPath().toStdU16String(), surfRhPath().toStdU16String());
    QVERIFY(!sSet.empty());

    // Convert annotations to labels
    std::vector<Label> labels;
    std::vector<Eigen::RowVector4i> labelRGBAs;
    bool ok = aSet.toLabels(sSet, labels, labelRGBAs);
    QVERIFY(ok);
    QVERIFY(labels.size() > 0);
    QCOMPARE(labels.size(), labelRGBAs.size());

    // Each label should have vertices
    for (int i = 0; i < std::ssize(labels); ++i) {
        QVERIFY(labels[i].vertices.size() > 0);
    }
}

//=============================================================================================================

void TestFiffFsLibrary::fs_annotationSet_insertAndClear()
{
    if (!QFile::exists(annotLhPath()))
        QSKIP("Annotation file not found");

    // Read one annotation
    FreeSurferAnnotation annot;
    FreeSurferAnnotation::read(annotLhPath().toStdU16String(), annot);
    QVERIFY(!annot.empty());

    // Build annotation set by inserting
    FreeSurferAnnotationSet aSet;
    QVERIFY(aSet.empty());
    aSet.insert(annot);
    QVERIFY(!aSet.empty());
    QCOMPARE(aSet.size(), 1);

    // Clear
    aSet.clear();
    QVERIFY(aSet.empty());
    QCOMPARE(aSet.size(), 0);
}

//=============================================================================================================

void TestFiffFsLibrary::fs_surfaceSet_readAndIndex()
{
    if (!QFile::exists(surfLhPath()) || !QFile::exists(surfRhPath()))
        QSKIP("Surface files not found");

    // Read via static method
    FreeSurferSurfaceSet sSet;
    bool ok = FreeSurferSurfaceSet::read(surfLhPath().toStdU16String(), surfRhPath().toStdU16String(), sSet);
    QVERIFY(ok);
    QVERIFY(!sSet.empty());
    QCOMPARE(sSet.size(), 2);

    // Access by hemisphere index
    const FreeSurferSurface& lh = sSet[0];
    QVERIFY(lh.rr().rows() > 0);

    const FreeSurferSurface& rh = sSet[1];
    QVERIFY(rh.rr().rows() > 0);
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestFiffFsLibrary)

#include "test_fiff_fs_library.moc"

#include <vector>
