//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_acq_bench.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Short runs of mne_acq_bench whose reported counts are checked against the configured rates.
 *
 * A paced run of T seconds at R samples per second writes T * R samples in blocks of R / 1000 samples, rounded
 * down to a power of two, and may not lose one; it cannot finish before its last block is due, which bounds the
 * reported rate from above. Unpaced runs gate the producer on the consumer and fail on any lost or corrupted
 * sample, so each of them reports a positive rate; latency percentiles are ordered.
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

#include <algorithm>
#include <array>
#include <map>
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
    if (!process.waitForFinished(50000)) {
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

/** @return The JSON report at @p path. */
QJsonObject readReport(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

/** @return The rows of @p report by name. */
std::map<QString, QJsonObject> rowsOf(const QJsonObject& report)
{
    std::map<QString, QJsonObject> rows;
    const QJsonArray metrics = report.value(QStringLiteral("metrics")).toArray();
    for (const auto& row : metrics) {
        rows[row.toObject().value(QStringLiteral("name")).toString()] = row.toObject();
    }
    return rows;
}

/** A paced row: its rate, and the samples and the block size of 0.5 s at that rate. */
struct PacedRow
{
    const char* name;
    double rate;
    int samples;
    int block;
};

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestMneAcqBench
 */
class TestMneAcqBench : public QObject
{
    Q_OBJECT

private slots:
    void reportsTheConfiguredRates();
    void measuresTheSelectedRows();
    void refusesBadArguments();

private:
    QTemporaryDir m_dir;
};

//=============================================================================================================

void TestMneAcqBench::reportsTheConfiguredRates()
{
    const QString json = m_dir.filePath(QStringLiteral("paced.json"));
    const BenchRun run = runBench({"--quick", "--repeats", "1", "--paced-seconds", "0.5", "--rows", "paced_float32,record_float32_256", "--json", json});
    QVERIFY2(run.exitCode == 0, qPrintable(run.out + run.err));
    const QJsonObject report = readReport(json);
    QCOMPARE(report.value(QStringLiteral("tool")).toString(), QStringLiteral("mne_acq_bench"));
    QCOMPARE(report.value(QStringLiteral("version")).toString(), QStringLiteral(MNE_CPP_VERSION));
    QCOMPARE(report.value(QStringLiteral("quick")).toBool(), true);
    QCOMPARE(report.value(QStringLiteral("repeats")).toInt(), 1);
    QCOMPARE(report.value(QStringLiteral("paced_seconds")).toDouble(), 0.5);

    // 0.5 s at 1 kHz: 500 samples in blocks of 1; at 20 kHz: 10,000 samples in blocks of 16 (20 rounded down)
    constexpr std::array<PacedRow, 3> kPaced{{{"paced_float32_64_ch_1_khz", 1000.0, 500, 1},
                                              {"paced_float32_1000_ch_20_khz", 20000.0, 10000, 16},
                                              {"record_float32_256_ch_20_khz", 20000.0, 10000, 16}}};
    std::map<QString, QJsonObject> rows = rowsOf(report);
    QCOMPARE(rows.size(), kPaced.size()); // the 62.5 MHz row is not selected
    for (const PacedRow& paced : kPaced) {
        const QJsonObject row = rows[QLatin1String(paced.name)];
        QVERIFY2(!row.isEmpty(), paced.name);
        QVERIFY2(run.out.contains(QLatin1String(paced.name)), qPrintable(run.out));
        QCOMPARE(row.value(QStringLiteral("unit")).toString(), QStringLiteral("kS/s per ch"));
        QCOMPARE(row.value(QStringLiteral("samples")).toInt(), paced.samples);
        QCOMPARE(row.value(QStringLiteral("blocks")).toInt(), paced.samples / paced.block);
        QCOMPARE(row.value(QStringLiteral("lost")).toInt(), 0);
        QCOMPARE(row.value(QStringLiteral("target")).toDouble(), 0.99 * paced.rate / 1e3);
        // The last block is due (samples - block) / rate after the start, so no run is faster than samples per
        // that time; a run far below the rate would have fallen behind its schedule.
        const double rate = row.value(QStringLiteral("value")).toDouble() * 1e3;
        const double fastest = paced.rate * paced.samples / (paced.samples - paced.block);
        QVERIFY2(rate <= fastest * (1.0 + 1e-9) && rate > 0.5 * paced.rate,
                 qPrintable(QStringLiteral("%1: %2 S/s, configured %3 S/s").arg(QLatin1String(paced.name)).arg(rate).arg(paced.rate)));
    }
}

//=============================================================================================================

void TestMneAcqBench::measuresTheSelectedRows()
{
    // Every suite once, on short data, but the 62.5 MHz paced row, which a debug build cannot keep up with
    const QString json = m_dir.filePath(QStringLiteral("suite.json"));
    const QStringList selection{"op_cost_1", "wake_", "ring_int16_1_ch", "ring_int16_1024_ch_", "dma_", "output_", "sustained_",
                                "cpu_", "record_producer", "record_disk", "decode_", "encode_"};
    const BenchRun run = runBench({"--quick", "--repeats", "1", "--paced-seconds", "0.2", "--rows", selection.join(','), "--json", json});
    QVERIFY2(run.exitCode == 0, qPrintable(run.out + run.err));
    std::map<QString, QJsonObject> rows = rowsOf(readReport(json));

    const QStringList positive{"op_cost_1_readers",
                               "ring_int16_1_ch",
                               "ring_int16_1024_ch_locked",
                               "ring_int16_1024_ch_unmirrored",
                               "ring_int16_1024_ch_hugepages",
                               "dma_int16_4_ch",
                               "output_float32_64_ch",
                               "sustained_float32_1000_ch_2_readers",
                               "cpu_sustained_float32_1000_ch",
                               "record_producer_int16_64_ch",
                               "record_disk_int16_64_ch",
                               "decode_int16_to_float",
                               "decode_int24_to_float",
                               "decode_int32_to_float",
                               "decode_float32_to_float",
                               "decode_ComplexInt16_to_cfloat",
                               "encode_float_to_int16",
                               "encode_float_to_float32"};
    // Rows only where threads can be pinned (not on macOS)
    const QStringList pinned{"wake_spin_pinned_p50", "wake_spin_pinned_p99", "wake_spin_pinned_p999", "sustained_float32_1000_ch_pinned"};
    const QStringList wakes{"wake_spin_", "wake_block_", "wake_output_"};
    for (const auto& [name, row] : rows) {
        const bool selected = positive.contains(name) || pinned.contains(name) ||
            std::ranges::any_of(wakes, [&name](const QString& wake) { return name.startsWith(wake); });
        QVERIFY2(selected, qPrintable("not selected: " + name));
        QVERIFY2(run.out.contains(name), qPrintable(run.out));
    }
    for (const QString& name : positive) {
        // A lost, corrupted or undelivered sample of an unpaced run reports -1
        QVERIFY2(rows.contains(name) && rows[name].value(QStringLiteral("value")).toDouble() > 0.0, qPrintable(name));
    }
    for (const QString& wake : wakes) {
        const double p50 = rows[wake + "p50"].value(QStringLiteral("value")).toDouble(-1.0);
        const double p99 = rows[wake + "p99"].value(QStringLiteral("value")).toDouble(-1.0);
        const double p999 = rows[wake + "p999"].value(QStringLiteral("value")).toDouble(-1.0);
        QVERIFY2(0.0 <= p50 && p50 <= p99 && p99 <= p999, qPrintable(wake));
    }
    QCOMPARE(rows["wake_spin_p99"].value(QStringLiteral("target")).toDouble(), 50000.0);

    // 32 MiB of 1,000 float32 channels in blocks of 16 samples (64 KiB / 4,000 bytes, rounded down): 524 blocks
    const QJsonObject sustained = rows["sustained_float32_1000_ch_2_readers"];
    QCOMPARE(sustained.value(QStringLiteral("samples")).toInt(), 524 * 16);
    QCOMPARE(sustained.value(QStringLiteral("blocks")).toInt(), 524);
    QCOMPARE(sustained.value(QStringLiteral("lost")).toInt(), 0);
    // 32 MiB of 64 int16 channels in blocks of 512 samples: 512 blocks, all in the file; flat out the recorder may
    // lose samples, which it writes as zeros
    const QJsonObject recorded = rows["record_producer_int16_64_ch"];
    QCOMPARE(recorded.value(QStringLiteral("samples")).toInt(), 512 * 512);
    QCOMPARE(recorded.value(QStringLiteral("blocks")).toInt(), 512);
    QVERIFY(recorded.value(QStringLiteral("lost")).toInt() <= 512 * 512);
    QVERIFY(!rows["ring_int16_1_ch"].contains(QStringLiteral("samples"))); // the best of several runs has no counts
}

//=============================================================================================================

void TestMneAcqBench::refusesBadArguments()
{
    const QString unwritable = m_dir.filePath(QStringLiteral("no_such_dir/report.json"));
    const std::array<std::pair<QStringList, QString>, 6> cases{{
        {{"--repeats", "0"}, "--repeats needs a positive integer"},
        {{"--repeats", "x"}, "--repeats needs a positive integer"},
        {{"--paced-seconds", "0"}, "--paced-seconds needs a positive number"},
        {{"--rows", ","}, "--rows needs at least one row name prefix"},
        {{"--rows", "no_such_row"}, "--rows 'no_such_row' selects no row"},
        {{"--quick", "--repeats", "1", "--rows", "decode_int16", "--json", unwritable}, "Cannot write " + unwritable},
    }};
    for (const auto& [arguments, message] : cases) {
        const BenchRun run = runBench(arguments);
        QVERIFY2(run.exitCode == 1, qPrintable(arguments.join(' ')));
        QVERIFY2(run.err.contains(message), qPrintable(arguments.join(' ') + ": " + run.err));
    }
}

QTEST_GUILESS_MAIN(TestMneAcqBench)
#include "test_mne_acq_bench.moc"
