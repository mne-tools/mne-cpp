//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_inverse_estimates.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November, 2026
 * @brief    Tests mne_compute_raw_inverse, mne_make_movie, mne_map_data and mne_smooth against MNE-Python.
 *
 *           The tools run as subprocesses on the sample data of mne-cpp-test-data with the inverse operator
 *           mne_inverse_operator makes with its default options. Their source estimates, label time courses and
 *           mapped data are compared with mne.minimum_norm and mne.apply_forward (data/estimates_oracle.json,
 *           written by data/make_estimates_oracle.py); the smoothed values of mne_smooth with the neighbour average
 *           scipy computes on the same triangulation (data/smooth_oracle.json, data/make_smooth_oracle.py).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/core/evoked.h>
#include <mne/fiff/fiff_evoked_set.h>
#include <mne/inv/inv_source_estimate.h>
#include <mne/fiff/fiff_evoked_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTemporaryDir>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINES
//=============================================================================================================

namespace
{

/** A file of this test's data directory. */
QString fixture(const char* name)
{
    return QStringLiteral(DATA_DIR) + "/" + QString::fromUtf8(name);
}

// The tools write float32 STC files and six-digit text; MNE-Python and MNE-CPP agree to about 1e-7 of the largest value
constexpr double kTolerance = 1e-5;

JsonDocument readJson(const QString& path)
{
    std::ifstream in(path.toStdString());
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JsonDocument::from_json(text);
}

std::vector<double> doubles(const JsonValue& value)
{
    std::vector<double> result;
    const JsonArray& array = value.to_array();
    result.reserve(array.size());
    for (const JsonValue& v : array)
        result.push_back(v.to_double());
    return result;
}

/** The row of a source vertex in a source estimate, -1 if the estimate does not have it. */
Index rowOf(const InvSourceEstimate& stc, int vertex)
{
    for (Index i = 0; i < stc.vertices.size(); ++i) {
        if (stc.vertices(i) == vertex)
            return i;
    }
    return -1;
}

InvSourceEstimate readStc(const QString& path)
{
    auto read = InvSourceEstimate::read(path.toStdU16String());
    return read ? std::move(*read) : InvSourceEstimate();
}

/**
 * The largest difference to the oracle case's sources of the given hemispheres that the estimates have, relative
 * to the largest oracle value, and the number of sources compared.
 */
std::pair<double, int> stcError(const InvSourceEstimate& lh, const InvSourceEstimate& rh, const JsonValue& oracleCase)
{
    const JsonArray& vertices = oracleCase["vertices"].to_array();
    const JsonArray& hemis = oracleCase["hemis"].to_array();
    const JsonArray& expected = oracleCase["values"].to_array();
    const std::vector<double> cols = doubles(oracleCase["cols"]);
    double maxError = 0.0;
    double maxValue = 0.0;
    int compared = 0;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const InvSourceEstimate& stc = hemis[i].to_int() == 0 ? lh : rh;
        const Index row = stc.empty() ? -1 : rowOf(stc, vertices[i].to_int());
        if (row < 0)
            continue;
        ++compared;
        const std::vector<double> values = doubles(expected[i]);
        for (std::size_t j = 0; j < cols.size(); ++j) {
            maxError = std::max(maxError, std::abs(stc.data(row, static_cast<Index>(cols[j])) - values[j]));
            maxValue = std::max(maxValue, std::abs(values[j]));
        }
    }
    return {maxValue > 0.0 ? maxError / maxValue : std::numeric_limits<double>::infinity(), compared};
}

/** The whitespace-separated numbers of the lines of a text file that are not empty and not comments. */
std::vector<std::vector<double>> numberLines(const QString& path)
{
    std::vector<std::vector<double>> lines;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return lines;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        std::vector<double> values;
        for (const QString& word : line.split(QRegularExpression("\\s+")))
            values.push_back(word.toDouble());
        lines.push_back(std::move(values));
    }
    return lines;
}

