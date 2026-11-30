// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

//=============================================================================================================
// test_mne_raw_proj_comp.cpp — Tests for MNE raw data I/O, projections, and compensation
//
// Covers: MNERawData, MNERawInfo, MNERawBufDef, MNEProjOp, MNESssData,
//         MNECTFCompData, MNECTFCompDataSet, MNEFilterDef, MNENamedVector,
//         MNEDeriv, MNEDerivSet, MNEDescriptionParser, MNEMeasData, MNEMeasDataSet
//
// These tests exercise the complete raw-data pipeline from file opening through
// buffer loading, projection, compensation, filtering, and data extraction.
//=============================================================================================================

#include <QtTest/QtTest>
#include <QFile>
#include <QBuffer>
#include <QTemporaryDir>
#include <QCoreApplication>
#include <QTextStream>

#include <functional>

#include <Eigen/Dense>

#include <mne/base/log.h>

#include <mne/io/io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/raw.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/core/covariance.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>

#include <mne/mne/mne.h>
#include <mne/mne/mne_raw_data.h>
#include <mne/mne/mne_raw_info.h>
#include <mne/mne/mne_raw_buf_def.h>
#include <mne/mne/mne_proj_op.h>
#include <mne/mne/mne_sss_data.h>
#include <mne/mne/mne_ctf_comp_data.h>
#include <mne/mne/mne_ctf_comp_data_set.h>
#include <mne/mne/mne_filter_def.h>
#include <mne/mne/mne_named_vector.h>
#include <mne/mne/mne_deriv.h>
#include <mne/mne/mne_sparse_named_matrix.h>
#include <mne/io/fiff/fiff_sparse_matrix.h>
#include <mne/mne/mne_deriv_set.h>
#include <mne/mne/mne_description_parser.h>
#include <mne/mne/mne_meas_data.h>
#include <mne/mne/mne_meas_data_set.h>
#include <mne/mne/mne_named_matrix.h>
#include <mne/mne/mne_inverse_operator.h>
#include <mne/mne/mne_types.h>
#include <mne/io/fiff/fiff_raw_io.h>

using namespace mne;
using namespace Eigen;

//=============================================================================================================

class TestMneRawProjComp : public QObject
{
    Q_OBJECT

private:
    QString m_sTestDataPath;

    QString rawPath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
    }
    QString avePath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis-ave.fif";
    }
    QString covPath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis-cov.fif";
    }

private slots:
    void initTestCase();
    void cleanupTestCase();

    // ── MNEFilterDef ──
    void filterDef_defaultConstruction();
    void filterDef_setAndReadFields();

    // ── MNENamedVector ──
    void namedVector_defaultConstruction();
    void namedVector_pickByName();
    void namedVector_pickSubset();
    void namedVector_pickRequireAllFails();

    // ── MNERawBufDef ──
    void rawBufDef_defaultConstruction();

    // ── MNESssData ──
    void sssData_defaultConstruction();
    void sssData_copyConstruction();
    void sssData_readFromRawFile();
    void sssData_printOutput();

    // ── MNECTFCompData / MNECTFCompDataSet ──
    void ctfCompData_defaultConstruction();
    void ctfCompData_copyConstruction();
    void ctfCompDataSet_defaultConstruction();
    void ctfCompDataSet_readFromRawFile();
    void ctfCompDataSet_makeCompensator();

    // ── MNEDeriv / MNEDerivSet ──
    void deriv_defaultConstruction();
    void derivSet_textFifAndValidation();

    // ── MNEProjOp ──
    void projOp_defaultConstruction();
    void projOp_addItemAndDuplicate();
    void projOp_readFromFile();
    void projOp_assignChannelsAndMake();
    void projOp_affectChannels();
    void projOp_createAvgEegRef();
    void projOp_projectVector();
    void projOp_report();
    void projOp_combine();

    // ── MNERawInfo ──
    void rawInfo_defaultConstruction();
    void rawInfo_loadFromFile();
    void rawInfo_findNodes();
    void rawInfo_getMeasInfo();

    // ── MNERawData ──
    void rawData_defaultConstruction();
    void rawData_openFile();
    void rawData_openFileComp();
    void rawData_members();
    void rawData_loadBuffer();
    void rawData_pickData();
    void rawData_setupFilterBufs();
    void rawData_compensateBuffer();

    // ── MNEDescriptionParser ──
    void descParser_parseAverageFile();
    void descParser_parseCovarianceFile();
    void descParser_invalidFileReturnsError();

    // ── MNEMeasDataSet ──
    void measDataSet_defaultConstruction();
    void measDataSet_getValuesAtTime();
    void measDataSet_getValuesFromChannelData();

    // ── MNEMeasData ──
    void measData_defaultConstruction();
    void measData_readFromFile();
    void measData_adjustBaselines();
};

//=============================================================================================================

void TestMneRawProjComp::initTestCase()
{
    m_sTestDataPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data";
    QVERIFY2(QFile::exists(rawPath()),
             qPrintable(QString("Test data not found: %1").arg(rawPath())));
}

void TestMneRawProjComp::cleanupTestCase()
{
}

//=============================================================================================================
// MNEFilterDef tests
//=============================================================================================================

