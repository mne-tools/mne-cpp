// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include <algorithm>
#include <QtTest/QtTest>
#include <mne/base/string_utils.h>
#include <QBuffer>
#include <QFile>
#include <QTemporaryDir>
#include <Eigen/Dense>

#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/info.h>
#include <mne/core/info_base.h>
#include <mne/core/channel_info.h>
#include <mne/core/projection.h>
#include <mne/core/events.h>
#include <mne/io/fiff/fiff_events_io.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/dig_point_set.h>
#include <mne/core/transform.h>
#include <mne/io/fiff/fiff_raw_io.h>

using namespace mne;
using namespace Eigen;

class TestFiffExtended : public QObject
{
    Q_OBJECT

private:
    QString dataPath;

    Info createSyntheticInfo(int nCh = 10)
    {
        Info info;
        info.sfreq = 1000.0f;
        info.highpass = 0.1f;
        info.lowpass = 100.0f;
        info.linefreq = 60.0f;

        for (int i = 0; i < nCh; ++i) {
            ChannelInfo ch;
            ch.ch_name = (QString("EEG %1").arg(i + 1, 3, 10, QChar('0'))).toStdString();
            ch.kind = FIFFV_EEG_CH;
            ch.chpos.coil_type = FIFFV_COIL_EEG;
            ch.unit = FIFF_UNIT_V;
            ch.cal = 1.0;
            ch.range = 1.0;
            info.chs.push_back(ch);
            info.ch_names.push_back(ch.ch_name);
        }
        info.nchan = nCh;
        return info;
    }

    Covariance createSyntheticCov(int dim = 5)
    {
        Covariance cov;
        cov.kind = FIFFV_MNE_NOISE_COV;
        cov.dim = dim;
        cov.diag = false;
        cov.nfree = 100;
        MatrixXd covData = MatrixXd::Identity(dim, dim) * 1e-12;
        // Add some off-diagonal elements
        for (int i = 0; i < dim - 1; ++i) {
            covData(i, i + 1) = 0.5e-12;
            covData(i + 1, i) = 0.5e-12;
        }
        cov.data = covData;
        for (int i = 0; i < dim; ++i) {
            cov.names.push_back(QString("EEG %1").arg(i + 1, 3, 10, QChar('0')).toStdString());
        }
        return cov;
    }

private slots:
    void initTestCase()
    {
        dataPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data";
    }

    // === Covariance tests ===
    void testCovarianceDefaultCtor()
    {
        Covariance cov;
        QVERIFY(cov.empty());
    }

    void testCovarianceCopyCtor()
    {
        Covariance cov = createSyntheticCov(5);
        Covariance cov2(cov);
        QCOMPARE(cov2.dim, 5);
        QCOMPARE(cov2.names.size(), 5);
    }

    void testCovarianceAssignment()
    {
        Covariance cov = createSyntheticCov(5);
        Covariance cov2;
        cov2 = cov;
        QCOMPARE(cov2.dim, cov.dim);
        QCOMPARE(cov2.data.rows(), cov.data.rows());
    }

    void testCovarianceClear()
    {
        Covariance cov = createSyntheticCov(5);
        cov.clear();
        QVERIFY(cov.empty());
    }

    void testCovariancePickChannels()
    {
        Covariance cov = createSyntheticCov(5);
        StringList include;
        include.push_back("EEG 001");
        include.push_back("EEG 003");
        Covariance picked = cov.pick_channels(include);
        QCOMPARE(picked.dim, 2);
        QCOMPARE(picked.names.size(), 2);
        QCOMPARE(picked.data.rows(), 2);
        QCOMPARE(picked.data.cols(), 2);
    }

    void testCovariancePickChannelsExclude()
    {
        Covariance cov = createSyntheticCov(5);
        StringList exclude{"EEG 001"};
        Covariance picked = cov.pick_channels({}, exclude);
        QCOMPARE(picked.dim, 4);
    }

    void testCovarianceSave()
    {
        Covariance cov = createSyntheticCov(4);
        // A closed QTemporaryFile is still held by Qt on Windows, so write into a temporary directory
        QTemporaryDir dir;
        const QString tmpPath = dir.filePath("cov.fif");

        QVERIFY(write_cov(tmpPath.toStdString(), cov));
        QVERIFY(QFileInfo(tmpPath).size() > 0);
    }

