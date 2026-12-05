//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_acq_latency.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    A short engine latency run of mne_acq_bench (--latency): replay -> filter -> trigger, output recorded back.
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

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestMneAcqLatency
 *
 * @brief Runs mne_acq_bench --latency and checks its report.
 */
class TestMneAcqLatency : public QObject
{
    Q_OBJECT

private slots:
    void reportsTheAmplifierToOutputLatency();
    void refusesBadArguments();

private:
    QTemporaryDir m_dir;
};

//=============================================================================================================

void TestMneAcqLatency::reportsTheAmplifierToOutputLatency()
{
    const QString json = m_dir.filePath(QStringLiteral("latency.json"));
    const BenchRun run = runBench({"--latency", "synthetic", "--paced-seconds", "2", "--json", json});
    QVERIFY2(run.exitCode == 0, qPrintable(run.out + run.err));
    QFile file(json);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject report = QJsonDocument::fromJson(file.readAll()).object();
    QCOMPARE(report.value("mode").toString(), QStringLiteral("latency"));
    QVERIFY(report.value("passed").toBool());
    QVERIFY(report.value("violations").toArray().isEmpty());
    const qint64 triggers = report.value("triggers").toInteger();
    QVERIFY(triggers >= 20); // a trial every 50 ms
    // How often a deadline is missed depends on the machine and its load: the test only accounts for every trigger,
    // scripts/quality/check_latency_budget.py gates the misses in AcqSoak
    const qint64 matched = report.value("matched").toInteger();
    const qint64 missed = report.value("missed").toInteger();
    QVERIFY(matched > 0);
    QCOMPARE(matched + missed, triggers);
    QVERIFY2(report.value("spurious").toInteger() <= missed, qPrintable(run.out));
    QCOMPARE(report.value("missed_percent").toDouble(), 100.0 * static_cast<double>(missed) / static_cast<double>(triggers));

    // The block has to fill and the device's output FIFO holds one block: at least a block plus a sample
    const double blockUs = report.value("block_us").toDouble();
    const double sampleUs = 1e6 / report.value("sfreq").toDouble();
    const QJsonObject endToEnd = report.value("end_to_end").toObject();
    QCOMPARE(endToEnd.value("count").toInteger(), matched);
    QVERIFY(endToEnd.value("min_us").toDouble() >= blockUs + sampleUs - 1e-6);
    QVERIFY(endToEnd.value("p50_us").toDouble() <= endToEnd.value("p99_us").toDouble());
    QVERIFY(endToEnd.value("p99_us").toDouble() <= endToEnd.value("p999_us").toDouble());

    const qint64 blocks = report.value("blocks").toInteger();
    QVERIFY(blocks > 0);
    QCOMPARE(report.value("graph").toObject().value("count").toInteger(), blocks);
    const QJsonObject nodes = report.value("nodes").toObject();
    for (const char* id : {"source", "filter", "trigger"}) {
        const QJsonObject node = nodes.value(QLatin1String(id)).toObject();
        QCOMPARE(node.value("count").toInteger(), blocks);
        QCOMPARE(node.value("calls").toInteger(), blocks);
        QVERIFY(node.value("budget_us").toDouble() > 0.0);
    }
    QVERIFY(run.out.contains("end to end"));
}

//=============================================================================================================

void TestMneAcqLatency::refusesBadArguments()
{
    const std::array<std::pair<QStringList, QString>, 3> cases{{
        {{"--latency", "lsl"}, "does not record its output back"},
        {{"--latency", "synthetic", "--rows", "decode_"}, "--latency excludes --rows and --soak"},
        {{"--latency", "synthetic", "--soak", "synthetic"}, "--latency excludes --rows and --soak"},
    }};
    for (const auto& [arguments, message] : cases) {
        const BenchRun run = runBench(arguments);
        QVERIFY2(run.exitCode == 1, qPrintable(arguments.join(' ')));
        QVERIFY2(run.err.contains(message), qPrintable(arguments.join(' ') + ": " + run.err));
    }
}

QTEST_GUILESS_MAIN(TestMneAcqLatency)
#include "test_mne_acq_latency.moc"