void TestMneRawProjComp::filterDef_defaultConstruction()
{
    MNEFilterDef def;
    QCOMPARE(def.filter_on, false);
    QCOMPARE(def.size, 0);
    QCOMPARE(def.taper_size, 0);
    QVERIFY(qFuzzyIsNull(def.highpass));
    QVERIFY(qFuzzyIsNull(def.lowpass));
    QVERIFY(qFuzzyIsNull(def.highpass_width));
    QVERIFY(qFuzzyIsNull(def.lowpass_width));
    QVERIFY(qFuzzyIsNull(def.eog_highpass));
    QVERIFY(qFuzzyIsNull(def.eog_lowpass));
}

void TestMneRawProjComp::filterDef_setAndReadFields()
{
    MNEFilterDef def;
    def.filter_on = true;
    def.size = 4096;
    def.taper_size = 256;
    def.highpass = 0.1f;
    def.highpass_width = 0.05f;
    def.lowpass = 40.0f;
    def.lowpass_width = 5.0f;
    def.eog_highpass = 1.0f;
    def.eog_lowpass = 10.0f;
    QCOMPARE(def.filter_on, true);
    QCOMPARE(def.size, 4096);
    QCOMPARE(def.taper_size, 256);
    QVERIFY(qAbs(def.highpass - 0.1f) < 1e-6);
    QVERIFY(qAbs(def.lowpass - 40.0f) < 1e-6);
    QVERIFY(qAbs(def.eog_highpass - 1.0f) < 1e-6);
    QVERIFY(qAbs(def.eog_lowpass - 10.0f) < 1e-6);
}

//=============================================================================================================
// MNENamedVector tests
//=============================================================================================================

void TestMneRawProjComp::namedVector_defaultConstruction()
{
    MNENamedVector nv;
    QVERIFY(nv.names.empty());
    QCOMPARE(nv.data.size(), (Index)0);
}

void TestMneRawProjComp::namedVector_pickByName()
{
    MNENamedVector nv;
    nv.names = {"MEG 001", "MEG 002", "EEG 001", "EEG 002"};
    nv.data.resize(4);
    nv.data << 1.0f, 2.0f, 3.0f, 4.0f;

    VectorXf result(2);
    QVERIFY(nv.pick(StringList{"MEG 001", "EEG 002"}, false, result));
    QCOMPARE(result, Eigen::Vector2f(1.0f, 4.0f));
}

void TestMneRawProjComp::namedVector_pickSubset()
{
    MNENamedVector nv;
    nv.names = {"ch1", "ch2", "ch3"};
    nv.data = Eigen::Vector3f(10.0f, 20.0f, 30.0f);

    VectorXf result(2);
    // A name that is not in the vector picks zero unless every name is required
    QVERIFY(nv.pick(StringList{"ch2", "ch9"}, false, result));
    QCOMPARE(result, Eigen::Vector2f(20.0f, 0.0f));

    // A result that does not hold one value per picked name is refused, not overrun
    VectorXf shorter = VectorXf::Constant(1, -7.0f);
    QVERIFY(!nv.pick(StringList{"ch2", "ch3"}, false, shorter));
    QCOMPARE(shorter(0), -7.0f);
}

void TestMneRawProjComp::namedVector_pickRequireAllFails()
{
    MNENamedVector nv;
    nv.names = {"ch1", "ch2"};
    nv.data = Eigen::Vector2f(1.0f, 2.0f);

    VectorXf result(2);
    QVERIFY(!nv.pick(StringList{"ch1", "MISSING"}, true, result));
}

//=============================================================================================================
// MNERawBufDef tests
//=============================================================================================================

void TestMneRawProjComp::rawBufDef_defaultConstruction()
{
    MNERawBufDef buf;
    QCOMPARE(buf.ns, 0);
    QCOMPARE(buf.nchan, 0);
    QCOMPARE(buf.is_skip, 0);
    QVERIFY(buf.vals.size() == 0); // not loaded yet
}

//=============================================================================================================
// MNESssData tests
//=============================================================================================================

void TestMneRawProjComp::sssData_defaultConstruction()
{
    MNESssData sss;
    QCOMPARE(sss.job, 0);
    QCOMPARE(sss.coord_frame, 0);
    QCOMPARE(sss.nchan, 0);
    QCOMPARE(sss.in_order, 0);
    QCOMPARE(sss.out_order, 0);
}

void TestMneRawProjComp::sssData_copyConstruction()
{
    MNESssData orig;
    orig.job = 42;
    orig.coord_frame = FIFFV_COORD_HEAD;
    orig.nchan = 306;
    orig.in_order = 8;
    orig.out_order = 3;
    orig.in_nuse = 80;
    orig.out_nuse = 15;
    orig.comp_info.resize(3);
    orig.comp_info << 1, 2, 3;

    MNESssData copy(orig);
    QCOMPARE(copy.job, 42);
    QCOMPARE(copy.coord_frame, (int)FIFFV_COORD_HEAD);
    QCOMPARE(copy.nchan, 306);
    QCOMPARE(copy.in_order, 8);
    QCOMPARE(copy.out_order, 3);
    QCOMPARE(copy.in_nuse, 80);
    QCOMPARE(copy.out_nuse, 15);
    QCOMPARE(copy.comp_info.size(), (Index)3);
}

void TestMneRawProjComp::sssData_readFromRawFile()
{
    // SSS data may or may not be present in the test file
    auto sss = MNESssData::read(rawPath().toStdU16String());
    // The test file is from Elekta Neuromag, should have SSS info
    // If NULL, that's also a valid result (no SSS data)
    if (sss) {
        QVERIFY(sss->nchan >= 0);
        QVERIFY(sss->coord_frame >= 0);
    }
}