    void testCovarianceGrandAverage()
    {
        Covariance cov1 = createSyntheticCov(3);
        cov1.nfree = 50;
        Covariance cov2 = createSyntheticCov(3);
        cov2.nfree = 100;
        cov2.data *= 2.0;

        std::vector<Covariance> covList;
        covList.push_back(cov1);
        covList.push_back(cov2);

        Covariance avg = Covariance::compute_grand_average(covList);
        QCOMPARE(avg.dim, 3);
        QCOMPARE(avg.nfree, 150);
        // Weighted average: (50*1e-12 + 100*2e-12) / 150 = 250e-12/150
        double expected = (50.0 * 1e-12 + 100.0 * 2e-12) / 150.0;
        QVERIFY(std::abs(avg.data(0, 0) - expected) < 1e-20);
    }

    void testCovarianceStreamOutput()
    {
        Covariance cov = createSyntheticCov(3);
        std::ostringstream oss;
        oss << cov;
        QVERIFY(!oss.str().empty());
    }

    void testCovarianceFromSampleFile()
    {
        QString covPath = dataPath + "/MEG/sample/sample_audvis-cov.fif";
        if (!QFile::exists(covPath)) {
            QSKIP("Sample covariance file not found");
        }
        Covariance cov = read_cov(covPath.toStdString()).value();
        QVERIFY(!cov.empty());
        QVERIFY(cov.dim > 0);
        QVERIFY(cov.names.size() > 0);
    }

    void testCovarianceRegularize()
    {
        QString covPath = dataPath + "/MEG/sample/sample_audvis-cov.fif";
        QString rawPath = dataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
        if (!QFile::exists(covPath) || !QFile::exists(rawPath)) {
            QSKIP("Sample data not found");
        }
        Covariance cov = read_cov(covPath.toStdString()).value();

        Raw raw = read_raw_fif(rawPath.toStdString()).value();

        Covariance reg = cov.regularize(raw.info, 0.1, 0.1, 0.1, true);
        QCOMPARE(reg.dim, cov.dim);
    }

    void testCovariancePrepareNoiseCov()
    {
        QString covPath = dataPath + "/MEG/sample/sample_audvis-cov.fif";
        QString rawPath = dataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
        if (!QFile::exists(covPath) || !QFile::exists(rawPath)) {
            QSKIP("Sample data not found");
        }
        Covariance cov = read_cov(covPath.toStdString()).value();


        Raw raw = read_raw_fif(rawPath.toStdString()).value();

        // prepare_noise_cov requires only MEG+EEG channels that exist in both info and cov
        // Must also exclude bad channels since prepare_noise_cov excludes them internally
        RowVectorXi picks = raw.info.pick_types(true, true, false, {}, raw.info.bads);
        StringList chNames;
        for (int i = 0; i < picks.size(); ++i) {
            if (std::ranges::contains(cov.names, raw.info.ch_names[picks(i)]))
                chNames.push_back(raw.info.ch_names[picks(i)]);
        }
        Covariance prepared = cov.prepare_noise_cov(raw.info, chNames);
        QVERIFY(!prepared.empty());
    }

    // === Events tests ===
    void testEventsDefaultCtor()
    {
        Events events;
        QCOMPARE(events.num_events(), 0);
    }

    void testEventsWriteReadAsciiRoundTrip()
    {
        // Create events
        MatrixXi eventData(3, 3);
        eventData << 100, 0, 1,
            200, 0, 2,
            300, 0, 1;

        Events events;
        events.events = eventData;

        QTemporaryDir dir;
        const std::string path = dir.filePath("events.eve").toStdString();
        QVERIFY(write_events_ascii(path, events, 1000.0f).has_value());

        const Events eventsRead = read_events_ascii(path).value();
        QCOMPARE(eventsRead.num_events(), 3);

        // Counting the events is not enough. The writer emits four fields per
        // line, the fourth being the trigger code that says which condition
        // the event marks, so the values have to survive the round trip too.
        QCOMPARE(eventsRead.events.rows(), 3);
        QCOMPARE(eventsRead.events.cols(), 3);
        for (int k = 0; k < eventData.rows(); ++k) {
            QCOMPARE(eventsRead.events(k, 0), eventData(k, 0));
            QCOMPARE(eventsRead.events(k, 1), eventData(k, 1));
            QCOMPARE(eventsRead.events(k, 2), eventData(k, 2));
        }
    }

