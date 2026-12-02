//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_anshared_models.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     July, 2026
 * @brief    Checks the mne_analyze anShared models.
 *
 * These models sit between the file readers and the mne_analyze views, and
 * none of them had a test. They are worth more than a construction check
 * because they expose the sample range and sampling frequency the whole view
 * layer positions itself with, and those can be asserted against mne-python
 * on the same file rather than against MNE-CPP's own output.
 *
 * A sample range that is off by the first sample offset is the classic failure
 * here: the data still draws, the time axis is just silently wrong. The values
 * below come from mne.io.read_raw_fif on sample_audvis_trunc_raw.fif:
 *
 *   sfreq        300.3074951171875
 *   first_samp   12900
 *   last_samp    18906
 *   channels     376
 *
 * The event model is checked for its empty state instead, since that is what a
 * freshly opened file has and it is where an unguarded index would fault.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <anShared/Model/fiffrawviewmodel.h>
#include <mne/base/string_utils.h>
#include <anShared/Model/eventmodel.h>
#include <anShared/Model/averagingdatamodel.h>
#include <anShared/Model/bemdatamodel.h>
#include <anShared/Model/dipolefitmodel.h>
#include <anShared/Model/mricoordmodel.h>
#include <anShared/Management/analyzedata.h>
#include <anShared/Management/eventmanager.h>
#include <anShared/Management/communicator.h>
#include <mne/dsp/filter/filter_kernel.h>
#include <mne/core/events.h>
#include <mne/io/fiff/fiff_events_io.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QCoreApplication>
#include <QFile>
#include <QScopedPointer>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::analyze;

//=============================================================================================================
/**
 * DECLARE CLASS TestAnSharedModels
 *
 * @brief Checks the mne_analyze anShared models against mne-python and their empty states.
 */
class TestAnSharedModels : public QObject
{
    Q_OBJECT

public:
    TestAnSharedModels() = default;

private:
    static QString rawPath();

private slots:
    void initTestCase();
    void rawModel_matchesPython();
    void rawModel_saveToFileRoundTrips();
    void rawModel_emptyStateIsSafe();
    void eventModel_emptyStateIsSafe();
    void analyzeData_startsEmpty();
    void construct_remainingModels();
};

//=============================================================================================================
// DEFINE METHODS
//=============================================================================================================

QString TestAnSharedModels::rawPath()
{
    return QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
}

//=============================================================================================================

void TestAnSharedModels::initTestCase()
{
    if (!QFile::exists(rawPath())) {
        QSKIP("Raw test data not found");
    }
}

//=============================================================================================================

void TestAnSharedModels::rawModel_matchesPython()
{
    FiffRawViewModel model(rawPath());

    QVERIFY2(model.getInfo(), "model loaded no fiff info");

    // The whole view layer positions itself using this range. If it were off by
    // the first sample offset the data would still draw, with a time axis that
    // is quietly wrong, which is not the kind of fault anyone notices by eye.
    QCOMPARE(static_cast<int>(model.absoluteFirstSample()), 12900);
    QCOMPARE(static_cast<int>(model.absoluteLastSample()), 18906);

    // Stored as float, so compared at float precision rather than as a double.
    const double sfreq = static_cast<double>(model.getSamplingFrequency());
    QVERIFY2(std::fabs(sfreq - 300.3074951171875) < 1.0e-4,
             qPrintable(QString("sampling frequency is %1, mne-python says 300.3074951171875")
                            .arg(sfreq, 0, 'g', 17)));

    QCOMPARE(model.getInfo()->nchan, 376);

    // The sample range has to be ordered, or every downstream length is negative.
    QVERIFY(model.absoluteLastSample() > model.absoluteFirstSample());
}

//=============================================================================================================

void TestAnSharedModels::rawModel_saveToFileRoundTrips()
{
    FiffRawViewModel model(rawPath());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString out = dir.filePath("saved_raw.fif");
    QVERIFY(model.saveToFile(out));

    const mne::Raw saved = mne::read_raw_fif(out.toStdString()).value();
    QCOMPARE(static_cast<int>(saved.first_samp), 12900);
    QCOMPARE(static_cast<int>(saved.last_samp), 18906);
    QCOMPARE(saved.info.nchan, 376);

    QVERIFY(!FiffRawViewModel().saveToFile(dir.filePath("empty_raw.fif")));

    // With the viewer's filter on, the saved file is filtered on the channels the viewer filters (EEG here) only:
    // trigger codes and the other channels are written unchanged
    const double sfreq = model.getSamplingFrequency();
    model.setFilter(mne::FilterKernel("lp", 0, 128, 20.0 / (sfreq / 2.0), 0.0, 5.0 / (sfreq / 2.0), sfreq, 0));
    model.setFilterChannelType(QStringLiteral("EEG"));
    model.setFilterActive(true);
    const QString filtered = dir.filePath("filtered_raw.fif");
    QVERIFY(model.saveToFile(filtered));
    const mne::Raw lowpassed = mne::read_raw_fif(filtered.toStdString()).value();
    const mne::Raw original = mne::read_raw_fif(rawPath().toStdString()).value();
    Eigen::MatrixXd a, b, t;
    QVERIFY(original.read_raw_segment(a, t, 14000, 14999));
    QVERIFY(lowpassed.read_raw_segment(b, t, 14000, 14999));
    for (const char* name : {"STI 014", "MEG 0113", "EOG 061"}) {
        const int k = static_cast<int>(mne::index_of(original.info.ch_names, name));
        QVERIFY2(k >= 0 && (a.row(k) - b.row(k)).cwiseAbs().maxCoeff() <= 1e-6 * a.row(k).cwiseAbs().maxCoeff(), name);
    }
    const int eeg = static_cast<int>(mne::index_of(original.info.ch_names, "EEG 001"));
    QVERIFY((a.row(eeg) - b.row(eeg)).cwiseAbs().maxCoeff() > 1e-3 * a.row(eeg).cwiseAbs().maxCoeff());
}