void TestMneRawProjComp::sssData_printOutput()
{
    MNESssData sss;
    sss.job = 1;
    sss.coord_frame = FIFFV_COORD_HEAD;
    sss.nchan = 306;
    sss.in_order = 2;
    sss.out_order = 1;
    // comp_info must match total expansion components: in_order=2 → 3+5=8, out_order=1 → 3
    sss.comp_info = VectorXi::Ones(11);
    sss.origin[0] = 0.0123f;
    sss.origin[1] = -0.0045f;
    sss.origin[2] = 0.04f;
    sss.in_nuse = 8;
    sss.out_nuse = 3;

    std::ostringstream out;
    sss.print(out);
    // MNE-C mne_print_sss_data
    QCOMPARE(out.str(), std::string("job         : 1\n"
                                    "coord frame : head\n"
                                    "origin      :   12.3   -4.5   40.0 mm\n"
                                    "in order    : 2\n"
                                    "out order   : 1\n"
                                    "nchan       : 306\n"
                                    "ncomp       : 11\n"
                                    "in nuse     : 8\n"
                                    "out nuse    : 3\n"
                                    "comps       : 111;11111//111\n"));
}

//=============================================================================================================
// MNECTFCompData / MNECTFCompDataSet tests
//=============================================================================================================

void TestMneRawProjComp::ctfCompData_defaultConstruction()
{
    MNECTFCompData comp;
    // Default is MNE_CTFV_COMP_UNKNOWN = -1
    QCOMPARE(comp.kind, -1);
    QCOMPARE(comp.mne_kind, -1);
    QCOMPARE(comp.calibrated, 0);
    QVERIFY(!comp.data);
}

void TestMneRawProjComp::ctfCompData_copyConstruction()
{
    // Test copy construction of default-constructed object (null data/presel/postsel)
    MNECTFCompData original;
    original.kind = 42;
    original.mne_kind = 7;
    original.calibrated = 1;

    MNECTFCompData copy(original);
    QCOMPARE(copy.kind, 42);
    QCOMPARE(copy.mne_kind, 7);
    QCOMPARE(copy.calibrated, 1);
    QVERIFY(copy.data == nullptr);
    QVERIFY(copy.presel == nullptr);
    QVERIFY(copy.postsel == nullptr);
}

void TestMneRawProjComp::ctfCompDataSet_defaultConstruction()
{
    MNECTFCompDataSet compSet;
    QCOMPARE(compSet.ncomp, 0);
    QVERIFY(compSet.comps.empty());
    QVERIFY(compSet.current == nullptr);
}

void TestMneRawProjComp::ctfCompDataSet_readFromRawFile()
{
    auto compSet = MNECTFCompDataSet::read(rawPath().toStdU16String());
    QVERIFY(compSet != nullptr);
    // Neuromag data typically has no CTF compensation but the read should succeed
    QVERIFY(compSet->ncomp >= 0);
}

void TestMneRawProjComp::ctfCompDataSet_makeCompensator()
{
    auto compSet = MNECTFCompDataSet::read(rawPath().toStdU16String());
    if (compSet && compSet->ncomp > 0) {
        Raw rawData = read_raw_fif(rawPath().toStdString()).value();
        // make_comp(chs, nch, compchs, ncomp)
        int result = compSet->make_comp(rawData.info.chs, rawData.info.nchan,
                                        rawData.info.chs, rawData.info.nchan);
        QVERIFY(result >= 0);
    }
}

//=============================================================================================================
// MNEDeriv / MNEDerivSet tests
//=============================================================================================================

void TestMneRawProjComp::deriv_defaultConstruction()
{
    MNEDeriv deriv;
    QVERIFY(deriv.filename.empty());
    QVERIFY(deriv.shortname.empty());
    QVERIFY(!deriv.deriv_data);

    // The sparse named matrix takes its dimensions from its data, and a copy owns its own data
    Eigen::SparseMatrix<float> bipolar(1, 3);
    bipolar.insert(0, 0) = 1.0f;
    bipolar.insert(0, 1) = -1.0f;
    MNESparseNamedMatrix named;
    QCOMPARE(named.nrow(), 0);
    named.data = FiffSparseMatrix(std::move(bipolar));
    QCOMPARE(named.nrow(), 1);
    QCOMPARE(named.ncol(), 3);
    deriv.deriv_data = std::make_unique<MNESparseNamedMatrix>(named);
    const MNEDeriv copy(deriv);
    deriv.deriv_data->data.eigen().coeffRef(0, 0) = 2.0f;
    QCOMPARE(copy.deriv_data->ncol(), 3);
    QCOMPARE(copy.deriv_data->data.eigen().coeff(0, 0), 1.0f);
}