    void testEventsReadAsciiThreeFieldLines()
    {
        // Files written by other tools may omit the redundant onset column.
        // Those lines carry three integers and must still be understood.
        QTemporaryDir dir;
        QFile file(dir.filePath("three.eve"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("  100   0   1\n  200   0   2\n");
        file.close();

        const Events eventsRead = read_events_ascii(file.fileName().toStdString()).value();
        QCOMPARE(eventsRead.num_events(), 2);
        QCOMPARE(eventsRead.events(0, 0), 100);
        QCOMPARE(eventsRead.events(0, 2), 1);
        QCOMPARE(eventsRead.events(1, 0), 200);
        QCOMPARE(eventsRead.events(1, 2), 2);
    }

    void testEventsWriteReadFifRoundTrip()
    {
        MatrixXi eventData(3, 3);
        eventData << 100, 0, 1,
            200, 0, 2,
            300, 0, 1;

        Events events;
        events.events = eventData;

        QTemporaryDir dir;
        const std::string path = dir.filePath("events-eve.fif").toStdString();
        QVERIFY(write_events_fif(path, events).has_value());

        const Events eventsRead = read_events_fif(path).value();
        QCOMPARE(eventsRead.num_events(), 3);
    }

    // === Info tests ===
    void testInfoDefaultCtor()
    {
        Info info;
        QCOMPARE(info.nchan, -1);
    }

    void testInfoPickInfo()
    {
        Info info = createSyntheticInfo(10);
        RowVectorXi sel(3);
        sel << 0, 3, 7;
        Info picked = info.pick_info(sel);
        QCOMPARE(picked.nchan, 3);
        QCOMPARE(picked.chs.size(), 3);
        QCOMPARE(picked.ch_names.size(), 3);
        QCOMPARE(picked.ch_names[0], QString("EEG 001"));
        QCOMPARE(picked.ch_names[1], QString("EEG 004"));
    }

    void testInfoGetCurrentComp()
    {
        Info info = createSyntheticInfo(5);
        qint32 comp = info.get_current_comp();
        QCOMPARE(comp, 0); // No compensation set
    }

    void testInfoSetCurrentComp()
    {
        Info info = createSyntheticInfo(5);
        // set_current_comp(value) sets the comp field on MEG channels
        // Our channels are EEG so this should work but have no effect
        info.set_current_comp(3);
        // Static version
        std::vector<ChannelInfo> chs = info.chs;
        std::vector<ChannelInfo> result = Info::set_current_comp(chs, 0);
        QCOMPARE(result.size(), 5);
    }


    void testInfoWriteToStream()
    {
        Info info = createSyntheticInfo(5);
        RowVectorXd cals;
        auto pStream = FiffStream::start_writing_raw(std::make_unique<mne::MemoryByteStream>(), info, cals);
        QVERIFY(pStream);
        pStream->finish_writing_raw();
    }

    void testInfoFromRawFile()
    {
        QString rawPath = dataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
        if (!QFile::exists(rawPath)) {
            QSKIP("Sample raw file not found");
        }
        Raw raw = read_raw_fif(rawPath.toStdString()).value();
        QVERIFY(raw.info.nchan > 0);
        QVERIFY(raw.info.sfreq > 0);

        // Test pick_info
        RowVectorXi sel(5);
        sel << 0, 1, 2, 3, 4;
        Info picked = raw.info.pick_info(sel);
        QCOMPARE(picked.nchan, 5);
    }

    // === Projection tests ===
    void testProjectionActivate()
    {
        Projection proj;
        proj.kind = FIFFV_MNE_PROJ_ITEM_EEG_AVREF;
        proj.active = false;
        proj.desc = "Average EEG reference";
        // Build a simple 2-channel projector
        NamedMatrix projData;
        projData.nrow = 1;
        projData.ncol = 3;
        projData.row_names.push_back("EEG avg");
        projData.col_names.push_back("EEG 001");
        projData.col_names.push_back("EEG 002");
        projData.col_names.push_back("EEG 003");
        projData.data = MatrixXd::Ones(1, 3) / std::sqrt(3.0);
        proj.data = projData;

        std::vector<Projection> projList;
        projList.push_back(proj);

        Projection::activate_projs(projList);
        QVERIFY(projList[0].active);
    }

    void testProjectionMakeProjector()
    {
        // Create a simple EEG average reference projector
        Projection proj;
        proj.kind = FIFFV_MNE_PROJ_ITEM_EEG_AVREF;
        proj.active = true;
        proj.desc = "Average EEG reference";

        NamedMatrix projData;
        projData.nrow = 1;
        projData.ncol = 3;
        projData.row_names.push_back("EEG avg");
        projData.col_names.push_back("EEG 001");
        projData.col_names.push_back("EEG 002");
        projData.col_names.push_back("EEG 003");
        projData.data = MatrixXd::Ones(1, 3) / std::sqrt(3.0);
        proj.data = projData;

        std::vector<Projection> projList;
        projList.push_back(proj);

        StringList chNames;
        chNames.push_back("EEG 001");
        chNames.push_back("EEG 002");
        chNames.push_back("EEG 003");

        MatrixXd projMat;
        fiff_int_t nProj = Projection::make_projector(projList, chNames, projMat);

        QVERIFY(nProj > 0);
        QCOMPARE(projMat.rows(), 3);
        QCOMPARE(projMat.cols(), 3);
    }

    // === EvokedSet tests ===
    void testEvokedSetReadFromFile()
    {
        QString avePath = dataPath + "/MEG/sample/sample_audvis-ave.fif";
        if (!QFile::exists(avePath)) {
            QSKIP("Sample evoked file not found");
        }
        EvokedSet evokedSet = read_evokeds(avePath.toStdU16String()).value();
        QVERIFY(evokedSet.evoked.size() > 0);
    }

    void testEvokedSetPickChannels()
    {
        QString avePath = dataPath + "/MEG/sample/sample_audvis-ave.fif";
        if (!QFile::exists(avePath)) {
            QSKIP("Sample evoked file not found");
        }
        EvokedSet evokedSet = read_evokeds(avePath.toStdU16String()).value();

        StringList include;
        include.push_back(evokedSet.info.ch_names[0]);
        include.push_back(evokedSet.info.ch_names[1]);
        EvokedSet picked = evokedSet.pick_channels(include);
        QCOMPARE(picked.info.nchan, 2);
    }

    void testEvokedSetSubtractBaseline()
    {
        int nCh = 3, nSamples = 100;
        MatrixXd epoch = MatrixXd::Random(nCh, nSamples);
        // Add a known offset
        epoch.array() += 5.0;
        [[maybe_unused]] QPair<float, float> baseline(0, 50);

        EvokedSet::subtractBaseline(epoch, 0, 49);

        // Mean of baseline region (samples 0..49) per channel should be ~0
        for (int ch = 0; ch < nCh; ++ch) {
            double mean = epoch.row(ch).head(50).mean();
            QVERIFY(std::abs(mean) < 1e-10);
        }
    }

    // === Raw tests ===
    void testRawClear()
    {
        QString rawPath = dataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
        if (!QFile::exists(rawPath)) {
            QSKIP("Sample raw file not found");
        }
        Raw raw = read_raw_fif(rawPath.toStdString()).value();
        QVERIFY(raw.info.nchan > 0);
        raw.clear();
        QCOMPARE(raw.info.nchan, -1);
    }

    void testRawReadSegment()
    {
        QString rawPath = dataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
        if (!QFile::exists(rawPath)) {
            QSKIP("Sample raw file not found");
        }
        Raw raw = read_raw_fif(rawPath.toStdString()).value();

        MatrixXd data;
        MatrixXd times;
        raw.read_raw_segment(data, times, raw.first_samp, raw.first_samp + 999);
        QCOMPARE(data.cols(), 1000);
        QCOMPARE(data.rows(), raw.info.nchan);
    }

    void testRawReadSegmentWithPicks()
    {
        QString rawPath = dataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
        if (!QFile::exists(rawPath)) {
            QSKIP("Sample raw file not found");
        }
        Raw raw = read_raw_fif(rawPath.toStdString()).value();

        RowVectorXi sel(5);
        sel << 0, 1, 2, 3, 4;

        MatrixXd data;
        MatrixXd times;
        raw.read_raw_segment(data, times, raw.first_samp, raw.first_samp + 499, sel);
        QCOMPARE(data.rows(), 5);
        QCOMPARE(data.cols(), 500);
    }

    void testRawSaveInfo()
    {
        QString rawPath = dataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
        if (!QFile::exists(rawPath)) {
            QSKIP("Sample raw file not found");
        }
        Raw raw = read_raw_fif(rawPath.toStdString()).value();

        // Verify info was loaded correctly
        QVERIFY(raw.info.nchan > 0);
        QVERIFY(raw.info.sfreq > 0);
        QVERIFY(!raw.info.chs.empty());
    }

    // === DigPointSet tests ===
    void testDigPointSetCtor()
    {
        DigPointSet dps;
        QCOMPARE(dps.size(), 0);
    }

    // === Transform tests ===
    void testTransformIdentity()
    {
        mne::Transform trans;
        QVERIFY(trans.trans.isIdentity(1e-10f));
    }
};

QTEST_GUILESS_MAIN(TestFiffExtended)
#include "test_fiff_extended.moc"

#include <vector>
