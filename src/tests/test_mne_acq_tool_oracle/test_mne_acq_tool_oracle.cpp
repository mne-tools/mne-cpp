//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_acq_tool_oracle.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Command-line tests of mne_acq info, record and view on FIFF files written by MNE-Python.
 *           Reference values are generated with MNE-Python 1.11 (read_raw_fif, find_events) by
 *           data/make_acq_fixtures.py.
 */

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <utility>

namespace
{

struct ToolResult
{
    int exitCode = -1;
    QString out;
    QString err;
};

/** Process output as text, with Windows line ends (\r\n) as \n. */
QString outputText(const QByteArray& bytes)
{
    return QString::fromUtf8(bytes).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
}

QString toolPath()
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/../bin/mne_acq");
}

ToolResult run(const QStringList& arguments, const QProcessEnvironment& environment)
{
    QProcess process;
    process.setProcessEnvironment(environment);
    process.start(toolPath(), arguments);
    ToolResult result;
    if (!process.waitForFinished(60000)) {
        process.kill();
        process.waitForFinished();
        result.err = QStringLiteral("timed out");
        return result;
    }
    result.exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
    result.out = outputText(process.readAllStandardOutput());
    result.err = outputText(process.readAllStandardError());
    return result;
}

ToolResult runTool(const QStringList& arguments)
{
    return run(arguments, QProcessEnvironment::systemEnvironment());
}

/** Runs mne_acq view offscreen: the window is an SDL3 window where mne_viz_sdl is built, otherwise a Qt window. */
ToolResult runView(const QStringList& arguments)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    env.insert(QStringLiteral("SDL_VIDEODRIVER"), QStringLiteral("dummy"));
    return run(QStringList{QStringLiteral("view")} + arguments, env);
}

/** The description of the FIFF fixtures by MNE-Python (data/make_acq_fixtures.py). */
QJsonObject fixtureOracle()
{
    QFile file(QStringLiteral(MNE_ACQ_FIXTURES "/acq_fixtures.json"));
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

QString fixtureUri(const char* file, const char* query = "")
{
    return QStringLiteral("fiff://") + QStringLiteral(MNE_ACQ_FIXTURES "/") + QLatin1String(file) + QLatin1String(query);
}

/** How mne_acq info names the kind of a channel MNE-Python reports as @p type. */
QString kindLabel(const QString& type)
{
    if (type == QLatin1String("grad") || type == QLatin1String("mag")) {
        return QStringLiteral("MEG");
    }
    if (type == QLatin1String("stim")) {
        return QStringLiteral("stim");
    }
    if (type == QLatin1String("misc")) {
        return QStringLiteral("other");
    }
    return type.toUpper();
}

/** How mne_acq info writes the FIFF @p unit with the power of ten @p unitMul. */
QString unitLabel(int unit, int unitMul)
{
    QString label;
    switch (unit) {
        case 201: // FIFF_UNIT_T_M
            label = QStringLiteral("T/m");
            break;
        case 112: // FIFF_UNIT_T
            label = QStringLiteral("T");
            break;
        case 107: // FIFF_UNIT_V
            label = QStringLiteral("V");
            break;
        default:
            return {};
    }
    return unitMul == 0 ? label : QStringLiteral("1e%1 %2").arg(unitMul).arg(label);
}

} // namespace

//=============================================================================================================
/**
 * Runs the built mne_acq on the FIFF fixtures and compares its output with MNE-Python's description of them.
 */
class TestMneAcqToolOracle : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void infoDescribesFiffChannels();
    void recordKeepsFiffEvents();
    void viewShowsEveryChannelKind();
};

//=============================================================================================================

void TestMneAcqToolOracle::initTestCase()
{
    if (!QFile::exists(toolPath()) && !QFile::exists(toolPath() + QStringLiteral(".exe"))) {
        QSKIP("mne_acq was not built");
    }
    QVERIFY2(!fixtureOracle().isEmpty(), "data/acq_fixtures.json is missing");
}

//=============================================================================================================