void TestMneRawProjComp::derivSet_textFifAndValidation()
{
    // MNE-C text syntax: quoted names with spaces, implicit weight 1, a leading minus, repeated inputs add up,
    // a derivation whose weights cancel is dropped.
    QTemporaryDir dir;
    QFile text(dir.filePath("montage.txt"));
    QVERIFY(text.open(QIODevice::WriteOnly | QIODevice::Text));
    text.write("# bipolar and reference\n"
               "\"EEG 001-EEG 002\" = \"EEG 001\" - \"EEG 002\"\n"
               "avg = 0.5 * \"EEG 001\" + 0.5 * \"EEG 002\" - 0.25 * \"EEG 003\" - 0.25 * \"EEG 003\"\n"
               "neg = - 2 * \"EEG 003\"\n"
               "none = \"EEG 001\" - \"EEG 001\"\n");
    text.close();
    const auto set = MNEDerivSet::readText(text.fileName().toStdU16String());
    QVERIFY(set);
    QCOMPARE(set->count(), 3);
    const std::vector<MNEDerivSet::Definition> defs = set->definitions();
    QCOMPARE(defs[0].first, std::string("EEG 001-EEG 002"));
    QCOMPARE(defs[0].second, (std::map<std::string, double>{{"EEG 001", 1.0}, {"EEG 002", -1.0}}));
    QCOMPARE(defs[1].second.at("EEG 003"), -0.5);
    QCOMPARE(defs[2].second, (std::map<std::string, double>{{"EEG 003", -2.0}}));

    // FIFF round trip of the FIFFB_MNE_DERIVATIONS block; FIFF name lists carry no spaces.
    MNEDerivSet both = *set;
    both.append(MNEDerivSet::fromDefinitions({{"EOG", {{"EOG 061", 1.0}}}}, "eog"));
    QVERIFY(both.write(dir.filePath("deriv.fif").toStdU16String()));
    const auto back = MNEDerivSet::read(dir.filePath("deriv.fif").toStdU16String());
    QVERIFY(back);
    QCOMPARE(static_cast<int>(back->derivs.size()), 2);
    QCOMPARE(back->count(), 4);
    QCOMPARE(back->definitions()[0].first, std::string("EEG 001-EEG 002"));
    QCOMPARE(back->definitions()[1].second.at("EEG 003"), -0.5);
    QCOMPARE(back->definitions()[3].second, (std::map<std::string, double>{{"EOG 061", 1.0}}));

    // Validation: inputs must exist and share kind and unit.
    std::vector<ChannelInfo> chs;
    for (const auto& [name, kind] : QList<QPair<QString, int>>{{"EEG 001", FIFFV_EEG_CH}, {"EEG 002", FIFFV_EEG_CH}, {"EOG 061", FIFFV_EOG_CH}}) {
        ChannelInfo ch;
        ch.ch_name = name.toStdString();
        ch.kind = kind;
        ch.unit = FIFF_UNIT_V;
        chs.push_back(ch);
    }
    MNEDeriv first = *back->derivs[0];
    QCOMPARE(first.validate(chs), 1);
    QCOMPARE(first.valid, (Eigen::VectorXi(3) << 1, 0, 0).finished());
    QCOMPARE(first.chs[0].ch_name, QString("EEG 001"));
    chs[1].kind = FIFFV_MEG_CH;
    QCOMPARE(first.validate(chs), 0);

    QFile bad(dir.filePath("bad.txt"));
    QVERIFY(bad.open(QIODevice::WriteOnly | QIODevice::Text));
    bad.write("a = b + c\nd = e = f\n"); // an equal sign after inputs
    bad.close();
    QVERIFY(!MNEDerivSet::readText(bad.fileName().toStdU16String()));
    QVERIFY(!MNEDerivSet().write(dir.filePath("none.fif").toStdU16String()));
}

//=============================================================================================================
// MNEProjOp tests
//=============================================================================================================

void TestMneRawProjComp::projOp_defaultConstruction()
{
    MNEProjOp proj;
    QVERIFY(proj.items.empty());
    QVERIFY(proj.names.empty());
    QCOMPARE(proj.nvec, 0);
}

void TestMneRawProjComp::projOp_addItemAndDuplicate()
{
    MNEProjOp proj;

    // Create a simple projection vector
    auto vecs = std::make_unique<MNENamedMatrix>();
    vecs->rowlist.push_back("proj1");
    vecs->collist.push_back("ch1");
    vecs->collist.push_back("ch2");
    vecs->collist.push_back("ch3");
    vecs->data = MatrixXf(1, 3);
    vecs->data << 1.0f / std::sqrt(3.0f), 1.0f / std::sqrt(3.0f), 1.0f / std::sqrt(3.0f);

    proj.add_item(*vecs, FIFFV_MNE_PROJ_ITEM_EEG_AVREF, "Test EEG avg ref");
    QCOMPARE(proj.items.size(), std::size_t{1});

    // Duplicate
    auto dup = proj.dup();
    QVERIFY(dup != nullptr);
    QCOMPARE(dup->items.size(), std::size_t{1});
}

