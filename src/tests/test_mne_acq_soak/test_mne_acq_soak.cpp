//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_acq_soak.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Short soak runs of mne_acq_bench (--soak): synthetic://, fiff:// and lsl:// at their nominal rate.
 *
 * The G10 integrity checks of the 10-minute CI soak, for a few seconds per source: every committed sample is
 * delivered once and in order, nothing is lost, and the data equal the reference. A gap run drops a known number
 * of samples on purpose; it must be reported exactly, as one discontinuity. The fiff:// rows need the MNE-CPP
 * test data.
 */

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <utility>

namespace
{

constexpr double kSeconds = 3.0; // per plain run
constexpr int kGap = 1000;       // samples dropped on purpose; in whole blocks of 64 (synthetic, fiff): 1,024

struct BenchRun
{
    int exitCode = -1;
    QString out;
    QString err;
};

/** @return The exit code and output of mne_acq_bench with @p arguments. */
BenchRun runBench(const QStringList& arguments)
{
    QProcess process;
    process.start(QCoreApplication::applicationDirPath() + QStringLiteral("/../bin/mne_acq_bench"), arguments);
    BenchRun run;
    if (!process.waitForFinished(180000)) {
        process.kill();
        process.waitForFinished();
        run.err = QStringLiteral("timed out");
        return run;
    }
    run.exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
    run.out = QString::fromUtf8(process.readAllStandardOutput());
    run.err = QString::fromUtf8(process.readAllStandardError());
    return run;
}

/** @return The sample data's raw file, which fiff:// replays. */
QString fixture()
{
    return QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
}

/** @return The single run of the soak report at @p path. */
QJsonObject runOf(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonObject report = QJsonDocument::fromJson(file.readAll()).object();
    const QJsonArray runs = report.value(QStringLiteral("runs")).toArray();
    return runs.size() == 1 && report.value(QStringLiteral("mode")).toString() == QStringLiteral("soak") ? runs.first().toObject()
                                                                                                         : QJsonObject();
}

qint64 count(const QJsonObject& run, const char* key)
{
    return run.value(QLatin1String(key)).toInteger(-1);
}

/** @return The arguments of a soak of @p source, writing the report to @p json. */
QStringList soakArguments(const QString& source, const QString& json)
{
    QStringList arguments{"--soak", source, "--json", json};
    if (source == QStringLiteral("fiff")) {
        arguments << "--fiff" << fixture();
    }
    return arguments;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestMneAcqSoak
 */
class TestMneAcqSoak : public QObject
{
    Q_OBJECT

private slots:
    void deliversEverySample_data();
    void deliversEverySample();
    void reportsAnInjectedGap_data();
    void reportsAnInjectedGap();
    void refusesBadArguments();

private:
    QTemporaryDir m_dir;
};

//=============================================================================================================

void TestMneAcqSoak::deliversEverySample_data()
{
    QTest::addColumn<QString>("source");
    for (const char* source : {"synthetic", "fiff", "lsl"}) {
        QTest::newRow(source) << QString::fromLatin1(source);
    }
}

void TestMneAcqSoak::deliversEverySample()
{
    QFETCH(QString, source);
    if (source == QStringLiteral("fiff") && !QFile::exists(fixture())) {
        QSKIP("MNE-CPP test data not found");
    }
    const QString json = m_dir.filePath(source + "_soak.json");
    // A few seconds on a shared runner cannot promise the rate; the 10-minute AcqSoak job checks it
    const BenchRun bench =
        runBench(soakArguments(source, json) << "--paced-seconds" << QString::number(kSeconds) << "--soak-min-rate" << "0");
    QVERIFY2(bench.exitCode == 0, qPrintable(bench.out + bench.err));
    const QJsonObject run = runOf(json);
    QCOMPARE(run.value(QStringLiteral("source")).toString(), source);
    QVERIFY2(run.value(QStringLiteral("passed")).toBool(), qPrintable(bench.out));
    QVERIFY(run.value(QStringLiteral("violations")).toArray().isEmpty());
    QCOMPARE(run.value(QStringLiteral("gap_run")).toBool(), false);
    for (const char* zero : {"lost", "reported", "unreported", "upstream", "gaps", "index_skipped", "mismatched", "overruns"}) {
        QVERIFY2(count(run, zero) == 0, zero);
    }
    // Everything committed was delivered; no wall-clock rate is asserted
    const qint64 samples = count(run, "samples");
    QVERIFY(samples > 0);
    QCOMPARE(samples, count(run, "committed"));
    QVERIFY(run.value(QStringLiteral("nominal_rate")).toDouble() > 0.0);
    QVERIFY(run.value(QStringLiteral("seconds")).toDouble() > 0.0);
    QVERIFY(count(run, "blocks") > 0 && count(run, "blocks") <= samples);
    QVERIFY(count(run, "channels") > 0);
}

//=============================================================================================================

void TestMneAcqSoak::reportsAnInjectedGap_data()
{
    // The gate holds synthetic:// and fiff:// at whole blocks of 64; the outlet holds lsl:// at the exact sample
    QTest::addColumn<QString>("source");
    QTest::addColumn<int>("dropped");
    QTest::newRow("synthetic") << QStringLiteral("synthetic") << 1024;
    QTest::newRow("fiff") << QStringLiteral("fiff") << 1024;
    QTest::newRow("lsl") << QStringLiteral("lsl") << kGap;
}

void TestMneAcqSoak::reportsAnInjectedGap()
{
    QFETCH(QString, source);
    QFETCH(int, dropped);
    if (source == QStringLiteral("fiff") && !QFile::exists(fixture())) {
        QSKIP("MNE-CPP test data not found");
    }
    const QString json = m_dir.filePath(source + "_gap.json");
    const BenchRun bench =
        runBench(soakArguments(source, json) << "--paced-seconds" << "1" << "--soak-gap" << QString::number(kGap));
    QVERIFY2(bench.exitCode == 0, qPrintable(bench.out + bench.err));
    const QJsonObject run = runOf(json);
    QVERIFY2(run.value(QStringLiteral("passed")).toBool(), qPrintable(bench.out));
    QCOMPARE(run.value(QStringLiteral("gap_run")).toBool(), true);
    QCOMPARE(count(run, "requested_gap"), qint64(kGap));
    const qint64 injected = count(run, "injected");
    QCOMPARE(injected, qint64(dropped));
    // Exactly the dropped samples are missing, reported and skipped by the sample index, at one discontinuity
    QCOMPARE(count(run, "lost"), injected);
    QCOMPARE(count(run, "reported"), injected);
    QCOMPARE(count(run, "index_skipped"), injected);
    QCOMPARE(count(run, "unreported"), qint64(0));
    QCOMPARE(count(run, "upstream"), qint64(0));
    QCOMPARE(count(run, "gaps"), qint64(1));
    QCOMPARE(count(run, "mismatched"), qint64(0));
    QCOMPARE(count(run, "samples") + injected, count(run, "committed"));
}

//=============================================================================================================

void TestMneAcqSoak::refusesBadArguments()
{
    const std::array<std::pair<QStringList, QString>, 10> cases{{
        {{"--soak", "nothing"}, "unknown source 'nothing'"},
        {{"--soak", ","}, "--soak needs at least one source"},
        {{"--soak", "fiff"}, "--soak fiff needs --fiff"},
        {{"--soak", "fiff", "--fiff", m_dir.filePath("missing_raw.fif")}, "--soak fiff needs --fiff"},
        {{"--soak", "synthetic", "--soak-gap", "0"}, "--soak-gap needs a positive integer"},
        {{"--soak", "synthetic", "--rows", "decode_"}, "--soak and --rows exclude each other"},
        {{"--soak", "synthetic", "--soak-min-rate", "1.5"}, "--soak-min-rate needs a fraction from 0 to 1"},
        {{"--soak", "synthetic", "--soak-min-rate", "x"}, "--soak-min-rate needs a fraction from 0 to 1"},
        {{"--soak-gap", "10"}, "--soak-gap, --soak-min-rate and --fiff need --soak"},
        {{"--soak-min-rate", "0"}, "--soak-gap, --soak-min-rate and --fiff need --soak"},
    }};
    for (const auto& [arguments, message] : cases) {
        const BenchRun run = runBench(arguments);
        QVERIFY2(run.exitCode == 1, qPrintable(arguments.join(' ')));
        QVERIFY2(run.err.contains(message), qPrintable(arguments.join(' ') + ": " + run.err));
    }
}

QTEST_GUILESS_MAIN(TestMneAcqSoak)
#include "test_mne_acq_soak.moc"