void TestMneAcqToolOracle::infoDescribesFiffChannels()
{
    const QJsonObject oracle = fixtureOracle();
    QVERIFY2(!oracle.isEmpty(), "acq_fixtures.json is missing");
    const QJsonObject kinds = oracle.value(QStringLiteral("kinds")).toObject();
    const ToolResult info = runTool({QStringLiteral("info"), fixtureUri("acq_kinds_raw.fif")});
    QVERIFY2(info.exitCode == 0, qPrintable(info.out + info.err));
    QVERIFY2(info.out.contains(QStringLiteral("float64, %1 Hz").arg(kinds.value(QStringLiteral("sfreq")).toDouble())), qPrintable(info.out));
    const QJsonArray channels = kinds.value(QStringLiteral("channels")).toArray();
    QCOMPARE(channels.size(), 8);
    for (const auto& value : channels) {
        const QJsonObject channel = value.toObject();
        const QString name = channel.value(QStringLiteral("name")).toString();
        const QString kind = kindLabel(channel.value(QStringLiteral("type")).toString());
        const QString unit = unitLabel(channel.value(QStringLiteral("unit")).toInt(), channel.value(QStringLiteral("unit_mul")).toInt());
        const QRegularExpression line(QStringLiteral("^  %1\\s+%2\\s+%3$")
                                          .arg(QRegularExpression::escape(name), QRegularExpression::escape(kind), QRegularExpression::escape(unit)),
                                      QRegularExpression::MultilineOption);
        QVERIFY2(info.out.contains(line), qPrintable(name + QStringLiteral(": ") + info.out));
    }

    const QJsonObject ints = oracle.value(QStringLiteral("int")).toObject();
    const ToolResult intInfo = runTool({QStringLiteral("info"), fixtureUri("acq_int_raw.fif")});
    QVERIFY2(intInfo.exitCode == 0, qPrintable(intInfo.out + intInfo.err));
    QVERIFY2(intInfo.out.contains(QStringLiteral("int32, %1 Hz").arg(ints.value(QStringLiteral("sfreq")).toDouble())), qPrintable(intInfo.out));
    for (const auto& value : ints.value(QStringLiteral("channels")).toArray()) {
        QVERIFY2(intInfo.out.contains(value.toObject().value(QStringLiteral("name")).toString()), qPrintable(intInfo.out));
    }
}

//=============================================================================================================

void TestMneAcqToolOracle::recordKeepsFiffEvents()
{
    // Every sample and every trigger of the stim channel, as mne.find_events finds them
    const QJsonObject kinds = fixtureOracle().value(QStringLiteral("kinds")).toObject();
    const int samples = kinds.value(QStringLiteral("n_times")).toInt();
    const qsizetype events = kinds.value(QStringLiteral("events")).toArray().size();
    QVERIFY(samples > 0 && events > 0);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("kinds_raw.fif"));
    const ToolResult record = runTool({QStringLiteral("record"), fixtureUri("acq_kinds_raw.fif", "?realtime=0"), path});
    QVERIFY2(record.exitCode == 0, qPrintable(record.out + record.err));
    QVERIFY2(record.out.contains(QStringLiteral("Recorded %1 samples (0 lost) and %2 events").arg(samples).arg(events)), qPrintable(record.out));
}

//=============================================================================================================

void TestMneAcqToolOracle::viewShowsEveryChannelKind()
{
    // The file is replayed unpaced; the window closes when the source ends, after every sample of the file
    const QJsonObject kinds = fixtureOracle().value(QStringLiteral("kinds")).toObject();
    const int samples = kinds.value(QStringLiteral("n_times")).toInt();
    QVERIFY(samples > 0);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString shot = dir.filePath(QStringLiteral("kinds.png"));
    const ToolResult view = runView({fixtureUri("acq_kinds_raw.fif", "?realtime=0"), QStringLiteral("--window"), QStringLiteral("2"),
                                     QStringLiteral("--screenshot"), shot});
    if (view.exitCode == 2 && view.err.contains(QStringLiteral("display library"))) {
        QSKIP("mne_acq was built without a display library");
    }
    QVERIFY2(view.exitCode == 0, qPrintable(view.out + view.err));
    QVERIFY2(view.out.contains(QStringLiteral("Showed %1 samples").arg(samples)), qPrintable(view.out));

    // Every channel kind is drawn in its own colour: MEG, EEG, EOG, ECG, EMG and the stimulus channel
    QImage image(shot);
    QVERIFY(!image.isNull());
    QCOMPARE(image.size(), QSize(1200, 700));
    constexpr std::array<std::pair<const char*, QRgb>, 6> colors = {{{"MEG", qRgb(20, 90, 180)},
                                                                     {"EEG", qRgb(170, 55, 10)},
                                                                     {"EOG", qRgb(130, 0, 130)},
                                                                     {"ECG", qRgb(190, 15, 45)},
                                                                     {"EMG", qRgb(20, 110, 20)},
                                                                     {"STIM", qRgb(180, 100, 0)}}};
    std::array<int, colors.size()> counts{};
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QRgb pixel = image.pixel(x, y);
            for (std::size_t k = 0; k < colors.size(); ++k) {
                counts[k] += pixel == colors[k].second ? 1 : 0;
            }
        }
    }
    for (std::size_t k = 0; k < colors.size(); ++k) {
        QVERIFY2(counts[k] > 0, colors[k].first);
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneAcqToolOracle)
#include "test_mne_acq_tool_oracle.moc"