/** Width and height from the IHDR chunk of a PNG file, {0, 0} if it is not a PNG file. */
std::pair<int, int> pngSize(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {0, 0};
    const QByteArray head = file.read(24);
    if (head.size() < 24 || !head.startsWith("\x89PNG\r\n\x1a\n") || head.mid(12, 4) != "IHDR")
        return {0, 0};
    const auto be32 = [&head](int at) {
        int value = 0;
        for (int k = 0; k < 4; ++k)
            value = (value << 8) | static_cast<unsigned char>(head[at + k]);
        return value;
    };
    return {be32(16), be32(20)};
}

} // namespace

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestToolInverseEstimates : public QObject
{
    Q_OBJECT

private:
    struct Result
    {
        int exitCode = -1;
        QString output;
    };

    QString m_sBinDir;
    QString m_sTestData;
    QString m_sAveFile;
    QString m_sFwdFile;
    QString m_sInvFile;
    QString m_sV1Label;
    QTemporaryDir m_scratch;
    JsonDocument m_oracle;

    QString toolPath(const QString& tool) const
    {
#ifdef Q_OS_WIN
        return m_sBinDir + "/" + tool + ".exe";
#else
        return m_sBinDir + "/" + tool;
#endif
    }

    Result run(const QString& tool, const QStringList& args, int timeoutMs = 60000) const
    {
        QProcess process;
        process.setProcessChannelMode(QProcess::MergedChannels);
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.remove("SUBJECTS_DIR");
        process.setProcessEnvironment(environment);
        process.start(toolPath(tool), args);
        Result result;
        if (!process.waitForFinished(timeoutMs)) {
            process.kill();
            process.waitForFinished();
            result.output = "timed out";
            return result;
        }
        result.output = QString::fromUtf8(process.readAll());
        result.exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
        return result;
    }

    QString scratch(const QString& name) const
    {
        return m_scratch.filePath(name);
    }

    /** Compares a label time course file ("time value" lines) with an oracle label mean. */
    void compareLabelMeans(const QString& file, const char* key)
    {
        const std::vector<std::vector<double>> lines = numberLines(file);
        const std::vector<double> times = doubles(m_oracle["label_means"]["times"]);
        const std::vector<double> expected = doubles(m_oracle["label_means"][key]);
        QCOMPARE(lines.size(), expected.size());
        const double scale = std::abs(*std::ranges::max_element(expected, {}, [](double v) { return std::abs(v); }));
        for (std::size_t t = 0; t < lines.size(); ++t) {
            QVERIFY(std::abs(lines[t][0] - times[t]) < 1e-5);
            QVERIFY2(std::abs(lines[t][1] - expected[t]) <= kTolerance * scale, qPrintable(QString("%1 at %2: %3 vs %4").arg(key).arg(t).arg(lines[t][1]).arg(expected[t])));
        }
    }

private slots:
    void initTestCase();

    void testRawInverseRawDataMatchesPython();
    void testRawInverseEvokedMatchesPython();
    void testRawInverseLabelsMatchPython();
    void testRawInverseLabelDirMatchesPython();
    void testRawInverseRejectsBadInput();

    void testMakeMovieLabelsMatchPython();
    void testMakeMovieFrames();
    void testMakeMovieRejectsBadInput();

    void testMapDataMatchesPython();
    void testMapDataRejectsBadInput();

    void testSmoothMatchesOracle();
    void testSmoothRejectsBadInput();
};

//=============================================================================================================

void TestToolInverseEstimates::initTestCase()
{
    const QString binDir = QCoreApplication::applicationDirPath();
    m_sBinDir = binDir + "/../bin";
    m_sTestData = binDir + "/../resources/data/mne-cpp-test-data/";
    m_sAveFile = m_sTestData + "MEG/sample/sample_audvis-ave.fif";
    m_sFwdFile = m_sTestData + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    m_sV1Label = m_sTestData + "subjects/sample/label/lh.V1.label";
    const QString covFile = m_sTestData + "MEG/sample/sample_audvis-cov.fif";
    for (const QString& file : {m_sAveFile, m_sFwdFile, covFile, m_sV1Label}) {
        if (!QFile::exists(file))
            QSKIP(qPrintable("Test data not available: " + file));
    }
    for (const char* tool : {"mne_inverse_operator", "mne_compute_raw_inverse", "mne_make_movie", "mne_map_data", "mne_smooth"}) {
        if (!QFile::exists(toolPath(tool)))
            QSKIP(qPrintable(QString("Tool not built: ") + tool));
    }
    QVERIFY(m_scratch.isValid());
    m_oracle = readJson(fixture("estimates_oracle.json"));
    QVERIFY(m_oracle["stc"].is_object());

    m_sInvFile = scratch("sample-inv.fif");
    const Result result = run("mne_inverse_operator", {"--fwd", m_sFwdFile, "--noisecov", covFile, "--inv", m_sInvFile});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
}