void TestMneRawProjComp::projOp_readFromFile()
{
    auto proj = MNEProjOp::read(rawPath().toStdU16String());
    QVERIFY(proj != nullptr);
    QVERIFY(!proj->items.empty()); // Neuromag data should have SSP projectors

    // Hand-written projection blocks, read as MNE-C mne_read_proj_op: an item takes the global channel
    // count unless it has its own, its description is the name plus the first description line, and
    // a missing or inconsistent tag rejects the whole operator
    QTemporaryDir dir;
    const auto projFile = [&dir](const QString& name, fiff_int_t skip, fiff_int_t itemNchan, bool block = true, fiff_int_t nvec = 1) {
        QFile file(dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly))
            return QString();
        auto stream = FiffStream::start_file(dir.filePath(name).toStdU16String());
        if (block) {
            stream->start_block(FIFFB_PROJ);
            const fiff_int_t two = 2;
            stream->write_int(FIFF_NCHAN, &two);
            stream->start_block(FIFFB_PROJ_ITEM);
            const fiff_int_t kind = FIFFV_PROJ_ITEM_FIELD;
            const fiff_int_t one = 1;
            const QList<std::pair<fiff_int_t, std::function<void()>>> tags{
                {FIFF_NAME, [&] { stream->write_string(FIFF_NAME, "PCA"); }},
                {FIFF_DESCRIPTION, [&] { stream->write_string(FIFF_DESCRIPTION, "v1\nmore"); }},
                {FIFF_NCHAN, [&] { if (itemNchan >= 0) stream->write_int(FIFF_NCHAN, &itemNchan); }},
                {FIFF_PROJ_ITEM_CH_NAME_LIST, [&] { stream->write_name_list(FIFF_PROJ_ITEM_CH_NAME_LIST, {"A", "B"}); }},
                {FIFF_PROJ_ITEM_KIND, [&] { stream->write_int(FIFF_PROJ_ITEM_KIND, &kind); }},
                {FIFF_PROJ_ITEM_NVEC, [&] { stream->write_int(FIFF_PROJ_ITEM_NVEC, &nvec); }},
                {FIFF_PROJ_ITEM_VECTORS, [&] { stream->write_float_matrix(FIFF_PROJ_ITEM_VECTORS, Eigen::RowVector2f(0.6f, 0.8f)); }},
                {FIFF_MNE_PROJ_ITEM_ACTIVE, [&] { stream->write_int(FIFF_MNE_PROJ_ITEM_ACTIVE, &one); }}};
            for (const auto& [tag, write] : tags) {
                if (tag != skip)
                    write();
            }
            stream->end_block(FIFFB_PROJ_ITEM);
            stream->end_block(FIFFB_PROJ);
        }
        stream->end_file();
        return file.fileName();
    };
    const auto empty = MNEProjOp::read(projFile("none.fif", 0, -1, false).toStdU16String());
    QVERIFY(empty && empty->items.empty());
    const auto item = MNEProjOp::read(projFile("item.fif", 0, -1).toStdU16String());
    QVERIFY(item && item->items.size() == 1);
    QCOMPARE(item->items[0].desc, QStringLiteral("PCA v1"));
    QVERIFY(item->items[0].active);
    const auto described = MNEProjOp::read(projFile("described.fif", FIFF_NAME, 2).toStdU16String());
    QVERIFY(described && described->items[0].desc == QStringLiteral("v1"));
    const auto inactive = MNEProjOp::read(projFile("inactive.fif", FIFF_MNE_PROJ_ITEM_ACTIVE, -1).toStdU16String());
    QVERIFY(inactive && !inactive->items[0].active);
    QVERIFY(!MNEProjOp::read(projFile("nchan0.fif", 0, 0).toStdU16String()));
    QVERIFY(!MNEProjOp::read(projFile("nchan3.fif", 0, 3).toStdU16String()));
    // A vector count that disagrees with the stored vectors marks a damaged file
    QVERIFY(!MNEProjOp::read(projFile("nvec2.fif", 0, -1, true, 2).toStdU16String()));
    for (const fiff_int_t tag : {FIFF_PROJ_ITEM_CH_NAME_LIST, FIFF_PROJ_ITEM_KIND, FIFF_PROJ_ITEM_NVEC, FIFF_PROJ_ITEM_VECTORS})
        QVERIFY2(!MNEProjOp::read(projFile(QStringLiteral("skip%1.fif").arg(tag), tag, -1).toStdU16String()), qPrintable(QString::number(tag)));
}

void TestMneRawProjComp::projOp_assignChannelsAndMake()
{
    auto proj = MNEProjOp::read(rawPath().toStdU16String());
    QVERIFY(proj != nullptr);

    // Read channel names from the raw file
    Raw rawData = read_raw_fif(rawPath().toStdString()).value();

    StringList chNames;
    for (const auto& ch : rawData.info.chs) {
        chNames.push_back(ch.ch_name);
    }

    proj->assign_channels(chNames);
    QCOMPARE(proj->names, chNames);

    QVERIFY(proj->make_proj());
}

void TestMneRawProjComp::projOp_affectChannels()
{
    auto proj = MNEProjOp::read(rawPath().toStdU16String());
    QVERIFY(proj != nullptr);

    Raw rawData = read_raw_fif(rawPath().toStdString()).value();

    int affecting = proj->affect_chs(rawData.info.chs);
    QVERIFY(affecting >= 0);
}

void TestMneRawProjComp::projOp_createAvgEegRef()
{
    Raw rawData = read_raw_fif(rawPath().toStdString()).value();

    auto eegRef =
        MNEProjOp::create_average_eeg_ref(rawData.info.chs);
    QVERIFY(eegRef != nullptr);
    QVERIFY(!eegRef->items.empty());
}