//=============================================================================================================

void TestAnSharedModels::rawModel_emptyStateIsSafe()
{
    // A default constructed model is what mne_analyze holds before a file is
    // opened, so the accessors have to be callable in that state rather than
    // faulting on a null reader.
    FiffRawViewModel model;

    QVERIFY(model.rowCount() >= 0);

    // The accessors document -1 as the answer when no raw data is loaded, so
    // that is asserted rather than merely calling them. Before the guard in
    // absoluteFirstSample and absoluteLastSample these dereferenced a null
    // FIFFFile and took the process down, which is what this case caught.
    QCOMPARE(static_cast<int>(model.absoluteFirstSample()), -1);
    QCOMPARE(static_cast<int>(model.absoluteLastSample()), -1);

    // No file means no sampling frequency, but asking has to be survivable.
    model.getSamplingFrequency();
}

//=============================================================================================================

void TestAnSharedModels::eventModel_emptyStateIsSafe()
{
    EventModel model;

    // A freshly opened file has no events, and that is the state the event
    // view asks about first.
    QVERIFY(model.rowCount() >= 0);
    QVERIFY(model.columnCount() >= 0);

    // An index outside the model has to come back invalid rather than reaching
    // into empty storage.
    const QVariant out = model.data(model.index(0, 0));
    Q_UNUSED(out)

    // Event lists load from both the FIFF and the text format
    QTemporaryDir dir;
    mne::Events events;
    events.events.resize(2, 3);
    events.events << 25800, 0, 1, 26000, 0, 2;
    QFile fif(dir.filePath("triggers-eve.fif"));
    QVERIFY(mne::write_events_fif(dir.filePath("triggers-eve.fif").toStdString(), events).has_value());
    fif.close();
    QFile text(dir.filePath("triggers.eve"));
    QVERIFY(mne::write_events_ascii(dir.filePath("triggers.eve").toStdString(), events).has_value());
    for (const QString& path : {fif.fileName(), text.fileName()}) {
        QVERIFY2(EventModel(path).rowCount() == 2, qPrintable(path));
    }
}

//=============================================================================================================

void TestAnSharedModels::analyzeData_startsEmpty()
{
    AnalyzeData data;

    // The model list starts empty, which is what the plugin manager relies on
    // when it decides whether anything is loaded.
    QCOMPARE(data.getAllModels().size(), 0);

    // Asking for a model that was never added returns nothing rather than a
    // dangling pointer. Both lookup routes are checked because the plugins use
    // both, and either returning garbage would be acted on as a real model.
    QVERIFY(data.getModelByPath("/no/such/file.fif").isNull());
    QVERIFY(data.getModelByName("no such model").isNull());

    // An average or event list computed while no recording is selected used to dereference a null item
    data.addModel(QSharedPointer<AveragingDataModel>::create(), "Average");
    data.addModel(QSharedPointer<EventModel>::create(), "Events");
    QCOMPARE(data.getAllModels().size(), 2);
}

//=============================================================================================================

void TestAnSharedModels::construct_remainingModels()
{
    // These need a loaded file or a full analysis session to say anything
    // about, so this only checks clean construction and destruction. Shallow
    // on purpose: these types are built only by mne_analyze, so a fault in
    // construction currently reaches a user before anything else notices.
    {
        AveragingDataModel model;
        Q_UNUSED(model)
    }
    {
        BemDataModel model;
        Q_UNUSED(model)
    }
    // These two have no default constructor and take a path. A path that does
    // not exist is the interesting case anyway: the application hands these
    // models whatever the user picked, so failing to open has to leave a valid
    // object rather than a half constructed one.
    {
        DipoleFitModel model("/no/such/file.dip");
        Q_UNUSED(model)
    }
    {
        MriCoordModel model("/no/such/file.fif");
        Q_UNUSED(model)
    }
    // A FIFF file the user picks as BEM may hold no BEM surfaces at all.
    {
        BemDataModel model(rawPath());
        QVERIFY(!model.isInit());
        QVERIFY(model.getBem()->empty());
    }
    {
        BemDataModel model(QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-1280-1280-1280-bem.fif");
        QVERIFY(model.isInit());
        QCOMPARE(model.getBem()->size(), 3);
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestAnSharedModels)
#include "test_anshared_models.moc"