//=============================================================================================================
// mne_compute_raw_inverse
//=============================================================================================================

void TestToolInverseEstimates::testRawInverseRawDataMatchesPython()
{
    // MNE, normal component, nave 1 (apply_inverse_raw pick_ori="normal") and dSPM with --nave 4
    const QString raw = fixture("sample_audvis_crop_raw.fif");
    for (const auto& [name, args] : {std::pair{"raw_mne_normal", QStringList{"--picknormalcomp"}}, std::pair{"raw_dspm_nave4", QStringList{"--spm", "--nave", "4"}}}) {
        const QString out = scratch(name);
        const Result result = run("mne_compute_raw_inverse", QStringList{"--in", raw, "--inv", m_sInvFile, "--snr", "3", "--out", out + "-lh.stc"} + args);
        QVERIFY2(result.exitCode == 0, qPrintable(result.output));
        const InvSourceEstimate lh = readStc(out + "-lh.stc");
        const InvSourceEstimate rh = readStc(out + "-rh.stc");
        QVERIFY(!lh.empty() && !rh.empty());
        QCOMPARE(lh.data.cols(), 151);
        // The time of the first sample is first_samp / sfreq, as MNE-C writes it
        QVERIFY(std::abs(lh.tmin - m_oracle["raw_tmin"].to_double()) < 1e-4);
        const auto [error, compared] = stcError(lh, rh, m_oracle["stc"][name]);
        QCOMPARE(static_cast<std::size_t>(compared), m_oracle["stc"][name]["vertices"].to_array().size());
        QVERIFY2(error < kTolerance, qPrintable(QString("%1: relative error %2").arg(name).arg(error)));
    }
}

//=============================================================================================================

void TestToolInverseEstimates::testRawInverseEvokedMatchesPython()
{
    // All four sets, named after the data file and each set's comment; set 1 is compared with MNE-Python
    const QString ave = scratch("evk-ave.fif");
    QVERIFY(QFile::copy(m_sAveFile, ave)); // QFile::link writes a .lnk shortcut on Windows, which no reader opens
    const Result result = run("mne_compute_raw_inverse", {"--in", ave, "--inv", m_sInvFile, "--snr", "3", "--spm", "--bmin", "-200", "--bmax", "0"});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    for (const char* comment : {"left_auditory", "right_auditory", "left_visual", "right_visual"})
        QVERIFY2(QFile::exists(scratch(QString("evk-ave-spm-%1-lh.stc").arg(comment))), comment);
    const InvSourceEstimate lh = readStc(scratch("evk-ave-spm-left_auditory-lh.stc"));
    const InvSourceEstimate rh = readStc(scratch("evk-ave-spm-left_auditory-rh.stc"));
    QCOMPARE(lh.data.cols(), 421);
    const auto [error, compared] = stcError(lh, rh, m_oracle["stc"]["dspm_baseline_all"]);
    QVERIFY(compared > 100);
    QVERIFY2(error < kTolerance, qPrintable(QString("relative error %1").arg(error)));
}

//=============================================================================================================

void TestToolInverseEstimates::testRawInverseLabelsMatchPython()
{
    // One label with --out: <out>-<comment>; the dSPM noise normalisation uses the set's number of averages
    Result result = run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--snr", "3", "--spm", "--set", "0", "--bmin", "-200", "--bmax", "0", "--label", m_sV1Label, "--out", scratch("v1")});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    InvSourceEstimate lh = readStc(scratch("v1-left_auditory"));
    QVERIFY(!lh.empty());
    auto [error, compared] = stcError(lh, InvSourceEstimate(), m_oracle["stc"]["dspm_baseline_all"]);
    QCOMPARE(static_cast<Index>(compared), lh.data.rows());
    QVERIFY2(error < kTolerance, qPrintable(QString("lh.V1: relative error %1").arg(error)));

    // Two labels without --out: <label base>-spm-<hemi>.stc next to each label
    const QString v1 = scratch("lh.V1.label");
    const QString tt = scratch("rh.transversetemporal.label");
    QVERIFY(QFile::copy(m_sV1Label, v1) && QFile::copy(fixture("rh.transversetemporal.label"), tt));
    result = run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--snr", "3", "--spm", "--set", "0", "--bmin", "-200", "--bmax", "0", "--label", v1, "--label", tt, "--label", scratch("missing.label")});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    lh = readStc(scratch("lh.V1-spm-lh.stc"));
    const InvSourceEstimate rh = readStc(scratch("rh.transversetemporal-spm-rh.stc"));
    QVERIFY(!lh.empty() && !rh.empty());
    std::tie(error, compared) = stcError(lh, rh, m_oracle["stc"]["dspm_baseline_all"]);
    QCOMPARE(static_cast<Index>(compared), lh.data.rows() + rh.data.rows());
    QVERIFY2(error < kTolerance, qPrintable(QString("two labels: relative error %1").arg(error)));
}