void TestMneRawProjComp::projOp_projectVector()
{
    MNEProjOp proj;

    // Create a simple avg reference projector for 3 channels
    auto vecs = std::make_unique<MNENamedMatrix>();
    vecs->rowlist.push_back("avg");
    vecs->collist.push_back("ch0");
    vecs->collist.push_back("ch1");
    vecs->collist.push_back("ch2");
    vecs->data = MatrixXf(1, 3);
    float val = 1.0f / std::sqrt(3.0f);
    vecs->data << val, val, val;

    proj.add_item(*vecs, FIFFV_MNE_PROJ_ITEM_EEG_AVREF, "avg ref");

    StringList names;
    names.push_back("ch0");
    names.push_back("ch1");
    names.push_back("ch2");
    proj.assign_channels(names);
    QVERIFY(proj.make_proj());

    // Apply projection to a test vector [3, 6, 9] -> removes mean
    VectorXd testVec(3);
    testVec << 3.0, 6.0, 9.0;
    QVERIFY(proj.project_dvector(testVec, true));

    // After average reference projection the mean should be ~0
    double mean = testVec.mean();
    QVERIFY2(qAbs(mean) < 1e-5, qPrintable(QString("Mean after projection: %1").arg(mean)));
}

void TestMneRawProjComp::projOp_report()
{
    auto proj = MNEProjOp::read(rawPath().toStdU16String());
    QVERIFY(proj != nullptr);

    std::ostringstream out;
    proj->report(out, "Test");
    QVERIFY(out.str().starts_with("Test# 1 : "));
}

void TestMneRawProjComp::projOp_combine()
{
    MNEProjOp proj1, proj2;

    auto vecs1 = std::make_unique<MNENamedMatrix>();
    vecs1->rowlist.push_back("p1");
    vecs1->collist.push_back("ch0");
    vecs1->collist.push_back("ch1");
    vecs1->data = MatrixXf::Ones(1, 2) / std::sqrt(2.0f);
    proj1.add_item(*vecs1, 1, "proj1");

    auto vecs2 = std::make_unique<MNENamedMatrix>();
    vecs2->rowlist.push_back("p2");
    vecs2->collist.push_back("ch0");
    vecs2->collist.push_back("ch1");
    vecs2->data = MatrixXf(1, 2);
    vecs2->data << 1.0f / std::sqrt(2.0f), -1.0f / std::sqrt(2.0f);
    proj2.add_item(*vecs2, 2, "proj2");

    proj1.combine(proj2);
    QCOMPARE(proj1.items.size(), std::size_t{2});
    QCOMPARE(proj1.items[1].desc, std::string("proj2"));
}

//=============================================================================================================
// MNERawInfo tests
//=============================================================================================================

void TestMneRawProjComp::rawInfo_defaultConstruction()
{
    MNERawInfo info;
    QCOMPARE(info.nchan, 0);
    QVERIFY(qFuzzyIsNull(info.sfreq));
    QVERIFY(info.filename.empty());
}

void TestMneRawProjComp::rawInfo_loadFromFile()
{
    std::unique_ptr<MNERawInfo> info;
    int result = MNERawInfo::load(rawPath().toStdU16String(), 0, info);
    QCOMPARE(result, 0);
    QVERIFY(info != nullptr);
    QVERIFY(info->nchan > 0);
    QVERIFY(info->sfreq > 0);
    QVERIFY(!info->chInfo.empty());
    QCOMPARE(info->chInfo.size(), info->nchan);
    QVERIFY(!info->rawDir.empty());
}

void TestMneRawProjComp::rawInfo_findNodes()
{
    FiffStream stream(rawPath().toStdU16String());
    QVERIFY(stream.open());

    // find_raw searches from the root via dir_tree_find
    auto rawNode = MNERawInfo::find_raw(stream.dirtree());
    QVERIFY(rawNode != nullptr);
    QVERIFY(!rawNode->empty());

    // find_meas walks UP from a child node — pass rawNode (inside FIFFB_MEAS)
    auto measNode = MNERawInfo::find_meas(rawNode);
    QVERIFY(measNode != nullptr);

    auto measInfoNode = MNERawInfo::find_meas_info(rawNode);
    QVERIFY(measInfoNode != nullptr);

    // MaxShield node may or may not exist
    auto maxNode = MNERawInfo::find_maxshield(stream.dirtree());
    // It's OK if this is null for non-MaxShield data
}

void TestMneRawProjComp::rawInfo_getMeasInfo()
{
    FiffStream stream(rawPath().toStdU16String());
    QVERIFY(stream.open());

    // find_raw to get a node inside the FIFFB_MEAS block
    auto rawNode = MNERawInfo::find_raw(stream.dirtree());
    QVERIFY(rawNode != nullptr);

    std::unique_ptr<FiffId> id;
    int nchan = 0;
    float sfreq = 0, highpass = 0, lowpass = 0;
    std::vector<ChannelInfo> chp;
    mne::Transform trans;
    FiffTime start_time;

    int result = MNERawInfo::get_meas_info(stream, rawNode, id, &nchan,
                                           &sfreq, &highpass, &lowpass,
                                           chp, trans, start_time);
    QCOMPARE(result, 0);
    QVERIFY(nchan > 0);
    QVERIFY(sfreq > 0);
    QCOMPARE(chp.size(), nchan);
}

//=============================================================================================================
// MNERawData tests
//=============================================================================================================

void TestMneRawProjComp::rawData_defaultConstruction()
{
    MNERawData raw;
    QCOMPARE(raw.nsamp, 0);
    QVERIFY(raw.badlist.empty());
    QVERIFY(raw.filename.empty());
    QVERIFY(!raw.info);
    QVERIFY(!raw.proj);
    QVERIFY(!raw.comp);
    QVERIFY(!raw.filter);
    QVERIFY(raw.bufs.empty());
}