//=============================================================================================================

void TestToolInverseEstimates::testRawInverseLabelDirMatchesPython()
{
    // The mean normal-component waveform of each label; labels of unknown hemisphere or without sources are skipped
    const QString dir = scratch("labels");
    QVERIFY(QDir().mkpath(dir));
    QVERIFY(QFile::copy(m_sV1Label, dir + "/lh.V1.label"));
    QVERIFY(QFile::copy(fixture("rh.transversetemporal.label"), dir + "/rh.transversetemporal.label"));
    QVERIFY(QFile::copy(m_sV1Label, dir + "/bogus.label"));
    {
        std::ofstream outside((dir + "/lh.outside.label").toStdString());
        outside << "#!ascii label\n1\n999999 0.0 0.0 0.0 0.0\n";
        std::ofstream notes((dir + "/notes.txt").toStdString());
        notes << "not a label\n";
    }
    const Result result = run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--snr", "3", "--spm", "--set", "0", "--bmin", "-200", "--bmax", "0", "--labeldir", dir, "--out", scratch("labeldir"), "--labellist", scratch("labels.txt")});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    QVERIFY(result.output.contains("unknown hemisphere"));

    const InvSourceEstimate stc = readStc(scratch("labeldir-left_auditory-lh.stc"));
    QCOMPARE(stc.data.rows(), 2);
    for (const auto& [row, key] : {std::pair{0, "dspm_normal_bl_lh_v1"}, std::pair{1, "dspm_normal_bl_rh_tt"}}) {
        const std::vector<double> expected = doubles(m_oracle["label_means"][key]);
        QCOMPARE(stc.data.cols(), static_cast<Index>(expected.size()));
        const double scale = Map<const VectorXd>(expected.data(), static_cast<Index>(expected.size())).cwiseAbs().maxCoeff();
        for (Index t = 0; t < stc.data.cols(); ++t)
            QVERIFY2(std::abs(stc.data(row, t) - expected[static_cast<std::size_t>(t)]) <= kTolerance * scale, key);
    }
    QFile list(scratch("labels.txt"));
    QVERIFY(list.open(QIODevice::ReadOnly | QIODevice::Text));
    QCOMPARE(QString::fromUtf8(list.readAll()), QString("lh.V1.label\nrh.transversetemporal.label\n"));
}

//=============================================================================================================

void TestToolInverseEstimates::testRawInverseRejectsBadInput()
{
    QCOMPARE(run("mne_compute_raw_inverse", {"--inv", m_sInvFile}).exitCode, 1);
    QCOMPARE(run("mne_compute_raw_inverse", {"--in", m_sAveFile}).exitCode, 1);
    QCOMPARE(run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--labeldir", scratch("labels")}).exitCode, 1);
    QCOMPARE(run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--snr", "0"}).exitCode, 1);
    QCOMPARE(run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", scratch("missing-inv.fif")}).exitCode, 1);
    const Result result = run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--set", "7", "--out", scratch("none")});
    QCOMPARE(result.exitCode, 1);
    QVERIFY(result.output.contains("out of range"));
    // A label directory without labels
    QVERIFY(QDir().mkpath(scratch("nolabels")));
    QCOMPARE(run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--set", "0", "--labeldir", scratch("nolabels"), "--out", scratch("none")}).exitCode, 1);
}

//=============================================================================================================
// mne_make_movie
//=============================================================================================================

void TestToolInverseEstimates::testMakeMovieLabelsMatchPython()
{
    // The dSPM estimate of set 1 averaged over the sources of a label of either hemisphere
    for (const auto& [label, key] : {std::pair{m_sV1Label, "dspm_lh_v1"}, std::pair{fixture("rh.transversetemporal.label"), "dspm_rh_tt"}}) {
        const QString out = scratch(QString(key) + ".txt");
        const Result result = run("mne_make_movie", {"--inv", m_sInvFile, "--meas", m_sAveFile, "--set", "0", "--snr", "3", "--method", "dSPM", "--label", label, "--labelout", out});
        QVERIFY2(result.exitCode == 0, qPrintable(result.output));
        compareLabelMeans(out, key);
    }
}

//=============================================================================================================

void TestToolInverseEstimates::testMakeMovieFrames()
{
    // A small estimate on four left and three right sources: frames at 10 and 30 ms of 0..30 ms in steps of 10 ms
    const QString prefix = scratch("movie");
    MatrixXd lhData(4, 4);
    lhData << 4, -4, 8, -8, 6, -6, 9, -9, 8, -8, 10, -10, 10, -10, 12, -12;
    VectorXi lhVertices(4);
    lhVertices << 0, 1, 2, 3;
    QVERIFY(InvSourceEstimate(lhData, lhVertices, 0.0f, 0.01f).write((prefix + "-lh.stc").toStdU16String()));
    MatrixXd rhData = MatrixXd::Constant(3, 4, 20.0);
    VectorXi rhVertices(3);
    rhVertices << 0, 1, 2;
    QVERIFY(InvSourceEstimate(rhData, rhVertices, 0.0f, 0.01f).write((prefix + "-rh.stc").toStdU16String()));

    const QString subjects = m_sTestData + "subjects";
    Result result = run("mne_make_movie", {"--stcin", prefix, "--subject", "sample", "--subjects-dir", subjects, "--surface", "white", "--signed", "--tmin", "0.01", "--tmax", "0.03", "--tstep", "0.02", "--width", "48", "--height", "36", "--png", prefix});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    // Frames are numbered across the hemispheres
    for (const char* frame : {"lh-00000", "lh-00001", "rh-00002", "rh-00003"})
        QCOMPARE(pngSize(prefix + "-" + frame + ".png"), std::pair(48, 36));
    QVERIFY(!QFile::exists(prefix + "-lh-00002.png"));

    // Every view renders one frame of the left hemisphere
    for (const char* view : {"med", "dor", "ven", "ros", "cau"}) {
        const QString out = scratch(QString("view-") + view);
        result = run("mne_make_movie", {"--stcin", prefix, "--subject", "sample", "--subjects-dir", subjects, "--surface", "white", "--lh", "--view", view, "--tmin", "0", "--tmax", "0", "--width", "32", "--height", "24", "--png", out});
        QVERIFY2(result.exitCode == 0, qPrintable(result.output));
        QCOMPARE(pngSize(out + "-lh-00000.png"), std::pair(32, 24));
    }

    // From the inverse operator and the data: both hemispheres of the estimate are rendered (the subject defaults to sample)
    const QString computed = scratch("computed");
    result = run("mne_make_movie", {"--inv", m_sInvFile, "--meas", m_sAveFile, "--set", "0", "--method", "MNE", "--subjects-dir", subjects, "--surface", "white", "--tmin", "0.1", "--tmax", "0.1", "--width", "32", "--height", "24", "--png", computed});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    QCOMPARE(pngSize(computed + "-lh-00000.png"), std::pair(32, 24));
    QCOMPARE(pngSize(computed + "-rh-00001.png"), std::pair(32, 24));

    // Without --png nothing is rendered; an estimate of the left hemisphere only is enough. The label time course
    // is the mean over the label's sources (vertices 1 and 3 and one without a source) at 0, 20 ms
    QVERIFY(QFile::remove(prefix + "-rh.stc"));
    const QString label = scratch("lh.small.label");
    {
        std::ofstream labelFile(label.toStdString());
        labelFile << "#!ascii label\n3\n1 0.0 0.0 0.0 0.0\n3 0.0 0.0 0.0 0.0\n50000 0.0 0.0 0.0 0.0\n";
    }
    result = run("mne_make_movie", {"--stcin", prefix, "--label", label, "--labelout", scratch("small-movie.txt"), "--tstep", "0.02"});
    QCOMPARE(result.exitCode, 0);
    QVERIFY(result.output.contains("No --png specified"));
    const std::vector<std::vector<double>> lines = numberLines(scratch("small-movie.txt"));
    QCOMPARE(lines.size(), std::size_t(2));
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const Index t = static_cast<Index>(2 * i);
        QVERIFY(std::abs(lines[i][0] - 0.01 * static_cast<double>(t)) < 1e-6);
        QVERIFY(std::abs(lines[i][1] - (lhData(1, t) + lhData(3, t)) / 2.0) < 1e-5);
    }
}

//=============================================================================================================

void TestToolInverseEstimates::testMakeMovieRejectsBadInput()
{
    QCOMPARE(run("mne_make_movie", {}).exitCode, 1);
    QCOMPARE(run("mne_make_movie", {"--stcin", scratch("missing")}).exitCode, 1);
    QCOMPARE(run("mne_make_movie", {"--inv", m_sInvFile, "--meas", m_sAveFile, "--set", "9"}).exitCode, 1);
    QCOMPARE(run("mne_make_movie", {"--inv", scratch("missing-inv.fif"), "--meas", m_sAveFile}).exitCode, 1);
    QCOMPARE(run("mne_make_movie", {"--inv", m_sInvFile, "--meas", scratch("missing-ave.fif")}).exitCode, 1);
    const QString prefix = scratch("bad");
    MatrixXd data = MatrixXd::Ones(2, 2);
    VectorXi vertices(2);
    vertices << 0, 1;
    QVERIFY(InvSourceEstimate(data, vertices, 0.0f, 0.01f).write((prefix + "-lh.stc").toStdU16String()));
    QCOMPARE(run("mne_make_movie", {"--stcin", prefix, "--label", scratch("missing.label"), "--labelout", scratch("x.txt")}).exitCode, 1);
    // The right-hemisphere label has no source in an estimate of the left hemisphere only
    QCOMPARE(run("mne_make_movie", {"--stcin", prefix, "--label", fixture("rh.transversetemporal.label"), "--labelout", scratch("x.txt")}).exitCode, 1);
    QCOMPARE(run("mne_make_movie", {"--stcin", prefix, "--png", prefix}).exitCode, 1);
    QCOMPARE(run("mne_make_movie", {"--stcin", prefix, "--subject", "sample", "--subjects-dir", m_sTestData + "subjects", "--surface", "nosuch", "--png", prefix}).exitCode, 1);
}

//=============================================================================================================
// mne_map_data
//=============================================================================================================

void TestToolInverseEstimates::testMapDataMatchesPython()
{
    // The MNE estimate of each set projected through the forward solution onto the target's channels, with the
    // operator of --inv and with the one made from an identity noise covariance when --inv is omitted
    const QString target = m_sTestData + "MEG/sample/sample_audvis_trunc_raw.fif";
    const JsonValue& oracle = m_oracle["map_data"];
    for (const auto& [key, withInv] : {std::pair{"inv", true}, std::pair{"identity", false}}) {
        const QString out = scratch(QString("mapped-%1-ave.fif").arg(key));
        QStringList args = {"--from", m_sAveFile, "--to", target, "--fwd", m_sFwdFile, "--out", out, "--snr", "3"};
        if (withInv)
            args << "--inv" << m_sInvFile;
        const Result result = run("mne_map_data", args);
        QVERIFY2(result.exitCode == 0, qPrintable(result.output));

        auto set = FiffEvokedSet::read(out.toStdU16String());
        QVERIFY(set.has_value());
        QCOMPARE(set->evoked.size(), std::size_t(4));
        auto mapped = read_evoked(out.toStdU16String(), 0, {}, false);
        QVERIFY(mapped.has_value());
        QCOMPARE(mapped->info.nchan, oracle["nchan"].to_int());
        QCOMPARE(mapped->data.rows(), static_cast<Index>(mapped->info.nchan));

        const JsonArray& channels = oracle["channels"].to_array();
        const JsonArray& values = oracle[key].to_array();
        const std::vector<double> cols = doubles(oracle["cols"]);
        double maxError = 0.0;
        double maxValue = 0.0;
        for (std::size_t i = 0; i < channels.size(); ++i) {
            const auto it = std::ranges::find(mapped->info.ch_names, std::string(channels[i].to_string()));
            QVERIFY(it != mapped->info.ch_names.end());
            const Index row = std::distance(mapped->info.ch_names.begin(), it);
            const std::vector<double> expected = doubles(values[i]);
            for (std::size_t j = 0; j < cols.size(); ++j) {
                maxError = std::max(maxError, std::abs(mapped->data(row, static_cast<Index>(cols[j])) - expected[j]));
                maxValue = std::max(maxValue, std::abs(expected[j]));
            }
        }
        QVERIFY2(maxError < kTolerance * maxValue, qPrintable(QString("%1: %2 of %3").arg(key).arg(maxError).arg(maxValue)));
    }
}

//=============================================================================================================

void TestToolInverseEstimates::testMapDataRejectsBadInput()
{
    const QString target = m_sTestData + "MEG/sample/sample_audvis_trunc_raw.fif";
    const QString out = scratch("rejected-ave.fif");
    QCOMPARE(run("mne_map_data", {"--from", m_sAveFile, "--to", target, "--fwd", m_sFwdFile}).exitCode, 1);
    QCOMPARE(run("mne_map_data", {"--from", scratch("missing-ave.fif"), "--to", target, "--fwd", m_sFwdFile, "--out", out}).exitCode, 1);
    QCOMPARE(run("mne_map_data", {"--from", m_sAveFile, "--to", scratch("missing.fif"), "--fwd", m_sFwdFile, "--out", out}).exitCode, 1);
    QCOMPARE(run("mne_map_data", {"--from", m_sAveFile, "--to", target, "--fwd", scratch("missing-fwd.fif"), "--out", out}).exitCode, 1);
    // The target measurement info lacks the EEG channels of the forward solution
    const Result result = run("mne_map_data", {"--from", m_sAveFile, "--to", m_sTestData + "MEG/sample/test_hpiFit_raw.fif", "--fwd", m_sFwdFile, "--inv", m_sInvFile, "--out", out});
    QCOMPARE(result.exitCode, 1);
    QVERIFY(result.output.contains("has no channel"));
    QVERIFY(!QFile::exists(out));
}

//=============================================================================================================
// mne_smooth
//=============================================================================================================

void TestToolInverseEstimates::testSmoothMatchesOracle()
{
    // Two steps of neighbour averaging on the left white surface, read from the surface or from the source space
    const JsonDocument oracle = readJson(fixture("smooth_oracle.json"));
    const std::vector<double> vertices = doubles(oracle["vertices"]);
    const std::vector<double> values = doubles(oracle["values"]);
    const QStringList sources[] = {{"--surf", m_sTestData + "subjects/sample/surf/lh.white"}, {"--src", m_sTestData + "subjects/sample/bem/sample-oct-6-src.fif"}};
    for (const QStringList& source : sources) {
        const QString out = scratch("smoothed.txt");
        const Result result = run("mne_smooth", source + QStringList{"--stc", fixture("smooth_input.txt"), "--out", out, "--smooth", "2"});
        QVERIFY2(result.exitCode == 0, qPrintable(result.output));
        QVERIFY(result.output.contains(QString("%1 vertices").arg(oracle["nvert"].to_int())));
        const std::vector<std::vector<double>> lines = numberLines(out);
        QCOMPARE(lines.size(), vertices.size());
        for (std::size_t i = 0; i < lines.size(); ++i) {
            QCOMPARE(lines[i][0], vertices[i]);
            QVERIFY2(std::abs(lines[i][1] - values[i]) <= 1e-9 * std::max(1.0, std::abs(values[i])), qPrintable(source.front()));
        }
    }
}

//=============================================================================================================

void TestToolInverseEstimates::testSmoothRejectsBadInput()
{
    const QString surf = m_sTestData + "subjects/sample/surf/lh.white";
    const QString input = fixture("smooth_input.txt");
    const QString out = scratch("smooth-rejected.txt");
    QCOMPARE(run("mne_smooth", {"--stc", input, "--out", out}).exitCode, 1);
    QCOMPARE(run("mne_smooth", {"--surf", surf, "--out", out}).exitCode, 1);
    QCOMPARE(run("mne_smooth", {"--surf", surf, "--stc", input}).exitCode, 1);
    QCOMPARE(run("mne_smooth", {"--surf", scratch("missing.white"), "--stc", input, "--out", out}).exitCode, 1);
    QCOMPARE(run("mne_smooth", {"--src", scratch("missing-src.fif"), "--stc", input, "--out", out}).exitCode, 1);
    QCOMPARE(run("mne_smooth", {"--surf", surf, "--stc", scratch("missing.txt"), "--out", out}).exitCode, 1);
    QCOMPARE(run("mne_smooth", {"--surf", surf, "--stc", input, "--out", scratch("no-such-dir/out.txt")}).exitCode, 1);
    QVERIFY(!QFile::exists(out));
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestToolInverseEstimates)
#include "test_tool_inverse_estimates.moc"