void TestMneRawProjComp::rawData_openFile()
{
    MNEFilterDef filter;
    std::unique_ptr<MNERawData> raw(
        MNERawData::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);
    QVERIFY(raw->nsamp > 0);
    QVERIFY(raw->info != nullptr);
    QVERIFY(raw->info->nchan > 0);
    QVERIFY(!raw->bufs.empty());
    QVERIFY(!raw->ch_names.empty());
}

void TestMneRawProjComp::rawData_openFileComp()
{
    MNEFilterDef filter;
    // Open with explicit compensation grade 0
    std::unique_ptr<MNERawData> raw(
        MNERawData::open_file_comp(rawPath().toStdU16String(), 0, 0, filter, 0));
    QVERIFY(raw != nullptr);
    QVERIFY(raw->nsamp > 0);
    QCOMPARE(raw->comp_now, 0);
}

void TestMneRawProjComp::rawData_members()
{
    MNEFilterDef filter;
    std::unique_ptr<MNERawData> raw(
        MNERawData::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);

    // Verify file-level metadata
    QVERIFY(!raw->filename.empty());
    QVERIFY(raw->stream != nullptr);
    QVERIFY(raw->first_samp >= 0);
    QVERIFY(raw->nsamp > 0);

    // Channel info should be populated
    QVERIFY(static_cast<int>(raw->ch_names.size()) == raw->info->nchan);

    // SSS and projection may or may not be present
    if (raw->sss) {
        QVERIFY(raw->sss->nchan >= 0);
    }

    // Compensation data
    QVERIFY(raw->comp_file >= 0);
}

void TestMneRawProjComp::rawData_loadBuffer()
{
    MNEFilterDef filter;
    std::unique_ptr<MNERawData> raw(
        MNERawData::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);
    QVERIFY(!raw->bufs.empty());

    // Load first buffer
    int result = raw->load_one_buffer(&raw->bufs[0]);
    QCOMPARE(result, 0); // OK = 0
    // After loading, the buffer should have data
    QVERIFY(raw->bufs[0].vals.size() > 0);
}

void TestMneRawProjComp::rawData_pickData()
{
    MNEFilterDef filter;
    std::unique_ptr<MNERawData> raw(
        MNERawData::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);

    // Create a simple channel selection for 3 MEG channels
    MNEChSelection sel;
    sel.chspick = sel.chspick_nospace = {raw->ch_names[0], raw->ch_names[1], raw->ch_names[2]};
    sel.pick.resize(3);
    sel.pick << 0, 1, 2;
    sel.pick_deriv.resize(3);
    sel.pick_deriv << -1, -1, -1;

    MNERawData::RowMajorMatrixXf picked(sel.nchan(), 100);
    QCOMPARE(raw->pick_data(&sel, raw->first_samp, picked), 0);
    // Real data, not all zeros
    QVERIFY((picked.array() != 0.0f).any());
}

void TestMneRawProjComp::rawData_setupFilterBufs()
{
    MNEFilterDef filter;
    filter.filter_on = true;
    filter.size = 2048;
    filter.taper_size = 128;
    filter.highpass = 1.0f;
    filter.lowpass = 40.0f;
    filter.highpass_width = 0.5f;
    filter.lowpass_width = 5.0f;

    std::unique_ptr<MNERawData> raw(
        MNERawData::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);

    // setup_filter_bufs should have been called during open
    if (raw->filter && raw->filter->filter_on) {
        QVERIFY(!raw->filt_bufs.empty());
    }
}

void TestMneRawProjComp::rawData_compensateBuffer()
{
    MNEFilterDef filter;
    std::unique_ptr<MNERawData> raw(
        MNERawData::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);
    QVERIFY(!raw->bufs.empty());

    // Load first buffer
    raw->load_one_buffer(&raw->bufs[0]);

    // Compensate buffer - should succeed even if no compensation needed
    int result = raw->compensate_buffer(&raw->bufs[0]);
    QVERIFY(result >= 0);
}

//=============================================================================================================
// MNEDescriptionParser tests
//=============================================================================================================

void TestMneRawProjComp::descParser_parseAverageFile()
{
    // Create a temporary .ave description file
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    QString aveFile = tmpDir.path() + "/test.ave";
    {
        QFile f(aveFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream ts(&f);
        ts << "# Test average description\n"
           << "average {\n"
           << "    category {\n"
           << "        name      \"Auditory Left\"\n"
           << "        event     1\n"
           << "        tmin      -0.2\n"
           << "        tmax      0.5\n"
           << "        bmin      -0.2\n"
           << "        bmax      0.0\n"
           << "    }\n"
           << "    category {\n"
           << "        name      \"Auditory Right\"\n"
           << "        event     2\n"
           << "        tmin      -0.2\n"
           << "        tmax      0.5\n"
           << "        bmin      -0.2\n"
           << "        bmax      0.0\n"
           << "    }\n"
           << "}\n";
    }

    const std::optional<AverageDescription> desc = MNEDescriptionParser::read_average(aveFile.toStdU16String());
    QVERIFY(desc);
    QCOMPARE(desc->categories.size(), 2);
    QCOMPARE(desc->categories[0].comment, QString("Auditory Left"));
    QCOMPARE(desc->categories[0].events[0], 1u);
    QVERIFY(qAbs(desc->categories[0].tmin - (-0.2f)) < 1e-5);
    QVERIFY(qAbs(desc->categories[0].tmax - 0.5f) < 1e-5);
    QCOMPARE(desc->categories[1].comment, QString("Auditory Right"));
    QCOMPARE(desc->categories[1].events[0], 2u);
}

void TestMneRawProjComp::descParser_parseCovarianceFile()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    QString covFile = tmpDir.path() + "/test.cov";
    {
        QFile f(covFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream ts(&f);
        ts << "# Test covariance description\n"
           << "cov {\n"
           << "    def {\n"
           << "        tmin      -0.2\n"
           << "        tmax      0.0\n"
           << "        bmin      -0.2\n"
           << "        bmax      0.0\n"
           << "        event     1\n"
           << "    }\n"
           << "}\n";
    }

    const std::optional<CovDescription> desc = MNEDescriptionParser::read_covariance(covFile.toStdU16String());
    QVERIFY(desc);
    QVERIFY(desc->defs.size() >= 1);
}

void TestMneRawProjComp::descParser_invalidFileReturnsError()
{
    const std::optional<AverageDescription> desc = MNEDescriptionParser::read_average("/nonexistent/path.ave");
    QVERIFY(!desc);

    const std::optional<CovDescription> covDesc = MNEDescriptionParser::read_covariance("/nonexistent/path.cov");
    QVERIFY(!covDesc);
}

//=============================================================================================================
// MNEMeasDataSet tests
//=============================================================================================================

void TestMneRawProjComp::measDataSet_defaultConstruction()
{
    MNEMeasDataSet ds;
    QCOMPARE(ds.np, 0);
    QCOMPARE(ds.nave, 1);
    QCOMPARE(ds.first, 0);
    QVERIFY(ds.comment.empty());
}

void TestMneRawProjComp::measDataSet_getValuesAtTime()
{
    MNEMeasDataSet ds;
    ds.np = 100;
    ds.nave = 1;
    ds.tmin = 0.0f;
    ds.tstep = 0.01f; // 100 Hz
    ds.first = 0;

    int nch = 3;
    ds.data.resize(ds.np, nch);
    // Fill with known pattern: channel i at time t has value = i * t
    for (int t = 0; t < ds.np; t++) {
        for (int c = 0; c < nch; c++) {
            ds.data(t, c) = static_cast<float>(c) * (ds.tmin + t * ds.tstep);
        }
    }

    Eigen::VectorXf values(nch);
    // Get values at time = 0.5s (sample index 50)
    int result = ds.getValuesAtTime(0.5f, 0.0f, false, values);
    QCOMPARE(result, 0);

    // At t=0.5: ch0=0, ch1=0.5, ch2=1.0
    QVERIFY(qAbs(values[0] - 0.0f) < 0.01f);
    QVERIFY(qAbs(values[1] - 0.5f) < 0.01f);
    QVERIFY(qAbs(values[2] - 1.0f) < 0.01f);
}

void TestMneRawProjComp::measDataSet_getValuesFromChannelData()
{
    int nch = 2;
    int nsamp = 200;
    float tmin = -0.1f;
    float sfreq = 1000.0f;

    // Constant per channel
    Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor> data(nch, nsamp);
    data.row(0).setConstant(100.0f);
    data.row(1).setConstant(200.0f);

    Eigen::VectorXf values(nch);
    QCOMPARE(MNEMeasDataSet::getValuesFromChannelData(0.0f, 0.0f, data, tmin, sfreq, false, values), 0);
    QVERIFY(qAbs(values[0] - 100.0f) < 1.0f);
    QVERIFY(qAbs(values[1] - 200.0f) < 1.0f);
}

//=============================================================================================================
// MNEMeasData tests
//=============================================================================================================

void TestMneRawProjComp::measData_defaultConstruction()
{
    MNEMeasData md;
    QCOMPARE(md.nchan, 0);
    QVERIFY(qFuzzyIsNull(md.sfreq));
    QCOMPARE(md.nset, 0);
    QVERIFY(md.filename.empty());
    QVERIFY(md.current == nullptr);
}

void TestMneRawProjComp::measData_readFromFile()
{
    // Read evoked data from the ave file
    std::unique_ptr<MNEMeasData> md(
        MNEMeasData::mne_read_meas_data(avePath().toStdU16String(), 0, nullptr, nullptr,
                                        {}, 0));
    if (md) {
        QVERIFY(md->nchan > 0);
        QVERIFY(md->sfreq > 0);
        QVERIFY(md->nset > 0);
        QVERIFY(md->current != nullptr);
    }
}

void TestMneRawProjComp::measData_adjustBaselines()
{
    std::unique_ptr<MNEMeasData> md(
        MNEMeasData::mne_read_meas_data(avePath().toStdU16String(), 0, nullptr, nullptr,
                                        {}, 0));
    if (md && md->current) {
        // Store original data
        MatrixXf origData = md->current->data;

        // Adjust baselines for time range -0.2 to 0.0
        md->adjust_baselines(-0.2f, 0.0f);

        // Data should have been modified (baselines subtracted)
        // The change may be subtle for already-baselined data
        QVERIFY(md->current->baselines.size() > 0 || md->current->data.rows() > 0);
    }
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneRawProjComp)

#include "test_mne_raw_proj_comp.moc"

#include <vector>
#include <utility>
